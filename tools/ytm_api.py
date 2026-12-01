#!/usr/bin/env python3
"""Lotus Tune -- cliente de la API interna de YouTube Music.

Lee las cookies del login integrado (~/.config/lotus-tune/cookies.txt, formato
Netscape) y consulta la API interna de YouTube Music (InnerTube) para:

  library                     playlists guardadas/creadas del usuario
  artists <q>                   artistas que encuentra una búsqueda (no canciones)
  artist <browseId> [nombre]    discografía del artista: álbums y sencillos, del
                                más nuevo primero (el nombre filtra los carruseles
                                de discos de otros artistas de la misma página)
  artistpage <browseId> [nombre]
                                página del artista por secciones: canciones,
                                álbumes, singles, radios y artistas similares,
                                más la discografía completa
  album <browseId>              pistas de un álbum o sencillo
  toptrack <artista>            pista principal del artista (semilla de radio)
  alternate <artista\ttítulo\texcluirId> [dur]
                              vídeo alternativo para una pista cuyo vídeo original
                              ya no está disponible (búsqueda YTM; los resultados
                              de búsqueda SIEMPRE son vídeos reproducibles). El
                              argumento se pasa con campos separados por TAB para
                              no perder el separador en títulos con espacios.
  playlist <listId>           tracks de una playlist (rápido, sin yt-dlp)
  playlistinfo <listId>       título/descripción/privacidad/propiedad de una lista
  rate  <videoId> <rating>    vota LIKE | DISLIKE | INDIFFERENT
  addpl <playlistId> <videoId>
                              añade una pista a una playlist del usuario
  rmpl  <playlistId> <videoId> <setVideoId>
                              quita una pista de una playlist del usuario
  createpl <title> [priv]     crea una lista (priv=1 -> privada; por defecto pública)
  importpl <spotify-url|id> [title]
                              importa una playlist pública de Spotify como lista
                              nueva en YTM (busca cada pista y omite sin match)
  importliked <archivo-json> [limite]
                              importa las canciones de un LikedSongs*.json de la
                              exportación de Spotify a «Me gusta» de YTM
  renamepl <listId> <title> [priv]
                              renombra una lista propia (y opcionalmente su privacidad)
  setplpriv <listId> <priv>   pone la lista privada (priv=1) o pública (priv=0)
  deletepl <listId>           elimina una lista propia

Solo stdlib: urllib, hashlib, json.

Salida:
  library   -> [{"name","id","thumb","count","owned"}, ...] por stdout
  playlist  -> {"entries":[{"id","title","url","channel","duration","thumbnail","setVideoId"}, ...]}
  playlistinfo -> {"id","title","description","privacy","owned","count"} por stdout
  rate/addpl/rmpl/createpl/renamepl/setplpriv/deletepl -> {"status": ...} por stdout
  createpl -> {"status":"ok","id":"<nueva lista>"} por stdout
  importpl -> {"status":"ok","id","count","skipped","title"} por stdout
  importliked -> {"status":"ok","count","skipped"} por stdout
En caso de error escribe el motivo en stderr y sale con código 2.
"""

import hashlib
import json
import os
import re
import sys
import time
import unicodedata
import urllib.error
import urllib.request

if sys.platform == "win32":
    # QProcess reads stdout as UTF-8, but Python writes to a Windows pipe
    # with the ANSI codepage (cp1252) unless told otherwise. Titles with
    # accents then became invalid UTF-8 and QJsonDocument parsed nothing:
    # the lists, the search and "liked" silently came back empty.
    try:
        sys.stdout.reconfigure(encoding="utf-8")
        sys.stderr.reconfigure(encoding="utf-8")
    except Exception:
        pass
    # src/paths.h: the app reads its cookies from %APPDATA%/<org>/<app>/LotusTune.
    CONFIG = os.path.join(
        os.environ.get("APPDATA", os.path.join(os.path.expanduser("~"), "AppData", "Roaming")),
        "lotus-tune", "lotus-tune", "LotusTune")
else:
    CONFIG = os.path.join(
        os.environ.get("XDG_CONFIG_HOME", os.path.expanduser("~/.config")), "lotus-tune"
    )
COOKIE_FILE = os.path.join(CONFIG, "cookies.txt")

API_KEY = "AIzaSyAO_FJ2SlqU8Q4STEHLGCilw_Y9_11qcW8"
BASE_URL = "https://music.youtube.com/youtubei/v1/"
ORIGIN = "https://music.youtube.com"
CLIENT_VERSION = "1.20240101.01.00"
# Browser User-Agent for the anonymous calls (no cookies): the public
# WEB_REMIX client answers the same, but a browser UA avoids filters.
ANON_UA = ("Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36 "
           "(KHTML, like Gecko) Chrome/124.0.0.0 Safari/537.36")

# Entry points: the first is the "my lists" page; the others are
# alternatives in case the API changes the browseId or returns empty.
LIBRARY_IDS = (
    "FEmusic_liked_playlists",
    "FEmusic_library_landing",
    "FEmusic_library_privately_owned_playlists",
)

SAPISID_NAMES = ("SAPISID", "__Secure-3PAPISID", "__Secure-1PAPISID")

LIKE_STATUSES = ("LIKE", "DISLIKE", "INDIFFERENT")

_DUR_RE = re.compile(r"(?:(\d+):)?(\d+):(\d{2})")


class YtmError(Exception):
    """Error de sesión o de la API de YouTube Music."""


# --------------------------------------------------------------- cookies ----

_COOKIE_CACHE = None
_COOKIE_CACHE_MTIME = None

def read_cookies():
    """Devuelve [(name, value)] de cookies.txt válidas de YouTube.

    Se excluyen las de google.com: al enviarlas junto a las de youtube.com el
    servidor recibe dos cookies SAPISID y rechaza la firma (logged_in=0).
    """
    global _COOKIE_CACHE, _COOKIE_CACHE_MTIME
    try:
        mtime = os.path.getmtime(COOKIE_FILE)
    except OSError:
        mtime = None
    if _COOKIE_CACHE is not None and mtime == _COOKIE_CACHE_MTIME:
        return _COOKIE_CACHE
    cookies = []
    try:
        with open(COOKIE_FILE, "r", encoding="utf-8") as f:
            lines = f.readlines()
    except OSError as exc:
        raise YtmError("no se pudo leer cookies.txt: %s" % exc)

    for line in lines:
        line = line.rstrip("\n")
        if not line.strip() or line.startswith("#"):
            continue
        cols = line.split("\t")
        if len(cols) < 7:
            continue
        domain = cols[0].lstrip(".").lower()
        if not (domain == "youtube.com" or domain.endswith(".youtube.com")):
            continue
        cookies.append((cols[5], cols[6]))
    if not cookies:
        raise YtmError("cookies.txt no contiene cookies de YouTube")
    _COOKIE_CACHE = cookies
    _COOKIE_CACHE_MTIME = mtime
    return cookies


def sapisid_from(cookies):
    for want in SAPISID_NAMES:
        for name, value in cookies:
            if name == want and value:
                return value
    raise YtmError("cookies.txt no contiene SAPISID")


def authorization(sapisid):
    ts = str(int(time.time()))
    digest = hashlib.sha1(
        ("%s %s %s" % (ts, sapisid, ORIGIN)).encode("utf-8")
    ).hexdigest()
    return "SAPISIDHASH %s_%s" % (ts, digest)


# ------------------------------------------------------------------ api ----

def post_json(endpoint, body, anon=False):
    """POST a un endpoint de youtubei/v1 y devuelve el JSON.

    Con sesión, firma la petición (SAPISIDHASH) y manda las cookies. Cuando
    `anon` es true y no hay cookies legibles repite la llamada en anónimo: la
    lectura pública (search/browse) funciona sin iniciar sesión.
    """
    cookies = None
    try:
        cookies = read_cookies()
    except YtmError:
        if not anon:
            raise

    body["context"] = {
        "client": {
            "clientName": "WEB_REMIX",
            "clientVersion": CLIENT_VERSION,
            "hl": "es",
            "gl": "ES",
        }
    }
    headers = {
        "Content-Type": "application/json",
        "X-Goog-Api-Format-Version": "1",
        "Origin": ORIGIN,
        "Referer": ORIGIN + "/",
    }
    if cookies:
        headers["Authorization"] = authorization(sapisid_from(cookies))
        headers["Cookie"] = "; ".join("%s=%s" % (n, v) for n, v in cookies)
    else:
        headers["User-Agent"] = ANON_UA
    req = urllib.request.Request(
        "%s%s?key=%s&prettyPrint=false" % (BASE_URL, endpoint, API_KEY),
        data=json.dumps(body).encode("utf-8"),
        headers=headers,
    )
    try:
        # 30 s let a dead request hold the single resolve chain on a phone
        # for half a minute. 12 s is enough for a music API call and keeps
        # swiping to the next song responsive.
        with urllib.request.urlopen(req, timeout=12) as resp:
            raw = resp.read()
    except urllib.error.HTTPError as exc:
        raise YtmError("HTTP %s en %s" % (exc.code, endpoint))
    except urllib.error.URLError as exc:
        raise YtmError("sin conexión: %s" % exc.reason)
    try:
        return json.loads(raw)
    except ValueError:
        raise YtmError("respuesta ilegible de %s" % endpoint)


def browse(browse_id, anon=False):
    """browse() público (mantiene nombre/compatibilidad internos)."""
    return post_json("browse", {"browseId": browse_id}, anon=anon)


# -------------------------------------------------------------- parsing ----

def _square_thumb(url, size=544):
    """Recorta la URL de googleusercontent a un cuadrado del tamano pedido.

    La cabecera del artista trae una BANDA (2880x1200) que en la ficha
    redonda sale deformada o no carga; con -p el CDN la recorta al centro.
    """
    u = str(url or "").strip()
    if not u:
        return ""
    if "googleusercontent.com" not in u:
        return u
    base = u.split("=")[0]
    return "%s=w%d-h%d-p-l90-rj" % (base, size, size)


def _best_thumb(node):
    """URL de mayor resolución disponible en un thumbnailRenderer/thumbnail."""
    thumbs = []
    if isinstance(node, dict):
        # musicTwoRowItemRenderer usa thumbnailRenderer.musicThumbnailRenderer;
        # musicResponsiveListItemRenderer usa thumbnail.musicThumbnailRenderer.
        renderer = node.get("musicThumbnailRenderer")
        if not renderer:
            renderer = node.get("thumbnailRenderer", {}).get("musicThumbnailRenderer")
        # playlistVideoRenderer guarda las miniaturas en thumbnail.thumbnails.
        if not renderer:
            thumb_root = node.get("thumbnail")
            if isinstance(thumb_root, dict):
                renderer = thumb_root.get("musicThumbnailRenderer") or thumb_root
        if renderer:
            thumbs = (
                renderer.get("thumbnail", {}).get("thumbnails", []) or []
            )
    if thumbs:
        # The API sorts from lower to higher resolution: the last one is the
        # best.
        return thumbs[-1].get("url", "")
    return ""


def _title_of(renderer):
    title = renderer.get("title")
    if isinstance(title, dict):
        runs = title.get("runs") or []
        if runs:
            return (runs[0].get("text") or "").strip()
        if title.get("simpleText"):
            return title["simpleText"].strip()
    return ""


def _browse_id_of(renderer):
    nav = renderer.get("navigationEndpoint") or {}
    browse = nav.get("browseEndpoint") or {}
    return browse.get("browseId") or ""


def _menu_icon_types(renderer):
    """Tipos de icono del menú contextual de un renderer (EDITED/DELETE...).

    En "mis listas" una lista PROPIA trae las acciones EDIT y DELETE; una lista
    de otro (guardada de alguien) no. Sirve para saber a qué listas se les puede
    renombrar/eliminar."""
    icons = set()
    menu = renderer.get("menu") or {}
    mr = menu.get("menuRenderer") or {}
    for item in mr.get("items") or []:
        for key in ("menuNavigationItemRenderer", "menuServiceItemRenderer"):
            ri = item.get(key)
            if isinstance(ri, dict):
                it = (ri.get("icon") or {}).get("iconType")
                if it:
                    icons.add(it)
    return icons


def _collect(node, found, seen):
    """Recorre recursivamente el JSON y recoge playlists."""
    if isinstance(node, dict):
        for key in ("musicTwoRowItemRenderer", "musicResponsiveListItemRenderer"):
            renderer = node.get(key)
            if isinstance(renderer, dict):
                bid = _browse_id_of(renderer)
                name = _title_of(renderer)
                # Lists only: their browseId starts with "VL" (VL + the list id).
                if bid.startswith("VL") and name:
                    pid = bid[2:]
                    if pid not in seen:
                        seen.add(pid)
                        icons = _menu_icon_types(renderer)
                        found.append(
                            {
                                "name": name,
                                "id": pid,
                                "thumb": _best_thumb(renderer),
                                "owned": "EDIT" in icons or "DELETE" in icons,
                            }
                        )
        for value in node.values():
            _collect(value, found, seen)
    elif isinstance(node, list):
        for item in node:
            _collect(item, found, seen)


# --------------------------------------------------- tracks de playlist ----

def _flex_text(renderer, index):
    """Texto plano de la columna flexColumns[n] (título=0, artista=1...)."""
    cols = renderer.get("flexColumns") or []
    if index >= len(cols):
        return ""
    col = cols[index].get("musicResponsiveListItemFlexColumnRenderer") or {}
    text = col.get("text") or {}
    runs = text.get("runs") or []
    if runs:
        return "".join(r.get("text", "") for r in runs).strip()
    return (text.get("simpleText") or "").strip()


def _length_text(renderer):
    """Texto de duración ("3:45", "1:02:15"...) de un track de playlist."""
    candidates = []
    fixed = renderer.get("fixedColumns") or []
    for col in fixed:
        coll = col.get("musicResponsiveListItemFixedColumnRenderer") or {}
        text = coll.get("text") or {}
        runs = text.get("runs") or []
        if runs:
            candidates.extend(r.get("text", "") for r in runs)
        elif text.get("simpleText"):
            candidates.append(text["simpleText"])
    # playlistVideoRenderer usa lengthText o overlay.
    overlay = renderer.get("overlay") or {}

    def _walk(obj):
        if isinstance(obj, dict):
            for k, v in obj.items():
                if k == "text" and isinstance(v, str):
                    candidates.append(v)
                else:
                    _walk(v)
        elif isinstance(obj, list):
            for it in obj:
                _walk(it)

    _walk(overlay)
    lt = renderer.get("lengthText")
    if isinstance(lt, dict):
        _walk(lt)
    for val in candidates:
        if _DUR_RE.match(val.strip()):
            return val.strip()
    return ""


def _parse_duration(text):
    m = _DUR_RE.match(text.strip())
    if not m:
        return 0.0
    h, mte, ss = (int(m.group(1) or 0), int(m.group(2)), int(m.group(3)))
    return float(h * 3600 + mte * 60 + ss)


def _find_key(node, wanted):
    """Devuelve el primer valor de la clave `wanted` en un subárbol."""
    if isinstance(node, dict):
        for k, v in node.items():
            if k == wanted:
                return v
            r = _find_key(v, wanted)
            if r is not None:
                return r
    elif isinstance(node, list):
        for item in node:
            r = _find_key(item, wanted)
            if r is not None:
                return r
    return None


def _video_id_of(renderer):
    """videoId de un track de playlist (music o playlistVideo renderer)."""
    # playlistItemData.videoId is the canonical field of the music shelf.
    pid = renderer.get("playlistItemData") or {}
    if pid.get("videoId"):
        return pid["videoId"]
    # navigationEndpoint.watchEndpoint (top-level, musicResponsiveListItem)
    nav = renderer.get("navigationEndpoint") or {}
    if (nav.get("watchEndpoint") or {}).get("videoId"):
        return nav["watchEndpoint"]["videoId"]
    # overlay.playNavigationEndpoint.watchEndpoint (mismo renderer).
    overlay = renderer.get("overlay") or {}
    play_nav = overlay.get("content", {}) \
                     .get("musicPlayButtonRenderer", {}) \
                     .get("playNavigationEndpoint") or {}
    if (play_nav.get("watchEndpoint") or {}).get("videoId"):
        return play_nav["watchEndpoint"]["videoId"]
    # renderer plano (playlistVideoRenderer).
    return renderer.get("videoId") or ""


def _set_video_id_of(renderer):
    """setVideoId (id de la fila dentro de la lista) o vacío."""
    pid = renderer.get("playlistItemData") or {}
    if pid.get("playlistSetVideoId"):
        return pid["playlistSetVideoId"]
    raw = _find_key(renderer, "playlistSetVideoId")
    if isinstance(raw, str) and raw:
        return raw
    raw2 = renderer.get("setVideoId")
    return raw2 if isinstance(raw2, str) else ""


def _like_status_of(renderer):
    """likeStatus de la pista ('LIKE'/'DISLIKE'/'INDIFFERENT'), o vacío.

    Vive en menu.menuRenderer.topLevelButtons[].likeButtonRenderer.likeStatus,
    el mismo sitio que usa ytmusicapi. Sólo aparece con sesión iniciada.
    """
    menu = renderer.get("menu") or {}
    top = (menu.get("menuRenderer") or {}).get("topLevelButtons") or []
    for button in top:
        like = button.get("likeButtonRenderer")
        if like:
            status = like.get("likeStatus")
            return status if isinstance(status, str) else ""
    return ""


# En la página del artista la columna del artista de las canciones de
# arriba lleva el número de reproducciones ("19 M reproducciones"), no el
# nombre. Si se toma tal cual, la canción queda con un artista que no
# existe.
_PLAY_COUNT_RE = re.compile(
    r"^\s*[\d.,]+\s*(?:[kmb]|mil|mill[oó]n(?:es)?|billion|million)?\s*"
    r"(?:reproducciones|reproducci[oó]n|plays?|visualizaciones|vistas|views)\s*$",
    re.I)


def _looks_like_play_count(text):
    # YouTube also writes these with non-breaking spaces ("3,3\u00a0M
    # reproducciones"); make them plain so the regex never depends on it.
    t = (text or "").replace("\u00a0", " ").replace("\u202f", " ")
    return bool(_PLAY_COUNT_RE.match(t))


def _track_of(renderer):
    """Convierte un renderer de track (music/playlist o playlistVideo) a mapa."""
    video_id = _video_id_of(renderer)
    if not video_id:
        return None

    title = _title_of(renderer)
    if not title:
        title = _flex_text(renderer, 0)
    if not title:
        return None

    artist = ""
    # musicResponsiveListItemRenderer: columna 1 = artista(es).
    byline = _flex_text(renderer, 1)
    if byline and not _looks_like_play_count(byline):
        # separadores "·" entre artistas en YT Music
        artist = re.sub(r"\s*[·,]\s*", ", ", byline).strip(" -,")
    if not artist:
        # playlistVideoRenderer usa shortBylineText.runs[].text
        sb = renderer.get("shortBylineText") or {}
        runs = sb.get("runs") or []
        if runs:
            artist = "".join(r.get("text", "") for r in runs).strip()
    if not artist:
        artist = _flex_text(renderer, 2)
    if _looks_like_play_count(artist):
        artist = ""

    duration = _parse_duration(_length_text(renderer))
    set_video_id = _set_video_id_of(renderer)

    return {
        "id": video_id,
        "title": title,
        "url": "https://www.youtube.com/watch?v=" + video_id,
        "webpage_url": "https://music.youtube.com/watch?v=" + video_id,
        "channel": artist,
        "duration": duration,
        "thumbnail": _best_thumb(renderer),
        "setVideoId": set_video_id,
        "likeStatus": _like_status_of(renderer),
    }


def _collect_tracks(node, found, seen):
    """Recoge tracks de musicResponsiveListItemRenderer/playlistVideoRenderer."""
    if isinstance(node, dict):
        for key in ("musicResponsiveListItemRenderer", "playlistVideoRenderer"):
            renderer = node.get(key)
            if isinstance(renderer, dict):
                t = _track_of(renderer)
                if t and t["id"] not in seen:
                    seen.add(t["id"])
                    # Carry the renderer type: the artist field alone cannot
                    # tell a song from a video and the old heuristic read a
                    # fake "video" prefix out of it.
                    t["_kind"] = key
                    found.append(t)
        for value in node.values():
            _collect_tracks(value, found, seen)
    elif isinstance(node, list):
        for item in node:
            _collect_tracks(item, found, seen)


def _token_from_items(items):
    """Token de continuación del último continuationItemRenderer de una lista.

    Es el token REAL de la lista de pistas (a diferencia del token de sección,
    que en las playlists lleva a «Sugerencias»)."""
    if not items:
        return None
    last = items[-1]
    cir = last.get("continuationItemRenderer") or {}
    ep = cir.get("continuationEndpoint") or {}
    cmd = ep.get("continuationCommand") or {}
    token = cmd.get("token")
    if isinstance(token, str) and token:
        return token
    commands = ((ep.get("commandExecutorCommand") or {}).get("commands")) or []
    for c in commands:
        cc = c.get("continuationCommand") or {}
        if cc.get("request") == "CONTINUATION_REQUEST_TYPE_BROWSE":
            t = cc.get("token")
            if isinstance(t, str) and t:
                return t
    return None


def _continuation_items(resp):
    """Items de una respuesta de continuación de playlist."""
    for action in resp.get("onResponseReceivedActions") or []:
        items = (action.get("appendContinuationItemsAction") or {}).get(
            "continuationItems"
        )
        if items:
            return items
    shelf = _find_key(resp, "musicPlaylistShelfContinuation")
    if isinstance(shelf, dict):
        return shelf.get("contents") or []
    return []


def playlist(list_id):
    """Tracks de una playlist (browse VL<id> + continuaciones). Rápido.

    Se ciñe al musicPlaylistShelfRenderer (la lista de pistas real) y a su
    token de continuación, para NO colar las «Sugerencias» ni los «relacionados»
    que la página trae aparte."""
    tracks, seen = [], set()
    resp = browse("VL" + list_id)
    shelf = _find_key(resp, "musicPlaylistShelfRenderer")
    if not isinstance(shelf, dict):
        # Lists without a shelf (e.g. some automatic ones): it is taken from
        # the tree.
        found = []
        _collect_tracks(resp, found, seen)
        return found

    items = shelf.get("contents") or []
    found = []
    _collect_tracks(items, found, seen)
    tracks.extend(found)

    token = _token_from_items(items)
    for _ in range(50):
        if not token:
            break
        r = post_json("browse", {"continuation": token})
        items = _continuation_items(r)
        found = []
        _collect_tracks(items, found, seen)
        if not found:
            break
        tracks.extend(found)
        token = _token_from_items(items)
    return tracks


def search(query, limit=40):
    """Búsqueda de canciones en YT Music (endpoint search). Rápido (~0.5 s).

    Devuelve las pistas (canciones + vídeos) en orden de relevancia. Se usa la
    vía interna en vez de arrancar yt-dlp (que tarda ~2.4 s en extraer lo mismo):
    es lo que hace que «buscar» sea casi instantáneo. Los álbumes, listas y
    artistas del resultado se ignoran a propósito: la app busca canciones."""
    resp = post_json("search", {"query": query})
    tracks, seen = [], set()
    _collect_tracks(resp, tracks, seen)
    return tracks[:limit]


# ------------------------------------------------------ artists and discography ----

def _norm(s):
    """Minúsculas sin acentos ni espacios de sobra: para comparar nombres."""
    s = unicodedata.normalize("NFD", str(s or "").lower().strip())
    return "".join(c for c in s if unicodedata.category(c) != "Mn")


def _subtitle_of(renderer):
    """Texto de la(subtítulo) del renderer: suscriptores, año, tipo de disco."""
    sub = renderer.get("subtitle") or {}
    runs = sub.get("runs") or []
    if runs:
        return "".join(r.get("text", "") for r in runs).strip()
    if sub.get("simpleText"):
        return sub["simpleText"].strip()
    return _flex_text(renderer, 1)


_YEAR_RE = re.compile(r"\b(1[89]\d{2}|20\d{2})\b")


def _year_of(text):
    m = _YEAR_RE.search(text or "")
    return int(m.group(1)) if m else 0


def _collect_artists(node, found, seen):
    """Recoge artistas: los browseId de canal (UC…) y de página de artista (MPC…).

    La búsqueda de YT Music trae el artista principal en una tarjeta destacada
    (musicCardShelfRenderer) y los relacionados en una estantería de filas. Las
    filas que son canales de YouTube ajenos («Perfil • @usuario») se descartan:
    sólo cuentan las que se anuncian como «Artista».
    """
    if isinstance(node, dict):
        card = node.get("musicCardShelfRenderer")
        if isinstance(card, dict):
            _artist_from_card(card, found, seen)
        for key in ("musicTwoRowItemRenderer", "musicResponsiveListItemRenderer"):
            renderer = node.get(key)
            if isinstance(renderer, dict):
                bid = _browse_id_of(renderer)
                if not (bid.startswith("UC") or bid.startswith("MPC")):
                    continue
                name = _title_of(renderer) or _flex_text(renderer, 0)
                subtitle = _subtitle_of(renderer)
                if "artista" not in _norm(subtitle):
                    continue
                if not name or bid in seen:
                    continue
                seen.add(bid)
                found.append({
                    "name": name,
                    "browseId": bid,
                    "thumb": _best_thumb(renderer),
                    "subtitle": subtitle,
                })
        for value in node.values():
            _collect_artists(value, found, seen)
    elif isinstance(node, list):
        for item in node:
            _collect_artists(item, found, seen)


def _artist_from_card(card, found, seen):
    """Artista destacado de la búsqueda: la tarjeta del resultado principal."""
    title = card.get("title") or {}
    runs = title.get("runs") or []
    name = ""
    bid = ""
    if runs:
        name = (runs[0].get("text") or "").strip()
        nav = runs[0].get("navigationEndpoint") or {}
        bid = (nav.get("browseEndpoint") or {}).get("browseId") or ""
    if not bid:
        nav = card.get("onTap") or {}
        bid = (nav.get("browseEndpoint") or {}).get("browseId") or ""
    if not name or not bid:
        return
    if not (bid.startswith("UC") or bid.startswith("MPC")) or bid in seen:
        return
    seen.add(bid)
    sub = card.get("subtitle") or {}
    sruns = sub.get("runs") or []
    subtitle = "".join(r.get("text", "") for r in sruns) if sruns \
        else (sub.get("simpleText") or "")
    # It goes first: it is the best match of the search.
    found.insert(0, {
        "name": name,
        "browseId": bid,
        "thumb": _best_thumb(card),
        "subtitle": subtitle,
    })


# Parámetro de la pestaña "Listas de reproducción" de la búsqueda de YT
# Music: devuelve las listas de personas, no los discos ni los mixes.
PLAYLISTS_PARAMS = "EgWKAQIoAWoKEAkQChAFEAMQBA%3D%3D"


def _playlist_id_of(renderer):
    """Id de la lista de un resultado.

    El botón de reproducir lo trae suelto (watchPlaylistEndpoint); si no está,
    el browseId viene como VL<id>."""
    overlay = renderer.get("overlay") or {}
    play = ((overlay.get("musicItemThumbnailOverlayRenderer") or {})
            .get("content") or {}).get("musicPlayButtonRenderer") or {}
    pid = ((play.get("playNavigationEndpoint") or {})
           .get("watchPlaylistEndpoint") or {}).get("playlistId") or ""
    if not pid:
        bid = _browse_id_of(renderer)
        if bid.startswith("VL"):
            pid = bid[2:]
    return pid


def _collect_playlists(node, found, seen):
    """Listas de reproducción de un resultado de búsqueda.

    Solo las de personas (PL...): la pestaña también cuela discos con id OLAK
    y mixes, y esos no se abren como lista ajena."""
    if isinstance(node, dict):
        renderer = node.get("musicResponsiveListItemRenderer")
        if isinstance(renderer, dict):
            pid = _playlist_id_of(renderer)
            title = _flex_text(renderer, 0) or _title_of(renderer)
            if pid.startswith("PL") and title and pid not in seen:
                seen.add(pid)
                found.append({
                    "title": title,
                    "id": pid,
                    "thumb": _best_thumb(renderer),
                    "subtitle": _flex_text(renderer, 1),
                })
        for value in node.values():
            _collect_playlists(value, found, seen)
    elif isinstance(node, list):
        for item in node:
            _collect_playlists(item, found, seen)


def search_playlists(query, limit=10):
    """Listas de reproducción de una búsqueda en YT Music."""
    resp = post_json("search", {"query": query, "params": PLAYLISTS_PARAMS},
                     anon=True)
    found, seen = [], set()
    _collect_playlists(resp, found, seen)
    return found[:limit]


def search_artists(query, limit=12):
    """Artistas del resultado de una búsqueda en YT Music (no canciones)."""
    resp = post_json("search", {"query": query}, anon=True)
    found, seen = [], set()
    _collect_artists(resp, found, seen)
    return found[:limit]


# browseId prefixes that in an artist page are NOT an album of their own:
# playlists (VL), channels (UC), the page itself (MPC), radios (RD/LP/VP/SE),
# secciones (LA/FE/SP/MPU).
_NOT_AN_ALBUM = ("VL", "UC", "MPC", "RD", "LA", "FE", "SP", "MPU", "LP",
                 "VP", "SE")


def _collect_albums(node, found, seen, artist_norm):
    """Recoge discos (álbum/sencillo/EP/B.S.O.) de la discografía de un artista.

    `artist_norm` es el nombre del artista normalizado: una página de artista
    también trae carruseles de discos de OTHER (colaboraciones, «similar a…»),
    y se descartan comparando el subtítulo del elemento con ese nombre.
    """
    if isinstance(node, dict):
        for key in ("musicTwoRowItemRenderer", "musicResponsiveListItemRenderer"):
            renderer = node.get(key)
            if isinstance(renderer, dict):
                bid = _browse_id_of(renderer)
                if not bid or any(bid.startswith(p) for p in _NOT_AN_ALBUM):
                    continue
                title = _title_of(renderer) or _flex_text(renderer, 0)
                if not title or bid in seen:
                    continue
                sub = _subtitle_of(renderer)
                sn = _norm(sub)
                if artist_norm and sn \
                        and artist_norm not in sn and sn not in artist_norm:
                    continue
                seen.add(bid)
                found.append({
                    "title": title,
                    "browseId": bid,
                    "thumb": _best_thumb(renderer),
                    "subtitle": sub,
                    "year": _year_of(sub),
                })
        for value in node.values():
            _collect_albums(value, found, seen, artist_norm)
    elif isinstance(node, list):
        for item in node:
            _collect_albums(item, found, seen, artist_norm)


def artist_discography(browse_id, artist_name=""):
    """Discografía completa de un artista: álbumes, sencillos, EPs… del más
    nuevo primero.

    La página de artista normal (UC… o MPC…) sólo trae carruseles de 10
    elementos; la página «MPAD<id>» (la que abre su botón «Más») es la que
    lista TODAS las grabaciones en una sola respuesta.
    """
    bid = (browse_id or "").strip()
    if not bid:
        return []
    target = bid if bid.startswith("MPAD") else "MPAD" + bid
    resp = browse(target, anon=True)
    albums, seen = [], set()
    _collect_albums(resp, albums, seen, "")
    # The ones without a date go last, and within the same year
    # alphabetically.
    albums.sort(key=lambda a: (-a["year"], str(a["title"]).lower()))
    return albums[:80]


# ---- artist page (the sections the app paints) -----------------------------
# The artist page (UC.../MPC...) is a pile of shelves: top songs
# (musicShelfRenderer with playable rows), albums, singles and EPs, radios
# and playlists of the artist, and similar artists. The discography
# (MPAD...) is asked separately because it is the complete list of
# releases, which the shelves cut to 10. The shelf labels arrive in the
# language of the account.

def _plain_text(node):
    """Texto plano de un nodo {runs|simpleText} (títulos de sección)."""
    if isinstance(node, str):
        return node.strip()
    if isinstance(node, dict):
        runs = node.get("runs") or []
        if runs:
            return "".join(r.get("text", "") for r in runs).strip()
        if node.get("simpleText"):
            return str(node["simpleText"]).strip()
        for key in ("title", "text"):
            if key in node:
                t = _plain_text(node[key])
                if t:
                    return t
    return ""


def _section_title(renderer):
    """Título de una estantería: en la cabecera (carrusel) o en el shelf."""
    hdr = renderer.get("header")
    if isinstance(hdr, dict):
        basic = hdr.get("musicCarouselShelfBasicHeaderRenderer") or {}
        t = _plain_text(basic.get("title"))
        if t:
            return t
    return _plain_text(renderer.get("title"))


def _section_kind(title):
    """Traduce el título de la estantería a una clave de la app."""
    t = _norm(title)
    if "cancion" in t or "escuchad" in t or t.startswith("song") \
            or "most played" in t or "popular" in t:
        return "songs"
    if "single" in t or t.endswith(" eps") or " ep " in (" " + t + " "):
        return "singles"
    if "album" in t:
        return "albums"
    if "radio" in t:
        return "radios"
    if "lista" in t or "playlist" in t:
        return "playlists"
    if "video" in t or "videoclip" in t:
        return "videos"
    if "guste" in t or "similar" in t or "relacionad" in t or "fans" in t:
        return "similar"
    return "other"


def _shelves(resp):
    """Estanterías de la respuesta EN ORDEN (el de la página)."""
    out = []

    def walk(node):
        if isinstance(node, dict):
            for key in ("musicShelfRenderer", "musicCarouselShelfRenderer"):
                r = node.get(key)
                if isinstance(r, dict):
                    out.append(r)
            for k, v in node.items():
                if k not in ("musicShelfRenderer", "musicCarouselShelfRenderer"):
                    walk(v)
        elif isinstance(node, list):
            for item in node:
                walk(item)

    walk(resp)
    return out


def _two_rows(shelf):
    for c in shelf.get("contents") or []:
        if isinstance(c, dict):
            r = c.get("musicTwoRowItemRenderer")
            if isinstance(r, dict):
                yield r


def _release_of(renderer):
    """Álbum/sencillo de una tarjeta de dos filas."""
    bid = _browse_id_of(renderer)
    title = _title_of(renderer) or _flex_text(renderer, 0)
    if not bid or not title:
        return None
    sub = _subtitle_of(renderer)
    return {
        "title": title,
        "browseId": bid,
        "thumb": _best_thumb(renderer),
        "subtitle": sub,
        "year": _year_of(sub),
    }


def _similar_of(renderer):
    """Artista de una tarjeta de dos filas (canal UC… o página MPC…)."""
    bid = _browse_id_of(renderer)
    if not bid or not bid.startswith(("UC", "MPC")):
        return None
    name = _title_of(renderer) or _flex_text(renderer, 0)
    if not name:
        return None
    return {
        "name": name,
        "browseId": bid,
        "thumb": _best_thumb(renderer),
        "subtitle": _subtitle_of(renderer),
    }


def _list_of(renderer):
    """Playlist/radio (VL…) de una tarjeta: la app la abre por su id."""
    bid = _browse_id_of(renderer)
    title = _title_of(renderer) or _flex_text(renderer, 0)
    if not bid or not bid.startswith("VL") or not title:
        return None
    return {
        "title": title,
        "id": bid[2:],            # sin el prefijo VL (id de playlist)
        "thumb": _best_thumb(renderer),
        "subtitle": _subtitle_of(renderer),
    }


def artist_page(browse_id, artist_name=""):
    """Página del artista en secciones: canciones, álbumes, singles, radios y
    artistas similares, más la discografía completa (para «Reproducir todo»)."""
    bid = (browse_id or "").strip()
    if not bid:
        return {}
    resp = browse(bid, anon=True)
    page = {
        "name": artist_name or "",
        "thumb": "",
        "subtitle": "",
        "songs": [],
        "albums": [],
        "singles": [],
        "radios": [],
        "similar": [],
        "discography": [],
    }
    # Header (name and portrait are the good ones: the ones from the search
    # come small).
    h = _find_key(resp, "musicImmersiveHeaderRenderer")
    if not isinstance(h, dict):
        h = _find_key(resp, "musicVisualHeaderRenderer")
    if isinstance(h, dict):
        nm = _plain_text(h.get("title"))
        if nm:
            page["name"] = nm
        th = _square_thumb(_best_thumb(h))
        if th:
            page["thumb"] = th
    songs_seen = set()
    for shelf in _shelves(resp):
        kind = _section_kind(_section_title(shelf))
        if kind == "songs":
            for c in shelf.get("contents") or []:
                r = (c or {}).get("musicResponsiveListItemRenderer") or {}
                t = _track_of(r) if r else None
                if t and t["id"] not in songs_seen:
                    songs_seen.add(t["id"])
                    # Esta página lista canciones del propio artista: si la
                    # fila no trae un artista enlazado, el artista es él y
                    # no el texto de la columna (que ahí son las
                    # reproducciones).
                    if not _nav_artist(r):
                        t["channel"] = page["name"]
                    page["songs"].append(t)
        elif kind in ("albums", "singles"):
            bucket = page[kind]
            have = {x["browseId"] for x in bucket}
            for r in _two_rows(shelf):
                it = _release_of(r)
                if it and it["browseId"] not in have:
                    have.add(it["browseId"])
                    bucket.append(it)
        elif kind in ("radios", "playlists"):
            have = {x["id"] for x in page["radios"]}
            for r in _two_rows(shelf):
                it = _list_of(r)
                if it and it["id"] not in have:
                    have.add(it["id"])
                    page["radios"].append(it)
        elif kind == "similar":
            have = {x["browseId"] for x in page["similar"]}
            for r in _two_rows(shelf):
                it = _similar_of(r)
                if it and it["browseId"] not in have:
                    have.add(it["browseId"])
                    page["similar"].append(it)
    page["songs"] = page["songs"][:10]
    page["albums"] = page["albums"][:20]
    page["singles"] = page["singles"][:20]
    page["radios"] = page["radios"][:20]
    page["similar"] = page["similar"][:20]
    try:
        page["discography"] = artist_discography(bid, page["name"])
    except Exception:
        # The page is usable as it is: when the discography fails, "Play all"
        # uses the albums and singles of the shelves.
        page["discography"] = []
    return page


def _nav_artist(renderer):
    """Artista de la columna 1 que tenga enlace a canal/página de artista (UC/MPC).

    En las filas de álbum la columna del artista puede faltar (y la siguiente
    es el número de reproducciones): sólo cuentan los tramos enlazados.
    """
    cols = renderer.get("flexColumns") or []
    if len(cols) < 2:
        return ""
    col = cols[1].get("musicResponsiveListItemFlexColumnRenderer") or {}
    runs = ((col.get("text") or {}).get("runs") or [])
    parts = []
    for r in runs:
        be = ((r.get("navigationEndpoint") or {}).get("browseEndpoint") or {})
        bid = be.get("browseId") or ""
        if bid.startswith(("UC", "MPC")) and r.get("text"):
            parts.append(r["text"].strip())
    if not parts:
        return ""
    return ", ".join(parts)


def _header_artist(resp):
    """Artista principal de la cabecera de un álbum/sencillo (straplineTextOne)."""
    strap = _find_key(resp, "straplineTextOne")
    if isinstance(strap, dict):
        runs = strap.get("runs") or []
        if runs and runs[0].get("text"):
            return runs[0]["text"].strip()
    return ""


def _collect_album_tracks(node, found, seen):
    """Como _collect_tracks pero con el artista por enlace de canal (UC…)."""
    if isinstance(node, dict):
        for key in ("musicResponsiveListItemRenderer", "playlistVideoRenderer"):
            renderer = node.get(key)
            if isinstance(renderer, dict):
                t = _track_of(renderer)
                if t and t["id"] not in seen:
                    seen.add(t["id"])
                    artist = _nav_artist(renderer) or _nav_artist_of_sb(renderer)
                    if artist:
                        t["channel"] = artist
                    found.append(t)
        for value in node.values():
            _collect_album_tracks(value, found, seen)
    elif isinstance(node, list):
        for item in node:
            _collect_album_tracks(item, found, seen)


def _nav_artist_of_sb(renderer):
    """Artista enlazado en shortBylineText (playlistVideoRenderer)."""
    sb = renderer.get("shortBylineText") or {}
    parts = []
    for r in sb.get("runs") or []:
        be = ((r.get("navigationEndpoint") or {}).get("browseEndpoint") or {})
        bid = be.get("browseId") or ""
        if bid.startswith(("UC", "MPC")) and r.get("text"):
            parts.append(r["text"].strip())
    return ", ".join(parts) if parts else ""


def album_tracks(browse_id, limit=200, data=None):
    """Pistas de un álbum/sencillo (browse + continuación de su estantería).

    `data` permite reutilizar una respuesta ya descargada (albuminfo pide
    la lista de audio y las pistas en la misma consulta)."""
    resp = data if isinstance(data, dict) else browse(browse_id, anon=True)
    tracks, seen = [], set()
    shelf = _find_key(resp, "musicShelfRenderer")
    items = shelf.get("contents") if isinstance(shelf, dict) else []
    _collect_album_tracks(items, tracks, seen)

    token = _token_from_items(items) if items else None
    for _ in range(12):
        if not token:
            break
        r = post_json("browse", {"continuation": token}, anon=True)
        items = _continuation_items(r)
        if not items:
            cont = r.get("continuationContents") or {}
            shelf_cont = cont.get("musicShelfContinuation") or {}
            items = shelf_cont.get("contents") or []
        found = []
        _collect_album_tracks(items, found, seen)
        if not found:
            break
        tracks.extend(found)
        token = _token_from_items(items)

    if not tracks:   # estructura inesperada: recoger del árbol entero
        _collect_album_tracks(resp, tracks, seen)

    # Without a link per row (albums with no artist column): the header's.
    hdr_artist = _header_artist(resp)
    if hdr_artist:
        for t in tracks:
            ch = (t.get("channel") or "").strip()
            if not ch or "reproducc" in ch.lower() or "view" in ch.lower():
                t["channel"] = hdr_artist
    return tracks[:limit]


def top_track(query, limit=5):
    """Pista principal de un artista: su canción más escuchada.

    Busca artistas y toma la primera fila de la página del más relevante: la
    primera musicResponsiveListItemRenderer con botón de reproducción (el
    watchEndpoint del overlay) es el tema top de la sección «canciones
    principales». Devuelve la pista completa (id, título, artista, miniatura)
    para sembrar la radio del artista (RDAMVM sobre ella)."""
    artists = search_artists(query, limit=limit)
    if not artists:
        return None
    page = browse(artists[0]["browseId"], anon=True)
    row = _first_top_row(page)
    if not row:
        return None
    track = _track_of(row)
    if not track:
        return None
    track["artist"] = artists[0].get("name", query)
    return track


def _first_top_row(node):
    """Primera musicResponsiveListItemRenderer con watchEndpoint de reproducción."""
    if isinstance(node, dict):
        row = _playable_row(node)
        if row:
            return row
        for value in node.values():
            found = _first_top_row(value)
            if found:
                return found
    elif isinstance(node, list):
        for item in node:
            found = _first_top_row(item)
            if found:
                return found
    return None


def _playable_row(renderer):
    """El renderer si es una fila de pista con botón de reproducción, else None."""
    item = renderer.get("musicResponsiveListItemRenderer")
    if not isinstance(item, dict):
        return None
    overlay = (item.get("overlay") or {}).get("musicItemThumbnailOverlayRenderer")
    if not isinstance(overlay, dict):
        return None
    ep = ((overlay.get("content") or {}).get("musicPlayButtonRenderer") or {}
          ).get("playNavigationEndpoint") or {}
    return item if ep.get("watchEndpoint", {}).get("videoId") else None


def library():
    """Playlists guardadas/creadas del usuario."""
    for browse_id in LIBRARY_IDS:
        # The ids are alternatives: a transient failure of the first one
        # must not abort the loop and leave "My lists" empty.
        try:
            data = browse(browse_id)
        except Exception as exc:
            print(f"browse {browse_id}: {exc}", file=sys.stderr)
            continue
        found, seen = [], set()
        _collect(data, found, seen)
        if found:
            return found
    return []


def _description_of(header):
    """Texto de la descripción de una lista (musicDescriptionShelfRenderer)."""
    if not isinstance(header, dict):
        return ""
    node = header.get("description") or {}
    shelf = node.get("musicDescriptionShelfRenderer") or {}
    desc = shelf.get("description") or {}
    runs = desc.get("runs") or []
    if runs:
        return "".join(r.get("text", "") for r in runs).strip()
    return (desc.get("simpleText") or "").strip()


def playlist_info(list_id):
    """Metadatos de una lista: título, descripción, privacidad y propiedad.

    La privacidad ("PUBLIC"/"PRIVATE"/"UNLISTED") y la propiedad sólo se pueden
    leer de una lista PROPIA: la página trae entonces
    musicEditablePlaylistDetailHeaderRenderer con un campo `privacy`."""
    data = browse("VL" + list_id)
    editable = _find_key(data, "musicEditablePlaylistDetailHeaderRenderer")
    owned = editable is not None
    header = None
    if owned:
        header = _find_key(editable, "musicResponsiveHeaderRenderer")
    if header is None:
        header = _find_key(data, "musicDetailHeaderRenderer")
    if header is None:
        header = _find_key(data, "musicResponsiveHeaderRenderer")

    count = 0
    if isinstance(header, dict):
        st2 = header.get("secondSubtitle") or {}
        text = "".join(r.get("text", "") for r in (st2.get("runs") or []))
        m = re.search(r"(\d[\d.,]*)\s+(?:pistas|songs|tracks|videos|canci)", text)
        if m:
            count = int(re.sub(r"[^\d]", "", m.group(1)) or 0)

    return {
        "id": list_id,
        "title": _title_of(header) if isinstance(header, dict) else "",
        "description": _description_of(header),
        "privacy": (_find_key(editable, "privacy") or "") if owned else "",
        "owned": owned,
        "count": count,
        # Cover of the list (the one seen in YouTube Music): the downloads
        # library uses it for the card of the list, instead of the cover of its
        # first track.
        "thumb": _best_thumb(header) if isinstance(header, dict) else "",
    }


# -------------------------------------------------------------- management -----

PRIVACY_STATUSES = ("PUBLIC", "PRIVATE", "UNLISTED")


def create_playlist(title, private):
    """Crea una lista (pública por defecto) y devuelve su id."""
    title = (title or "").strip()
    if not title:
        raise YtmError("la lista necesita un nombre")
    body = {
        "title": title,
        "description": "",
        "privacyStatus": "PRIVATE" if private else "PUBLIC",
    }
    resp = post_json("playlist/create", body)
    playlist_id = resp.get("playlistId")
    if not playlist_id:
        raise YtmError("no se pudo crear la lista")
    return playlist_id


def edit_playlist(playlist_id, title=None, privacy=None):
    """Renombra y/o cambia la privacidad de una lista propia."""
    actions = []
    if title:
        actions.append(
            {"action": "ACTION_SET_PLAYLIST_NAME", "playlistName": title}
        )
    if privacy:
        privacy = privacy.upper()
        if privacy not in PRIVACY_STATUSES:
            raise YtmError("privacidad inválida: %s" % privacy)
        actions.append(
            {"action": "ACTION_SET_PLAYLIST_PRIVACY", "playlistPrivacy": privacy}
        )
    if not actions:
        return {"status": "ok"}
    return post_json(
        "browse/edit_playlist", {"playlistId": playlist_id, "actions": actions}
    )


def delete_playlist(playlist_id):
    """Elimina una lista propia."""
    return post_json("playlist/delete", {"playlistId": playlist_id})


# ----------------------------------------------------------- interaction ----

def rate(video_id, rating):
    """Vota una canción (LIKE/DISLIKE/INDIFFERENT)."""
    rating = (rating or "").upper()
    if rating not in LIKE_STATUSES:
        raise YtmError("rating debe ser LIKE, DISLIKE o INDIFFERENT")
    if rating == "LIKE":
        endpoint = "like/like"
    elif rating == "DISLIKE":
        endpoint = "like/dislike"
    else:
        endpoint = "like/removelike"
    return post_json(endpoint, {"target": {"videoId": video_id}})


def add_playlist_item(playlist_id, video_id):
    """Añade una pista a una playlist del usuario (debe ser VL... propietaria)."""
    return post_json(
        "browse/edit_playlist",
        {
            "playlistId": playlist_id,
            "actions": [
                {"action": "ACTION_ADD_VIDEO", "addedVideoId": video_id}
            ],
        },
    )


def remove_playlist_item(playlist_id, video_id, set_video_id):
    """Quita una pista de una playlist del usuario (requiere setVideoId)."""
    if not set_video_id:
        raise YtmError("falta setVideoId (consulta primero playlist)")
    return post_json(
        "browse/edit_playlist",
        {
            "playlistId": playlist_id,
            "actions": [
                {
                    "action": "ACTION_REMOVE_VIDEO",
                    "removedVideoId": video_id,
                    "setVideoId": set_video_id,
                }
            ],
        },
    )


def move_playlist_item(playlist_id, set_video_id, neighbor_set_video_id, before):
    """Reordena una pista dentro de una playlist propia.

    `before` = True  -> mueve la pista JUSTO ANTES del vecino.
    `before` = False -> la mueve JUSTO DESPUÉS del vecino (ACTION_MOVE_VIDEO_AFTER).
    """
    if not set_video_id or not neighbor_set_video_id:
        raise YtmError("faltan setVideoId para reordenar")
    if before:
        action = {
            "action": "ACTION_MOVE_VIDEO_BEFORE",
            "setVideoId": set_video_id,
            "movedSetVideoIdSuccessor": neighbor_set_video_id,
        }
    else:
        action = {
            "action": "ACTION_MOVE_VIDEO_AFTER",
            "setVideoId": set_video_id,
            "movedSetVideoIdPredecessor": neighbor_set_video_id,
        }
    return post_json(
        "browse/edit_playlist",
        {"playlistId": playlist_id, "actions": [action]},
    )


# ------------------------------------------------------------------- cli ----

def cmd_library():
    items = library()
    json.dump(items, sys.stdout, ensure_ascii=False)
    sys.stdout.write("\n")
    return 0


def cmd_playlist(list_id):
    tracks = playlist(list_id)
    json.dump({"entries": tracks}, sys.stdout, ensure_ascii=False)
    sys.stdout.write("\n")
    return 0


def cmd_search(query):
    # Fetch a wider window: the limit in search() is applied to the API order,
    # which is arbitrary. Ranking first and cutting afterwards keeps the best
    # matches instead of discarding them before they are scored.
    tracks = search(query, limit=80)
    # The raw API mixes versions, podcasts and odd videos in an arbitrary
    # order. We reorder: song first, then video and anything else, and
    # within each type the one whose title is closest to the query wins -
    # that way "creep" returns Radiohead's first and not the cover of the
    # cousin who uploaded a live one. Ties: the API's order.
    tracks.sort(key=lambda e: _search_rank(e, query))
    json.dump({"entries": tracks[:40]}, sys.stdout, ensure_ascii=False)
    sys.stdout.write("\n")
    return 0


def _search_rank(e, query):
    ch = str(e.get("channel") or "")
    title = str(e.get("title") or "")
    # The channel label ("Canción •", "Vídeo •") is what actually tells a
    # song from a video in search results: _kind is "musicResponsive..." for
    # both. Use the label first and keep _kind only as a fallback.
    parts = [p.strip().lower() for p in ch.split("•")]
    label = parts[0] if parts and parts[0] else ""
    kind = str(e.get("_kind") or "").lower()
    if label in ("canción", "cancion", "song"):
        typ = 0
    elif label in ("vídeo", "video"):
        typ = 1
    elif kind == "musicresponsivelistitemrenderer":
        typ = 0
    elif kind == "playlistvideorenderer":
        typ = 1
    else:
        typ = 2
    nq = _norm(query)
    nt = _norm(title)
    nt_clean = _norm(_strip_parens(title))
    # Rungs: 0 identical title as it is; 1 the same title after dropping the
    # decorations (the "(Acoustic)" of the cover); 2 it contains it; 3 the
    # rest. That way a clean match of the query goes before any version with
    # a suffix, and all of them before videos and podcasts.
    exact = 0 if nt == nq else 1 if nt_clean == nq else \
        2 if nq and nq in nt else 3
    in_ch = 0 if nq and nq in _norm(ch) else 1
    return (typ, exact, in_ch)


def cmd_artists(query):
    artists = search_artists(query)
    json.dump({"artists": artists}, sys.stdout, ensure_ascii=False)
    sys.stdout.write("\n")
    return 0


def cmd_playlists(query):
    playlists = search_playlists(query)
    json.dump({"playlists": playlists}, sys.stdout, ensure_ascii=False)
    sys.stdout.write("\n")
    return 0


def cmd_artist(browse_id, name=""):
    albums = artist_discography(browse_id, name)
    json.dump({"albums": albums}, sys.stdout, ensure_ascii=False)
    sys.stdout.write("\n")
    return 0


def cmd_artistpage(browse_id, name=""):
    page = artist_page(browse_id, name)
    json.dump(page, sys.stdout, ensure_ascii=False)
    sys.stdout.write("\n")
    return 0


def album_playlist_id_from(data):
    """Igual que album_playlist_id pero sobre una respuesta ya bajada."""
    for key in ("musicResponsiveHeaderRenderer", "musicDetailHeaderRenderer"):
        header = _find_key(data, key)
        if not isinstance(header, dict):
            continue
        for button in header.get("buttons") or []:
            play = (button or {}).get("musicPlayButtonRenderer") or {}
            endpoint = play.get("playNavigationEndpoint") or {}
            pid = (endpoint.get("watchPlaylistEndpoint") or {}).get("playlistId") or ""
            if pid.startswith("OLAK5uy_"):
                return pid
    # Albums with no play button in the header: the first audio list that
    # shows up in the answer.
    m = re.search(r"OLAK5uy_[A-Za-z0-9_-]{20,}", json.dumps(data))
    return m.group(0) if m else ""


def album_playlist_id(browse_id):
    """Id de la lista de audio (OLAK5uy…) de un álbum/sencillo.

    Es la lista que YouTube Music genera para el disco: la que yt-dlp sabe
    enumerar y descargar entera (una carpeta = un disco)."""
    return album_playlist_id_from(browse(browse_id, anon=True))


def cmd_album(browse_id):
    tracks = album_tracks(browse_id)
    json.dump({"entries": tracks}, sys.stdout, ensure_ascii=False)
    sys.stdout.write("\n")
    return 0


def cmd_albuminfo(browse_id):
    # One single query: the audio list (for yt-dlp) and the titles of its
    # tracks (so a single that is already inside a record of the same
    # discography is not downloaded again).
    data = browse(browse_id, anon=True)
    pid = album_playlist_id_from(data)
    try:
        tracks = album_tracks(browse_id, limit=200, data=data)
    except Exception:
        tracks = []
    json.dump({"id": browse_id,
               "playlistId": pid,
               "tracks": [{"videoId": t.get("id", ""),
                           "title": t.get("title", "")} for t in tracks]},
              sys.stdout, ensure_ascii=False)
    sys.stdout.write("\n")
    return 0


def cmd_toptrack(query):
    top = top_track(query)
    if not top:
        raise YtmError("no se encontró una pista principal para %r" % query)
    out = dict(top)
    out["videoId"] = top["id"]   # lo consume Catalog (resolveArtistRadio)
    json.dump(out, sys.stdout, ensure_ascii=False)
    sys.stdout.write("\n")
    return 0


def _strip_parens(t):
    """Quita paréntesis/corchetes y sufijos del tipo '(Official Video)',
    '(Lyrics)', '[HD]' para comparar el título 'de verdad'."""
    t = re.sub(r"[\(\[].*?[\)\]]", " ", str(t or ""))
    t = re.sub(r"\b(official|lyrics?|lyric|video|audio|hd|hq|remaster(ed)?|"
               r"4k|1080p|720p)\b", " ", t.lower())
    return re.sub(r"\s+", " ", t).strip(" -–—:.")


def alternate_track(artist, title, exclude_id="", duration=0.0):
    """Busca en YT Music la MISMA canción y devuelve el primer vídeo que la
    representa, descartando el id estropeado. Los resultados de búsqueda de YT
    Music son siempre vídeos reproducibles, así que un candidato que pasa el
    filtro de título/artista sirve para sustituir el original muerto."""
    q = ("%s %s" % (artist or "", title or "")).strip()
    if not q:
        return None
    want_t = _norm(_strip_parens(title))
    want_a = _norm(artist)
    cands = search(q, limit=15)
    best, best_score = None, -1e9
    for idx, c in enumerate(cands):
        if exclude_id and c.get("id") == exclude_id:
            continue
        ct = _norm(_strip_parens(c.get("title", "")))
        ca = _norm(c.get("channel", ""))
        if not ct or not want_t:
            continue
        # The title weighs the most; if it shares no prefix it is dropped.
        if not (ct == want_t or ct.startswith(want_t) or want_t.startswith(ct)):
            # A chance for a very long title to match by words.
            wt, wc = set(want_t.split()), set(ct.split())
            inter = len(wt & wc)
            if not inter or inter / max(1, len(wt)) < 0.6:
                continue
        score = 40
        if ct == want_t:
            score += 40
        # Matching artist (one contains the other, in any order).
        if want_a and ca and (want_a in ca or ca in want_a):
            score += 30
        dur = float(c.get("duration") or 0)
        if duration and dur:
            d = abs(dur - float(duration))
            score += 20 if d <= 5 else (10 if d <= 20 else 0 if d <= 45 else -10)
        score -= idx   # desempata por relevancia del buscador
        if score > best_score:
            best, best_score = c, score
    return best


def cmd_alternate(spec, duration=0.0):
    # spec arrives as "artist\ttitle\tid-to-exclude" (the id travels apart
    # from the title so the separator is not lost in names with spaces).
    parts = spec.split("\t")
    artist = parts[0] if parts else ""
    title = parts[1] if len(parts) > 1 else ""
    exclude = parts[2] if len(parts) > 2 else ""
    t = alternate_track(artist, title, exclude, duration)
    if not t:
        raise YtmError("no hay vídeo alternativo para %r" % spec)
    out = dict(t)
    out["videoId"] = t["id"]
    json.dump(out, sys.stdout, ensure_ascii=False)
    sys.stdout.write("\n")
    return 0


def cmd_rate(video_id, rating):
    resp = rate(video_id, rating)
    json.dump({"status": _status_of(resp)}, sys.stdout)
    sys.stdout.write("\n")
    return 0


def cmd_addpl(playlist_id, video_id):
    resp = add_playlist_item(playlist_id, video_id)
    json.dump({"status": _status_of(resp)}, sys.stdout)
    sys.stdout.write("\n")
    return 0


def cmd_addplmany(playlist_id, video_ids):
    """Añade muchas pistas en una sola petición (hasta 100 por lote)."""
    ids = [v.strip() for v in video_ids if v.strip()][:500]
    if not playlist_id or not ids:
        print("uso: addplmany <playlistId> <videoId>...", file=sys.stderr)
        return 2
    added = 0
    for start in range(0, len(ids), 100):
        batch = ids[start:start + 100]
        actions = [{"action": "ACTION_ADD_VIDEO", "addedVideoId": v}
                   for v in batch]
        post_json("browse/edit_playlist",
                  {"playlistId": playlist_id, "actions": actions})
        added += len(batch)
    json.dump({"status": "ok", "added": added}, sys.stdout)
    sys.stdout.write("\n")
    return 0


def cmd_mergepl(source_id, target_id, limit=500):
    """Copia hasta `limit` pistas de una playlist a otra, sin borrar la original."""
    if not source_id or not target_id:
        print("uso: mergepl <sourceId> <targetId> [limit]", file=sys.stderr)
        return 2
    try:
        n = int(limit)
    except (TypeError, ValueError):
        print("mergepl: el límite debe ser un número", file=sys.stderr)
        return 2
    # playlist() returns the raw list of tracks; cmd_playlist() is the one
    # that wraps it in {"entries": [...]}. Calling .get() on the list here
    # made every merge fail with AttributeError.
    entries = playlist(source_id)[:n]
    ids = [str(e.get("id", "")).split("|")[0] for e in entries]
    ids = [v for v in ids if v]
    if not ids:
        json.dump({"status": "ok", "added": 0}, sys.stdout)
        sys.stdout.write("\n")
        return 0
    return cmd_addplmany(target_id, ids)


def cmd_rmpl(playlist_id, video_id, set_video_id):
    resp = remove_playlist_item(playlist_id, video_id, set_video_id)
    json.dump({"status": _status_of(resp)}, sys.stdout)
    sys.stdout.write("\n")
    return 0


def cmd_movepl(playlist_id, set_video_id, neighbor_set_video_id, before):
    resp = move_playlist_item(playlist_id, set_video_id, neighbor_set_video_id,
                              before)
    json.dump({"status": _status_of(resp)}, sys.stdout)
    sys.stdout.write("\n")
    return 0


def cmd_playlistinfo(list_id):
    info = playlist_info(list_id)
    json.dump(info, sys.stdout, ensure_ascii=False)
    sys.stdout.write("\n")
    return 0


def cmd_createpl(title, private):
    playlist_id = create_playlist(title, private)
    json.dump({"status": "ok", "id": playlist_id}, sys.stdout)
    sys.stdout.write("\n")
    return 0


# ------------------------------------------------------- spotify import ----

_SPOTIFY_ID_RE = re.compile(
    r"(?:open\.spotify\.com/(?:embed/)?playlist/|spotify:playlist:)"
    r"([A-Za-z0-9]+)"
)


def spotify_playlist_id(value):
    """Id de playlist de un enlace público de Spotify (o de un id suelto)."""
    value = (value or "").strip()
    if not value:
        raise YtmError("falta el enlace de la playlist de Spotify")
    m = _SPOTIFY_ID_RE.search(value)
    if m:
        return m.group(1)
    if re.fullmatch(r"[A-Za-z0-9]{10,}", value):
        return value
    raise YtmError("enlace de playlist de Spotify no válido")


def spotify_playlist(playlist_id):
    """(titulo, pistas) del embed público; sin login de Spotify.

    El HTML del embed trae __NEXT_DATA__ con
    props.pageProps.state.data.entity.trackList = [title, subtitle, duration].
    """
    url = "https://open.spotify.com/embed/playlist/" + playlist_id
    req = urllib.request.Request(url, headers={
        "User-Agent": ANON_UA,
        "Accept-Language": "en-US,en;q=0.9",
    })
    try:
        with urllib.request.urlopen(req, timeout=25) as resp:
            html = resp.read().decode("utf-8", "replace")
    except Exception as exc:
        raise YtmError("no se pudo leer la playlist de Spotify: %s" % exc)
    m = re.search(
        r'<script id="__NEXT_DATA__" type="application/json">(.*?)</script>',
        html, re.S,
    )
    if not m:
        raise YtmError("Spotify no devolvió los datos de la playlist")
    try:
        entity = (json.loads(m.group(1))["props"]["pageProps"]["state"]
                  ["data"]["entity"])
    except (ValueError, KeyError, TypeError):
        raise YtmError("formato de playlist de Spotify desconocido")
    title = str(entity.get("title") or "").strip()
    tracks = []
    for raw in entity.get("trackList") or []:
        if not isinstance(raw, dict):
            continue
        name = str(raw.get("title") or "").strip()
        if not name:
            continue
        artist = str(raw.get("subtitle") or "").replace("\xa0", " ").strip()
        tracks.append({"title": name, "artist": artist,
                       "duration": float(raw.get("duration") or 0) / 1000.0})
    return title, tracks


def cmd_importpl(url_or_id, title_arg=""):
    """Importa una playlist pública de Spotify a una lista nueva de YTM."""
    pid = spotify_playlist_id(url_or_id)
    sp_title, entries = spotify_playlist(pid)
    title = (title_arg or "").strip() or sp_title or "Playlist de Spotify"
    if not entries:
        raise YtmError("la playlist de Spotify está vacía")

    ids, skipped = [], 0
    for entry in entries:
        query = (entry["title"] + " " + entry["artist"]).strip()
        try:
            results = search(query, limit=5)
        except YtmError:
            results = []
        vid = results[0].get("id") if results else None
        if not vid or vid in ids:
            skipped += 1
            continue
        ids.append(vid)

    if not ids:
        raise YtmError("ninguna pista se encontró en YouTube Music")

    playlist_id = create_playlist(title, False)
    for vid in ids:
        add_playlist_item(playlist_id, vid)

    json.dump({"status": "ok", "id": playlist_id, "count": len(ids),
               "skipped": skipped, "title": title}, sys.stdout,
              ensure_ascii=False)
    sys.stdout.write("\n")
    return 0


def _collect_liked(node, tracks, seen):
    """Recorre el JSON de forma defensiva y recoge pistas con nombre y artista.

    El formato de LikedSongs*.json cambia entre exportaciones: el nombre viene
    en name/title/track y el artista como lista de objetos {name} o como cadena.
    Cualquier objeto con ambos datos cuenta como pista.
    """
    if isinstance(node, dict):
        name = ""
        for key in ("name", "title", "track"):
            value = node.get(key)
            if isinstance(value, str) and value.strip():
                name = value.strip()
                break
        artist = ""
        artists = node.get("artists")
        if isinstance(artists, list):
            parts = []
            for item in artists:
                value = item.get("name") if isinstance(item, dict) else item
                if isinstance(value, str) and value.strip():
                    parts.append(value.strip())
            artist = ", ".join(parts)
        elif isinstance(node.get("artist"), str):
            artist = node["artist"].strip()
        if name and artist:
            key = (name.casefold(), artist.casefold())
            if key not in seen:
                seen.add(key)
                tracks.append({"title": name, "artist": artist})
        for value in node.values():
            _collect_liked(value, tracks, seen)
    elif isinstance(node, list):
        for value in node:
            _collect_liked(value, tracks, seen)


def cmd_importliked(path, limit=0):
    """Marca como «Me gusta» las canciones de un LikedSongs*.json local."""
    if not path or not os.path.isfile(path):
        raise YtmError("no se encontró el archivo: %s" % path)
    try:
        with open(path, "r", encoding="utf-8-sig") as fh:
            data = json.load(fh)
    except (OSError, ValueError) as exc:
        raise YtmError("no se pudo leer el JSON de Spotify: %s" % exc)
    tracks, seen = [], set()
    _collect_liked(data, tracks, seen)
    if not tracks:
        raise YtmError("no se encontraron canciones en el JSON de Spotify")

    count, skipped = 0, 0
    liked = set()
    for entry in tracks:
        if limit and count >= limit:
            break
        query = (entry["title"] + " " + entry["artist"]).strip()
        try:
            results = search(query, limit=5)
        except YtmError:
            results = []
        vid = results[0].get("id") if results else None
        if not vid or vid in liked:
            skipped += 1
            continue
        try:
            rate(vid, "LIKE")
        except YtmError:
            skipped += 1
            continue
        liked.add(vid)
        count += 1
    if not count:
        raise YtmError("ninguna canción se pudo marcar como Me gusta")

    json.dump({"status": "ok", "count": count, "skipped": skipped}, sys.stdout,
              ensure_ascii=False)
    sys.stdout.write("\n")
    return 0


def cmd_renamepl(list_id, title, privacy=None):
    resp = edit_playlist(list_id, title=title, privacy=privacy)
    json.dump({"status": _status_of(resp)}, sys.stdout)
    sys.stdout.write("\n")
    return 0


def cmd_setplpriv(list_id, private):
    resp = edit_playlist(list_id, privacy="PRIVATE" if private else "PUBLIC")
    json.dump({"status": _status_of(resp)}, sys.stdout)
    sys.stdout.write("\n")
    return 0


def cmd_deletepl(list_id):
    resp = delete_playlist(list_id)
    json.dump({"status": _status_of(resp)}, sys.stdout)
    sys.stdout.write("\n")
    return 0


def _truthy(value):
    return str(value).strip().lower() in ("1", "true", "priv", "private", "privada")


def _status_of(resp):
    # The API sometimes answers 200 with null or a list. A plain .get() on
    # that aborted the command with a traceback instead of a usable result.
    if isinstance(resp, dict):
        return str(resp.get("status", "ok"))
    return "ok"


def main():
    args = sys.argv[1:]
    if not args:
        print(
            "uso: ytm_api.py library | search <q> | playlist <id> | "
            "playlistinfo <id> | "
            "rate <v> <r> | addpl <p> <v> | addplmany <p> <v>... | "
            "mergepl <src> <dst> [limite] | rmpl <p> <v> <s> | "
            "createpl <title> [priv] | importpl <spotify-url-or-id> [title] | "
            "importliked <archivo-json> [limite] | "
            "renamepl <id> <title> | "
            "setplpriv <id> <priv> | deletepl <id>",
            file=sys.stderr,
        )
        return 2
    cmd = args[0]
    try:
        if cmd == "library":
            return cmd_library()
        if cmd == "search":
            if len(args) < 2:
                raise YtmError("falta la consulta de búsqueda")
            return cmd_search(" ".join(args[1:]))
        if cmd == "artists":
            if len(args) < 2:
                raise YtmError("falta la consulta de búsqueda")
            return cmd_artists(" ".join(args[1:]))
        if cmd == "playlists":
            if len(args) < 2:
                raise YtmError("falta la consulta de búsqueda")
            return cmd_playlists(" ".join(args[1:]))
        if cmd == "artist":
            if len(args) < 2:
                raise YtmError("falta el browseId del artista")
            return cmd_artist(args[1], " ".join(args[2:]) if len(args) > 2 else "")
        if cmd == "artistpage":
            if len(args) < 2:
                raise YtmError("falta el browseId del artista")
            return cmd_artistpage(args[1],
                                  " ".join(args[2:]) if len(args) > 2 else "")
        if cmd == "album":
            if len(args) < 2:
                raise YtmError("falta el browseId del álbum")
            return cmd_album(args[1])
        if cmd == "albuminfo":
            if len(args) < 2:
                raise YtmError("falta el browseId del álbum")
            return cmd_albuminfo(args[1])
        if cmd == "alternate":
            if len(args) < 2:
                raise YtmError("falta la pista (artista\\ttítulo\\texcluir)")
            dur = float(args[2]) if len(args) > 2 else 0.0
            return cmd_alternate(args[1], dur)
        if cmd == "toptrack":
            if len(args) < 2:
                raise YtmError("falta el nombre del artista")
            return cmd_toptrack(" ".join(args[1:]))
        if cmd == "playlist":
            if len(args) < 2:
                raise YtmError("falta el id de la playlist")
            return cmd_playlist(args[1])
        if cmd == "playlistinfo":
            if len(args) < 2:
                raise YtmError("falta el id de la playlist")
            return cmd_playlistinfo(args[1])
        if cmd == "rate":
            if len(args) < 3:
                raise YtmError("uso: rate <videoId> <LIKE|DISLIKE|INDIFFERENT>")
            return cmd_rate(args[1], args[2])
        if cmd == "addpl":
            if len(args) < 3:
                raise YtmError("uso: addpl <playlistId> <videoId>")
            return cmd_addpl(args[1], args[2])
        if cmd == "addplmany":
            if len(args) < 3:
                raise YtmError("uso: addplmany <playlistId> <videoId>...")
            return cmd_addplmany(args[1], args[2:])
        if cmd == "mergepl":
            if len(args) < 3:
                raise YtmError("uso: mergepl <sourceId> <targetId> [limite]")
            return cmd_mergepl(args[1], args[2],
                               args[3] if len(args) > 3 else 500)
        if cmd == "rmpl":
            if len(args) < 4:
                raise YtmError("uso: rmpl <playlistId> <videoId> <setVideoId>")
            return cmd_rmpl(args[1], args[2], args[3])
        if cmd == "movepl":
            if len(args) < 5:
                raise YtmError("uso: movepl <playlistId> <setVideoId> "
                               "<vecinoSetVideoId> <before|after>")
            return cmd_movepl(args[1], args[2], args[3],
                              args[4].lower() == "before")
        if cmd == "createpl":
            if len(args) < 2:
                raise YtmError("uso: createpl <title> [priv]")
            return cmd_createpl(args[1], _truthy(args[2]) if len(args) > 2 else False)
        if cmd == "importpl":
            if len(args) < 2:
                raise YtmError("uso: importpl <spotify-url-or-id> [title]")
            return cmd_importpl(args[1], " ".join(args[2:]))
        if cmd == "importliked":
            if len(args) < 2:
                raise YtmError("uso: importliked <archivo-json> [limite]")
            try:
                limit = int(args[2]) if len(args) > 2 else 0
            except ValueError:
                raise YtmError("el límite debe ser un número")
            return cmd_importliked(args[1], limit)
        if cmd == "renamepl":
            if len(args) < 3:
                raise YtmError("uso: renamepl <listId> <title> [priv]")
            priv = None
            if len(args) > 3:
                priv = "PRIVATE" if _truthy(args[3]) else "PUBLIC"
            return cmd_renamepl(args[1], args[2], priv)
        if cmd == "setplpriv":
            if len(args) < 3:
                raise YtmError("uso: setplpriv <listId> <priv>")
            return cmd_setplpriv(args[1], _truthy(args[2]))
        if cmd == "deletepl":
            if len(args) < 2:
                raise YtmError("uso: deletepl <listId>")
            return cmd_deletepl(args[1])
        raise YtmError("comando desconocido: %s" % cmd)
    except YtmError as exc:
        print("ytm_api: %s" % exc, file=sys.stderr)
        return 2


if __name__ == "__main__":
    try:
        sys.exit(main())
    except KeyboardInterrupt:
        sys.exit(130)