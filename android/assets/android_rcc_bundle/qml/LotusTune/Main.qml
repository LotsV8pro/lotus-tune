import QtQuick
import QtQuick.Layouts
import QtQuick.Window
import QtQuick.Dialogs
import QtCore
import "theme.js" as Theme

Window {
    id: root

    // Phone vs desktop: on Android the window fills the screen (the
    // desktop 1320x860 does not fit) and the navigation moves to a
    // bottom bar.
    readonly property bool isPhone: Qt.platform.os === "android"

    width: isPhone ? Screen.width : 1320
    height: isPhone ? Screen.height : 860
    minimumWidth: isPhone ? 360 : 880
    minimumHeight: isPhone ? 480 : 560
    visible: true
    title: qsTr("Lotus Tune")
    color: Sys.bg

    // The app is really in the foreground. `Qt.application.state` changes
    // when HOME is pressed, but the binding is not always re-evaluated in
    // time: it is stored here and notified on change.
    property bool appActive: Qt.application.state === Qt.ApplicationActive
    // Interfaz compacta: espaciados un 10% menores en toda la app.
    property bool compactUi: false
    Connections {
        target: Qt.application
        function onStateChanged() {
            root.appActive = Qt.application.state === Qt.ApplicationActive
            root.updateWarm()
        }
    }
    // The audio "warm-up" is the silent loop that keeps the engine open so
    // a click sounds on the first tap. It is only worth it with the app in
    // front AND with nothing playing: while a song plays the engine is
    // already open, and a second silent stream on the same output is what
    // made the music crackle on some phones.
    Connections {
        target: player
        function onPlayingChanged() { root.updateWarm() }
    }
    property bool _warmActive: false
    function updateWarm() {
        if (typeof sfx === "undefined" || !sfx.setWarm)
            return
        // playingChanged fires several times per song; crossing JNI for
        // the same value on each one was wasted work in the UI thread.
        const want = root.appActive && !player.playing
        if (root._warmActive === want)
            return
        root._warmActive = want
        sfx.setWarm(want)
    }

    Settings {
        category: "window"
        property alias width: root.width
        property alias height: root.height
    }

    // ---- app config (backend `appcfg` context property; guarded until it lands)
    function cfgGet(k) {
        if (typeof appcfg === "undefined")
            return ""
        return String(appcfg.get(k) || "")
    }
    function cfgSet(k, v) {
        if (typeof appcfg === "undefined")
            return
        appcfg.set(k, String(v))
        appcfg.save()
    }

    // Atajos configurables en Ajustes > Atajos. El valor guardado manda;
    // si no hay nada guardado se usan estos por defecto.
    property string shortcutLyrics: cfgGet("shortcutLyrics") || "L"
    property string shortcutQueue: cfgGet("shortcutQueue") || "Q"
    property string shortcutFullscreen: cfgGet("shortcutFullscreen") || "F11"

    function setShortcut(key, seq) {
        // Fixed shortcuts cannot be given to a configurable action: two
        // Shortcut elements with the same sequence act on one key press.
        const reserved = ["F", "M", "R", "S", "Space", "Escape", "Tab",
                          "Ctrl+F", "Ctrl+K", "Ctrl+R", "Ctrl+D", "Ctrl+L",
                          "Ctrl+,", "Ctrl+Space", "Ctrl+Shift+A", "F12",
                          "Left", "Right", "Up", "Down", "[", "]"]
        if (reserved.indexOf(seq) >= 0) {
            root.toast(qsTr("Atajo reservado: %1").arg(seq))
            return
        }
        if ((key === "shortcutLyrics" && seq === root.shortcutQueue)
            || (key === "shortcutLyrics" && seq === root.shortcutFullscreen)
            || (key === "shortcutQueue" && seq === root.shortcutLyrics)
            || (key === "shortcutQueue" && seq === root.shortcutFullscreen)
            || (key === "shortcutFullscreen" && seq === root.shortcutLyrics)
            || (key === "shortcutFullscreen" && seq === root.shortcutQueue)) {
            root.toast(qsTr("Ese atajo ya está en uso"))
            return
        }
        if (key === "shortcutLyrics") root.shortcutLyrics = seq
        else if (key === "shortcutQueue") root.shortcutQueue = seq
        else if (key === "shortcutFullscreen") root.shortcutFullscreen = seq
        else return
        root.cfgSet(key, seq)
    }
    function shortcutValue(key) {
        if (key === "shortcutLyrics") return root.shortcutLyrics
        if (key === "shortcutQueue") return root.shortcutQueue
        if (key === "shortcutFullscreen") return root.shortcutFullscreen
        return ""
    }
    function shortcutDefault(key) {
        if (key === "shortcutFullscreen") return "F11"
        if (key === "shortcutQueue") return "Q"
        return "L"
    }
    // Convierte la tecla pulsada en una secuencia QKeySequence.
    function sequenceFromKeyEvent(e) {
        if (e.key === Qt.Key_Control || e.key === Qt.Key_Shift
                || e.key === Qt.Key_Alt || e.key === Qt.Key_Meta)
            return ""
        var name = ""
        if (e.key >= Qt.Key_F1 && e.key <= Qt.Key_F35)
            name = "F" + (e.key - Qt.Key_F1 + 1)
        else if (e.key >= Qt.Key_A && e.key <= Qt.Key_Z)
            name = String.fromCharCode(e.key)
        else if (e.key >= Qt.Key_0 && e.key <= Qt.Key_9)
            name = String.fromCharCode(e.key)
        else {
            const named = {}
            named[Qt.Key_Space] = "Space"
            named[Qt.Key_Return] = "Return"
            named[Qt.Key_Enter] = "Enter"
            named[Qt.Key_Tab] = "Tab"
            named[Qt.Key_Backspace] = "Backspace"
            named[Qt.Key_Delete] = "Delete"
            named[Qt.Key_Home] = "Home"
            named[Qt.Key_End] = "End"
            named[Qt.Key_PageUp] = "PageUp"
            named[Qt.Key_PageDown] = "PageDown"
            named[Qt.Key_Left] = "Left"
            named[Qt.Key_Right] = "Right"
            named[Qt.Key_Up] = "Up"
            named[Qt.Key_Down] = "Down"
            named[Qt.Key_Escape] = "Escape"
            named[Qt.Key_Minus] = "-"
            named[Qt.Key_Plus] = "+"
            named[Qt.Key_Equal] = "="
            named[Qt.Key_BracketLeft] = "["
            named[Qt.Key_BracketRight] = "]"
            named[Qt.Key_Semicolon] = ";"
            named[Qt.Key_Apostrophe] = "'"
            named[Qt.Key_Comma] = ","
            named[Qt.Key_Period] = "."
            named[Qt.Key_Slash] = "/"
            named[Qt.Key_Backslash] = "\\"
            named[Qt.Key_Grave] = "`"
            name = named[e.key] || ""
        }
        if (name === "") return ""
        var seq = ""
        if (e.modifiers & Qt.ControlModifier) seq += "Ctrl+"
        if (e.modifiers & Qt.AltModifier) seq += "Alt+"
        if (e.modifiers & Qt.ShiftModifier) seq += "Shift+"
        return seq + name
    }
    // Languages offered in Ajustes: the source one, the system option and
    // every code that has a translation in the build.
    function languageCodes() {
        const out = ["system", "es"]
        const av = lang.available
        for (let i = 0; i < av.length; ++i) {
            if (out.indexOf(av[i]) < 0)
                out.push(av[i])
        }
        return out
    }
    function languageLabel(code) {
        return code === "system" ? qsTr("Sistema") : lang.name(code)
    }
    function cfgLogin(src, a, b, c) {
        if (typeof appcfg === "undefined")
            return
        appcfg.saveLogin(src, String(a || ""), String(b || ""), String(c || ""))
    }
    function hexOk(s) {
        return /^#?[0-9a-fA-F]{6}$/.test(String(s || "").trim())
    }

    // ---- YouTube Music Google login (guarded until the Catalog API lands) ----
    function ytmState() {
        if (typeof catalog.loginState === "undefined")
            return "nologin"                 // backend without the login API yet
        return String(catalog.loginState || "")   // "" idle | "waiting" | "ok" | "error"
    }
    function ytmCode() {
        return (typeof catalog.loginCode !== "undefined") ? String(catalog.loginCode || "") : ""
    }
    function sourceState(id) {
        if (typeof sources === "undefined") return ""
        for (var i = 0; i < sources.list.length; i++)
            if (sources.list[i].id === id)
                return sources.list[i].status === "ready" ? "ok" : ""
        return ""
    }
    function ytmUrl() {
        return (typeof catalog.loginUrl !== "undefined") ? String(catalog.loginUrl || "") : ""
    }
    function ytmError() {
        if (typeof catalog.loginError !== "undefined" && catalog.loginError)
            return String(catalog.loginError)
        return qsTr("No se pudo iniciar sesión. Inténtalo de nuevo.")
    }
    // YouTube rejected the saved session (expired, or used from another
    // network). The app keeps working anonymously; it is reported once and
    // the rejected cookie stops being sent (otherwise EVERY list fails).
    Connections {
        target: catalog
        function onSessionExpired() {
            root.toast(qsTr("Sesión de YouTube caducada: vuelve a iniciar sesión para ver tus listas y Me gusta"))
        }
    }
    function ytmOpen() {
        if (root.ytmUrl())
            Qt.openUrlExternally(root.ytmUrl())
    }
    function ytmLogin() {
        if (typeof catalog.loginYTM !== "function") {
            root.toast(qsTr("Actualiza la app"))
            return
        }
        catalog.loginYTM()
    }

    // ---- overlays ------------------------------------------------------
    property bool settingsOpen: false
    property bool launcherOpen: false
    // Remote results of the launcher: typing 3+ characters starts a real
    // search in the active source and the best songs show up in their
    // own block, under "MUSIC". `launcherQ` is the query in flight.
    property var launcherMusic: []
    property string launcherQ: ""
    // A search is on its way (typing, waiting for the catalogue to be free
    // or the sources answering): the launcher shows "Buscando..." instead of
    // "Sin resultados".
    property bool launcherSearching: false
    property bool followSys: true
    property var launcherRows: []

    // ---- new preferences (quality, lyrics, Discord, downloads) ------------
    property bool lyricsEnabled: true
    // Only use the saved lyrics; never ask any network source.
    property bool offlineOnly: false
    // Skip tracks without lyrics when one ends (not on manual next).
    property bool skipNoLyrics: false
    // Lyrics font size delta in px relative to the automatic size.
    // 0 = automatic (the cinema picks the size from the window height).
    property real lyricsFontSize: 0
    function lyricsSizeText() {
        const d = Math.round(root.lyricsFontSize)
        if (d === 0)
            return qsTr("Automático (20–30 px)")
        return qsTr("%1 a %2 px").arg(20 + d).arg(30 + d)
    }
    property bool discordEnabled: false
    // Autoplay: when the queue runs out, YouTube Music is asked for the
    // continuation (a radio seeded with the last track) so the music does
    // not stop. On by default; remembered between sessions.
    property bool autoplayEnabled: true
    // 0 = parar, 1 = repetir la cola, 2 = seguir con radio (por defecto)
    property int queueEndMode: 2
    // "Continue where you left off" at startup (queue + track paused).
    property bool resumeOnOpen: true

    // How many tracks ahead the app pre-resolves. 1..10, set in Ajustes.
    // 0 would leave the first song waiting for yt-dlp, so the slider starts
    // at one. Saved as a string like the other settings.
    property int prefetchCount: 1
    // Sleep timer: 0 = off, otherwise minutes left. Counts down only while
    // music plays; at zero it pauses and shows a toast.
    property int sleepTimerMinutes: 0
    property int sleepRemaining: 0   // seconds left (shown in the player bar)

    // Ajustes > Personalizar ajustes: ids de sección que el usuario oculta.
    // Se guardan como lista separada por comas.
    property var hiddenSections: []

    function loadHiddenSections() {
        const raw = root.cfgGet("hiddenSections")
        root.hiddenSections = raw ? raw.split(",").filter(function(s) { return s !== "" }) : []
    }
    function saveHiddenSections() {
        root.cfgSet("hiddenSections", root.hiddenSections.join(","))
    }
    function isSectionHidden(id) {
        return root.hiddenSections.indexOf(id) >= 0
    }
    function toggleSectionHidden(id) {
        if (id === "personalizar")   // siempre visible para poder deshacer
            return
        if (root.isSectionHidden(id))
            root.hiddenSections = root.hiddenSections.filter(function(s) { return s !== id })
        else
            root.hiddenSections = root.hiddenSections.concat([id])
        root.saveHiddenSections()
    }

    // Size of the cover in the player bar: 0 small, 1 normal, 2 large.
    // 28 / 40 / 56 px. The phone keeps its own compact 40 px cover.
    property int coverSizeMode: 1

    // Home view: 0 cards in horizontal rails, 1 compact rows.
    property int homeViewMode: 0

    // ---- right panel (queue / lyrics) -------------------------------------
    property bool panelOpen: false
    property int panelTab: 0            // 0 = queue, 1 = lyrics

    function openPanel(tab) {
        panelTab = tab
        panelOpen = true
        cfgSet("panelTab", String(panelTab))
        cfgSet("panelOpen", "true")
    }
    function togglePanel(tab) {
        if (panelOpen && panelTab === tab) {
            panelOpen = false
            cfgSet("panelOpen", "false")
        } else
            openPanel(tab)
    }

    // ---- context menu (right click) ----------------------------------
    property bool ctxOpen: false
    property var ctxItems: []
    property real ctxX: 0
    property real ctxY: 0

    // The focus of the text fields is dropped by itself on an outside
    // click, like on the web: MouseNavFilter does it in C++ (Item's
    // containsMousePressed signal does not exist in Qt 6.12). That way the
    // shortcuts (F, L, M, Space...) do not die by staying "typing" in a
    // search box that was already forgotten.

    function showContextMenu(items, x, y) {
        const out = []
        for (var i = 0; items && i < items.length; i++)
            if (items[i])
                out.push(items[i])
        if (out.length === 0)
            return
        root.ctxItems = out
        root.ctxX = x
        root.ctxY = y
        root.ctxOpen = true
    }
    function showTrackMenu(t, x, y) {
        root.showContextMenu(root.trackMenuItems(t), x, y)
    }
    // Context menu of the lyrics in cinema mode (right click/long press
    // on a line). Mirrors the lyrics entries of the track menu.
    function showLyricsMenu(x, y) {
        const items = []
        if (typeof lyrics !== "undefined" && lyrics.hasLyrics) {
            items.push({ label: qsTr("Copiar letra"), icon: "lyrics",
                         action: function() {
                             root.copyToClipboard(lyrics.lyricsText(),
                                                  qsTr("Letra copiada"))
                         } })
            items.push({ label: qsTr("Guardar letra (LRC)"), icon: "download",
                         action: function() {
                             const name = String(root.currentArtist || "")
                                        + " - " + String(root.currentTitle || "")
                                        + ".lrc"
                             const p = (downloads.folder || "") + "/"
                                     + name.replace(/[\\/:*?"<>|]/g, "_")
                             root.toast(lyrics.exportLyrics(p)
                                        ? qsTr("Letra guardada")
                                        : qsTr("No se pudo guardar la letra"))
                         } })
            items.push({ label: qsTr("Compartir letra…"), icon: "share",
                         action: function() {
                             const name = ("compartir-" + String(root.currentTitle || "")
                                           + ".lrc").replace(/[\\/:*?"<>|]/g, "_")
                             let folder = ""
                             if (typeof StandardPaths !== "undefined")
                                 folder = StandardPaths.writableLocation(
                                              StandardPaths.TempLocation)
                             if (!folder)
                                 folder = downloads.folder || ""
                             const p = folder + "/" + name
                             if (lyrics.exportLyrics(p)) {
                                 Qt.openUrlExternally("file://" + p)
                                 root.toast(p)
                             } else
                                 root.toast(qsTr("No se pudo guardar la letra"))
                         } })
        }
        root.showContextMenu(items, x, y)
    }
    function showPlaylistMenu(c, x, y) {
        root.showContextMenu(root.playlistMenuItems(c), x, y)
    }

    // Menu of a compact row in Home: opens the same list as a card click,
    // or plays it like the card's play button.
    function showHomeItemMenu(item, x, y) {
        root.showContextMenu([
            { label: qsTr("Abrir"), icon: "list",
              action: function() { homePage.openListItem(item, false) } },
            { label: qsTr("Reproducir"), icon: "play",
              action: function() { homePage.openListItem(item, true) } }
        ], x, y)
    }

    // Menu (...) of a downloaded list opened as a playlist.
    function showDownloadMenu(folder, name, x, y) {
        const f = String(folder || "")
        const n = String(name || f)
        root.showContextMenu([
            { label: qsTr("Reproducir"), icon: "play",
              action: function() {
                  const arr = libPage.openDownloadTracks
                  if (arr && arr.length > 0)
                      root.playTracks(arr, 0)
              } },
            { separator: true },
            { label: qsTr("Desinstalar descarga"), icon: "trash", danger: true,
              action: function() { root.confirmRemoveDownload(f, n) } }
        ], x, y)
    }

    // ---- list editor (create / rename / privacy) ---------------------------
    property bool editorOpen: false
    property bool editorCreate: true
    property string editorId: ""
    property string editorInfoId: ""
    property string editorTitle: ""
    property bool editorPrivate: false
    property string editorVideoId: ""
    property string editorCloneFrom: ""
    property int editorCloneLimit: 200

    function openCreatePlaylist(videoId, cloneFrom, cloneLimit) {
        root.editorCreate = true
        root.editorId = ""
        root.editorInfoId = ""
        root.editorTitle = ""
        root.editorPrivate = false
        root.editorVideoId = String(videoId || "")
        root.editorCloneFrom = String(cloneFrom || "")
        root.editorCloneLimit = cloneLimit || 200
        root.playlistPickerOpen = false
        root.ctxOpen = false
        root.editorOpen = true
    }

    function openEditPlaylist(id, currentTitle) {
        if (!id)
            return
        root.editorCreate = false
        root.editorId = String(id)
        root.editorInfoId = String(id)
        root.editorTitle = String(currentTitle || "")
        root.editorPrivate = false
        root.editorVideoId = ""
        root.ctxOpen = false
        root.editorOpen = true
        catalog.fetchPlaylistInfo(id)
    }

    function submitPlaylistEditor(data) {
        if (!data)
            return
        // The editor used to stay open over the app after a successful
        // save. Close it here; the backend reports failures via a toast.
        root.editorOpen = false
        if (data.create) {
            if (root.editorCloneFrom)
                catalog.clonePlaylist(root.editorCloneFrom, data.title, root.editorCloneLimit)
            else
                catalog.createPlaylist(data.title, data.isPrivate, data.videoId || "")
        } else
            catalog.updatePlaylist(data.id, data.title, data.isPrivate)
    }

    // ---- confirmation (delete list, etc.) -----------------------------
    property bool confirmOpen: false
    property string confirmText: ""
    property string confirmLabel: qsTr("Eliminar")
    property bool confirmDanger: true
    property var confirmAction: null

    function askConfirm(text, label, action, danger) {
        root.confirmText = String(text || "")
        root.confirmLabel = String(label || qsTr("Eliminar"))
        root.confirmDanger = danger !== false
        root.confirmAction = action
        root.confirmOpen = true
    }

    // Readable size for the confirmation dialogs.
    function bytesText(b) {
        const n = Number(b || 0)
        if (n <= 0)
            return "0 MB"
        if (n >= 1024 * 1024 * 1024)
            return (n / (1024 * 1024 * 1024)).toFixed(1).replace(".", ",") + " GB"
        if (n >= 1024 * 1024)
            return Math.round(n / (1024 * 1024)) + " MB"
        return Math.max(1, Math.round(n / 1024)) + " KB"
    }

    function runConfirm() {
        const fn = root.confirmAction
        root.confirmOpen = false
        root.confirmAction = null
        if (typeof fn === "function")
            fn()
    }

    function confirmDeletePlaylist(id, title) {
        root.editorOpen = false
        root.askConfirm(qsTr("¿Eliminar la lista «%1»? Esto no se puede deshacer.").arg(title || ""),
                        qsTr("Eliminar"), function() {
                            if (catalog.openPlaylistId === id)
                                libPage.showPlaylists()
                            catalog.deletePlaylist(id)
                        })
    }

    // ---- clipboard (copy link) ---------------------------------------------
    // The second argument is what the toast says: copying a link and copying
    // the diagnostics are not the same message.
    function copyToClipboard(text, message) {
        const s = String(text || "")
        if (!s)
            return
        clip.text = s
        clip.selectAll()
        clip.copy()
        root.toast(message || qsTr("Enlace copiado"))
    }

    // Ctrl+F on the library: close the side panel and focus the search box.
    function focusLibrarySearch() {
        if (root.panelOpen)
            root.panelOpen = false
        if (typeof libPage !== "undefined" && libPage.searchInput) {
            libPage.searchInput.forceActiveFocus()
            libPage.searchInput.selectAll()
        } else
            root.toast(qsTr("Usa el campo Buscar en la biblioteca"))
    }

    // Ctrl+F with the queue panel open: focus its local search field.
    function focusQueueSearch() {
        if (typeof cqView !== "undefined" && cqView.searchInput) {
            cqView.searchInput.forceActiveFocus()
            cqView.searchInput.selectAll()
        } else
            root.toast(qsTr("Usa el campo Buscar en la cola"))
    }

    // ---- queue: play next / add to the queue --------------
    function queueRow(t) {
        t = trackObj(t)
        return { title: t.title, artist: t.artist, url: t.url,
                 duration: t.duration, source: t.source, thumb: t.thumb,
                 cover: t.cover, album: t.album, liked: t.liked, setId: t.setId }
    }

    function playNextTrack(t) {
        if (!t || !String(t.url || ""))
            return
        if (queue.count === 0 || root.queueIndex < 0) {
            root.playTracks([t], 0)
            return
        }
        queue.insert(Math.min(queue.count, root.queueIndex + 1), root.queueRow(t))
        root.toast(qsTr("Se reproducirá a continuación"))
    }

    function moveQueueItem(from, to) {
        if (from < 0 || to < 0 || from >= queue.count || to >= queue.count
            || from === to)
            return
        queue.move(from, to)
        // Keep the playing track pointing at the same row after the move.
        if (root.queueIndex === from)
            root.queueIndex = to
        else if (from < root.queueIndex && to >= root.queueIndex)
            root.queueIndex--
        else if (from > root.queueIndex && to <= root.queueIndex)
            root.queueIndex++
    }

    function enqueueTrack(t) {
        if (!t || !String(t.url || ""))
            return
        if (queue.count === 0) {
            root.playTracks([t], 0)
            return
        }
        root.autoplayRadioPending = false   // there is already a queue set by hand
        root.radioResumePending = false
        queue.append(root.queueRow(t))
        root.toast(qsTr("Añadido a la cola"))
        root.saveSession()
    }

    // Appends a WHOLE list to the queue ("Anadir a la cola" of the list
    // header). Without a queue it just plays it: an empty queue cannot
    // "continue" after anything.
    function enqueueTracks(list) {
        const arr = list || []
        if (arr.length === 0)
            return
        if (queue.count === 0) {
            root.playTracks(arr, 0)
            return
        }
        root.autoplayRadioPending = false
        root.radioResumePending = false
        for (let i = 0; i < arr.length; ++i)
            queue.append(root.queueRow(arr[i]))
        root.toast(qsTr("%n pista añadida a la cola", "", arr.length))
        root.saveSession()
    }

    // Plays a list in random order (the "shuffle" button of the hero).
    function shuffleTracks(list) {
        const arr = []
        if (list)
            for (var i = 0; i < list.length; i++)
                arr.push(list[i])
        for (var j = arr.length - 1; j > 0; j--) {
            const k = Math.floor(Math.random() * (j + 1))
            const tmp = arr[j]
            arr[j] = arr[k]
            arr[k] = tmp
        }
        if (arr.length > 0)
            root.playTracks(arr, 0)
    }

    // ---- menus: which entries each kind of item has -------------------
    // Track (results, lists, queue, downloads). The YouTube actions only
    // show if there is a session and the track has a videoId.
    function trackMenuItems(t) {
        t = t || {}
        const url = String(t.url || "")
        const vid = root.videoIdOf(url)
        const canYt = (catalog.loginState === "ok") && vid !== ""
        const liked = (catalog.likedReady === true) ? catalog.isLiked(url)
                                                    : (t.liked === true)
        const out = []
        if (t.queueIndex !== undefined && t.queueIndex >= 0) {
            if (t.queueIndex > 0)
                out.push({ label: qsTr("Mover arriba en la cola"), icon: "arrow-up",
                           action: function() { root.moveQueueItem(t.queueIndex, t.queueIndex - 1) } })
            if (t.queueIndex + 1 < queue.count)
                out.push({ label: qsTr("Mover abajo en la cola"), icon: "arrow-down",
                           action: function() { root.moveQueueItem(t.queueIndex, t.queueIndex + 1) } })
            out.push({ label: qsTr("Duplicar en la cola"), icon: "plus",
                       action: function() {
                           const idx = t.queueIndex
                           const row = t.rowData || t
                           queue.insert(idx + 1, root.queueRow(row))
                           if (idx < root.queueIndex)
                               root.queueIndex++
                           root.saveSession()
                       } })
            if (out.length > 0)
                out.push({ separator: true })
        }
        out.push({ label: qsTr("Reproducir"), icon: "play",
                   action: function() { root.playTracks([t], 0) } })
        if (url !== "") {
            out.push({ label: qsTr("Repetir esta canción"), icon: "repeat",
                       action: function() {
                           root.repeatMode = 2
                           root.cfgSet("repeatMode", "2")
                           mpris.setLoopStatus("Track")
                           root.saveSession()
                           const cur = queue.count > 0 ? queue.get(root.queueIndex) : null
                           if (cur && cur.url === url) {
                               root.startCurrent()
                           } else {
                               let idx = -1
                               for (let i = 0; i < queue.count; i++) {
                                   const row = queue.get(i)
                                   if (row && row.url === url) { idx = i; break }
                               }
                               if (idx >= 0) {
                                   root.queueIndex = idx
                                   root.startCurrent()
                               } else {
                                   root.playTracks([t], 0)
                               }
                           }
                           root.toast(qsTr("Repitiendo esta canción"))
                       } })
        }
        // Radio in YouTube Music's style (YouTube tracks only): the one of
        // the song itself and the one of the artist, each seeded with its
        // top track.
        if (vid !== "") {
            out.push({ label: qsTr("Escuchar radio de esta canción"), icon: "radio",
                       action: function() { root.startSongRadio(t) } })
            const artistName = root.cleanArtist(t.artist)
            if (artistName) {
                if (root.looksMultiArtist(artistName)) {
                    const names = artistName.split(/\s*(?:,|&|\bfeat\.?\b|\bft\.?\b|\bfeaturing\b|con)\s*/i)
                    const seen = []
                    for (const raw of names) {
                        const n = root.cleanArtist(raw)
                        if (!n || seen.indexOf(n.toLowerCase()) >= 0)
                            continue
                        seen.push(n.toLowerCase())
                        out.push({ label: qsTr("Radio de %1").arg(n), icon: "radio",
                                   action: function() { root.openArtistByName(n) } })
                    }
                } else {
                    out.push({ label: qsTr("Radio de %1").arg(artistName), icon: "radio",
                               action: function() { root.startArtistRadio(t) } })
                }
            }
        }
        if (canYt)
            out.push({ label: qsTr("Añadir a lista de reproducción…"), icon: "plus",
                       action: function() { root.openPlaylistPicker(vid) } })
        if (canYt)
            out.push({ label: liked ? qsTr("Quitar de la biblioteca")
                                    : qsTr("Añadir a la biblioteca"),
                       icon: liked ? "heart" : "heart-outline",
                       checked: liked,
                       action: function() { catalog.toggleLiked(url, liked) } })
        if (canYt)
            out.push({ separator: true })
        const trackArtist = String(t.artist || "")
        const trackTitle = String(t.title || "")
        if (typeof lyrics !== "undefined" && trackArtist !== "" && trackTitle !== "") {
            const isCurrent = (trackArtist === root.currentArtist
                               && trackTitle === root.currentTitle)
            out.push({ label: qsTr("Ver letra"), icon: "lyrics",
                       action: function() {
                           if (!isCurrent) {
                               root.toast(qsTr("Reproduce la canción para ver su letra"))
                               return
                           }
                           root.fsLyricsOpen = true
                       } })
        }
        if (url) {
            const blocked = catalog.isBlocked(url)
            out.push({ label: blocked ? qsTr("Volver a permitir")
                                      : qsTr("No volver a reproducir"),
                       icon: "lock", checked: blocked,
                       action: function() {
                           catalog.setBlocked(url, !catalog.isBlocked(url))
                           root.toast(blocked ? qsTr("Pista permitida de nuevo")
                                              : qsTr("Pista bloqueada"))
                       } })
            out.push({ separator: true })
        }
        out.push({ label: qsTr("Reproducir a continuación"), icon: "next",
                   action: function() { root.playNextTrack(t) } })
        out.push({ label: qsTr("Añadir a la cola"), icon: "queue",
                   action: function() { root.enqueueTrack(t) } })
        // Own list open: remove the track and reorder it. It is pushed to
        // YouTube Music. It needs the list to belong to the user and the
        // track to carry its setVideoId (it came from the list through the
        // fast path).
        const plId = String(catalog.openPlaylistId || "")
        const plSet = String(t.setId || "")
        const plOwned = (typeof libPage !== "undefined") ? libPage.currentOwned() : false
        if (plId !== "" && plSet !== "" && plOwned) {
            out.push({ separator: true })
            out.push({ label: qsTr("Quitar de esta lista"), icon: "trash", danger: true,
                       action: function() { root.removeTrackFromOpenPlaylist(t) } })
            out.push({ label: qsTr("Mover arriba"), icon: "arrow-up",
                       action: function() { catalog.moveOpenPlaylistTrack(plSet, -1) } })
            out.push({ label: qsTr("Mover abajo"), icon: "arrow-down",
                       action: function() { catalog.moveOpenPlaylistTrack(plSet, 1) } })
        }
        if (String(t.artist || "")) {
            out.push({ separator: true })
            out.push({ label: qsTr("Buscar el artista"), icon: "search",
                       action: function() {
                           root.navTo("search")
                           searchPage.startSearch(String(t.artist || ""))
                       } })
        }
        if (url) {
            if (!String(t.artist || ""))
                out.push({ separator: true })
            out.push({ label: qsTr("Abrir en YouTube Music"), icon: "expand",
                       action: function() { Qt.openUrlExternally(url) } })
            out.push({ label: qsTr("Copiar enlace"), icon: "link",
                       action: function() { root.copyToClipboard(url) } })
        }
        if (typeof lyrics !== "undefined" && lyrics.hasLyrics) {
            out.push({ label: qsTr("Copiar letra"), icon: "lyrics",
                       action: function() {
                           root.copyToClipboard(lyrics.lyricsText(),
                                                qsTr("Letra copiada"))
                       } })
            out.push({ label: qsTr("Copiar letra y traducción"), icon: "lyrics",
                       action: function() {
                           root.copyToClipboard(lyrics.translatedText(),
                                                qsTr("Letra y traducción copiadas"))
                       } })
            out.push({ label: qsTr("Guardar letra (LRC)"), icon: "download",
                       action: function() {
                           const name = String(t.artist || "") + " - "
                                      + String(t.title || "") + ".lrc"
                           const p = (downloads.folder || "") + "/" + name.replace(/[\\/:*?"<>|]/g, "_")
                           root.toast(lyrics.exportLyrics(p)
                                      ? qsTr("Letra guardada")
                                      : qsTr("No se pudo guardar la letra"))
                       } })
            out.push({ label: qsTr("Borrar letra guardada"), icon: "trash",
                       action: function() {
                           lyrics.clearCacheFor(root.currentArtist,
                                                root.currentTitle)
                           root.fetchLyrics()
                       } })
            if (typeof lyrics.clearCacheForArtist === "function"
                    && trackArtist !== "") {
                out.push({ label: qsTr("Borrar letras de este artista"), icon: "trash",
                           action: function() {
                               const n = lyrics.clearCacheForArtist(trackArtist)
                               root.toast(qsTr("Borradas %1 letras").arg(n))
                               if (String(root.currentArtist || "") === trackArtist)
                                   root.fetchLyrics()
                           } })
            }
        }
        // Downloaded track inside a list: allows uninstalling the whole
        // list (it deletes the download folder).
        if (String(t.source || "") === "local" && String(t.folder || "")) {
            out.push({ separator: true })
            out.push({ label: qsTr("Desinstalar descarga"), icon: "trash", danger: true,
                       action: function() {
                           root.confirmRemoveDownload(String(t.folder || ""),
                                                      String(t.folder || ""))
                       } })
        }
        return out
    }

    // List (library cover).
    function playlistMenuItems(c) {
        c = c || {}
        const url = String(c.url || "")
        const owned = (c.owned === true) && (catalog.loginState === "ok")
        const out = []
        out.push({ label: qsTr("Reproducir"), icon: "play",
                   action: function() { libPage.activateCover(c, true) } })
        out.push({ label: qsTr("Abrir"), icon: "list",
                   action: function() { libPage.activateCover(c, false) } })
        if (owned || url) {
            out.push({ separator: true })
        }
        if (owned)
            out.push({ label: qsTr("Editar lista…"), icon: "pencil",
                       action: function() { root.openEditPlaylist(c.id, c.name) } })
        if (owned) {
            const sid = root.listIdOf(url)
            out.push({ separator: true })
            out.push({ label: qsTr("Copiar lista (200 pistas)…"), icon: "plus",
                       action: function() { root.openBulkPicker("clone", sid, [], 200) } })
            out.push({ label: qsTr("Fusionar en otra lista…"), icon: "list",
                       action: function() { root.openBulkPicker("merge", sid, [], 200) } })
            out.push({ label: qsTr("Añadir 200 pistas a…"), icon: "plus",
                       action: function() {
                           const ids = []
                           const ts = catalog.tracks
                           for (let i = 0; i < ts.length && ids.length < 200; i++) {
                               const v = root.videoIdOf(String(ts[i].url || ""))
                               if (v) ids.push(v)
                           }
                           root.openBulkPicker("many", "", ids, 200)
                       } })
        }
        if (owned)
            out.push({ label: qsTr("Eliminar lista"), icon: "trash", danger: true,
                       action: function() { root.confirmDeletePlaylist(c.id, c.name) } })
        if (url)
            out.push({ label: qsTr("Copiar enlace"), icon: "link",
                       action: function() { root.copyToClipboard(url) } })
        if (typeof lyrics !== "undefined"
                && typeof lyrics.clearCacheForUrls === "function" && url) {
            out.push({ label: qsTr("Borrar letras de esta lista"), icon: "trash",
                       action: function() {
                           const clear = function(ts) {
                               const urls = []
                               for (let i = 0; i < ts.length; i++)
                                   if (ts[i].url) urls.push(String(ts[i].url))
                               const n = lyrics.clearCacheForUrls(urls)
                               root.toast(qsTr("Borradas %1 letras").arg(n))
                           }
                           if (String(catalog.openListUrl || "") === url) {
                               clear(catalog.tracks)
                           } else {
                               root.pendingLyricsClearUrl = url
                               catalog.openUrl(url, c.name || "")
                           }
                       } })
        }
        // If the list is downloaded it can be uninstalled (it deletes the
        // files).
        const dlFolder = root.downloadedFolderFor(url, c.name)
        if (dlFolder) {
            out.push({ separator: true })
            out.push({ label: qsTr("Desinstalar descarga"), icon: "trash", danger: true,
                       action: function() { root.confirmRemoveDownload(dlFolder, c.name) } })
        }
        return out
    }

    // Download folder (first level) that belongs to a list, matched by its
    // URL (metadata) or, as a fallback, by its sanitised name.
    function downloadedFolderFor(url, name) {
        if (typeof downloads === "undefined")
            return ""
        const fs = downloads.folders
        const u = String(url || "")
        if (u !== "") {
            for (var i = 0; i < fs.length; i++)
                if (String(fs[i].url || "") === u)
                    return String(fs[i].folder || "")
        }
        const nm = String(name || "")
        if (nm !== "") {
            const want = downloads.listFolderName(nm)
            for (var j = 0; j < fs.length; j++)
                if (String(fs[j].folder || "") === want)
                    return String(fs[j].folder || "")
        }
        return ""
    }

    function confirmRemoveDownload(folder, name) {
        const f = String(folder || "")
        if (!f)
            return
        let freed = 0
        if (typeof downloads !== "undefined")
            freed = downloads.listSize(f)
        root.askConfirm((freed > 0
                         ? qsTr("¿Desinstalar la descarga de «%1»? Se borrarán los archivos descargados y se liberarán %2.")
                               .arg(name || f).arg(root.bytesText(freed))
                         : qsTr("¿Desinstalar la descarga de «%1»? Se borrarán los archivos descargados.")
                               .arg(name || f)),
                        qsTr("Desinstalar"), function() {
                            if (typeof libPage !== "undefined"
                                    && libPage.openDownloadFolder === f)
                                libPage.openDownloadFolder = ""
                            if (typeof downloads !== "undefined")
                                downloads.removeList(f)
                            root.toast(qsTr("Descarga desinstalada"))
                        })
    }

    // List saved in the local library (side rail): play, open, copy link
    // and remove it from the library.
    function savedPlaylistMenuItems(item, index) {
        item = item || {}
        const out = [
            { label: qsTr("Reproducir"), icon: "play",
              action: function() { root.beginOpenList(true); catalog.openPlaylist(index) } },
            { label: qsTr("Abrir"), icon: "list",
              action: function() { root.beginOpenList(false); catalog.openPlaylist(index) } }
        ]
        if (item.url)
            out.push({ separator: true })
        if (item.url)
            out.push({ label: qsTr("Copiar enlace"), icon: "link",
                       action: function() { root.copyToClipboard(item.url) } })
        out.push({ separator: true })
        out.push({ label: qsTr("Quitar de la biblioteca"), icon: "trash", danger: true,
                   action: function() { catalog.removePlaylist(index) } })
        return out
    }
    TextEdit {
        id: clip
        width: 1
        height: 1
        opacity: 0
    }

    function activeSourceName() {
        for (var i = 0; i < sources.list.length; i++)
            if (sources.list[i].id === sources.activeId)
                return sources.list[i].name
        return ""
    }
    // Active destination of the side rail. The "library" page covers two
    // entries: "Library" (lists/collection) and "Downloads" (local
    // source or the Downloaded tab). Without this, pressing "Downloads"
    // lit up "Library" and the rail entry looked like it did nothing.
    function activeNavId() {
        if (page !== "library")
            return page
        if (libPage.showingTracks)
            // Downloaded list opened as a playlist: highlights
            // "Downloads". The "Liked" list (LM) open highlights its
            // own rail entry.
            return libPage.localPlaylistOpen ? "downloads"
                 : (catalog.openPlaylistId === "LM" ? "liked" : "library")
        if (libPage.libraryTab === 4)
            return "downloads"
        return "library"
    }

    function pageTitle() {
        if (page === "search")
            return qsTr("Buscar")
        if (page === "library")
            // Inside a list/album the title is the list's: the click goes
            // straight to the content, without passing through the Library
            // cover.
            return (libPage.showingTracks && libPage.viewTitle())
                   ? libPage.viewTitle() : qsTr("Biblioteca")
        return qsTr("Inicio")
    }
    function pageSubtitle() {
        if (root.listLoading)
            return qsTr("Cargando la lista…")
        if (page === "search")
            return activeSourceName() ? qsTr("Buscando en %1").arg(activeSourceName()) : ""
        if (page === "library")
            return activeSourceName() ? qsTr("Fuente activa: %1").arg(activeSourceName())
                                      : qsTr("Tus listas y descargas")
        // Guest mode is a quiet label, not a dialog: search, playback,
        // radios and artists work without an account.
        if (root.ytmState() !== "ok" && root.ytmState() !== "waiting")
            return qsTr("Modo invitado · inicia sesión para tus listas")
        return ""
    }

    property int cachedCount: 0
    function refreshCachedCount() {
        cachedCount = typeof lyrics !== "undefined"
                      && typeof lyrics.cachedLyricsCount === "function"
                      ? lyrics.cachedLyricsCount() : 0
    }
    function toggleSettings() {
        closeLauncher()
        if (!settingsOpen)
            refreshCachedCount()
        settingsOpen = !settingsOpen
    }
    // Closes the launcher for real: the focus must leave the field ALWAYS.
    // If it stays, `typing()` keeps returning true and the window
    // shortcuts (F, L, Space, M, arrows...) stay dead until the launcher
    // is opened and closed again the right way. That is why EVERY exit of
    // the launcher goes through here.
    function closeLauncher() {
        launcherOpen = false
        launcherMusic = []
        launcherQ = ""
        launcherSearching = false
        launcherSearch.stop()
        launcherRetry.stop()
        if (launchInput)
            launchInput.focus = false
    }
    function toggleLauncher() {
        settingsOpen = false
        if (!launcherOpen) {
            root.buildLauncher(launchInput && launchInput.text)
            launcherOpen = true
            // The focus must go to the field: that way typing() is true
            // and the shortcuts (F, Space, arrows...) do not fire while
            // typing.
            if (launchInput)
                launchInput.forceActiveFocus()
            if (root.qaLauncherSearch.length > 0) {
                launchInput.text = root.qaLauncherSearch
                root.qaLauncherSearch = ""
            }
            if (launchInput.text.trim().length >= 3)
                launcherSearch.restart()
        } else {
            closeLauncher()
        }
    }

    // ---- keyboard -------------------------------------------------------
    // true while the focus is in a text field (so Space, arrows, etc. are
    // not stolen while typing).
    function typing() {
        var f = root.activeFocusItem
        if (!f)
            return false
        var s = String(f)
        return s.indexOf("TextInput") >= 0 || s.indexOf("TextField") >= 0
                || s.indexOf("TextArea") >= 0 || s.indexOf("TextEdit") >= 0
    }

    property bool fullscreen: false
    function toggleFullscreen() {
        fullscreen = !fullscreen
        root.visibility = fullscreen ? Window.FullScreen : Window.Windowed
    }

    // Opens the lyrics fullscreen (cinema mode). If the window was not
    // already fullscreen in the compositor, this one only covers the app
    // window: in niri the real "fullscreen" is the compositor's, and the
    // overlay already covers the whole window.
    function openFullscreenLyrics() {
        if (!root.currentTitle) {
            root.toast(qsTr("No hay ninguna canción sonando"))
            return
        }
        // The cinema mode takes the whole window; there is only one
        // fullscreen lyrics view: the two column one.
        root.fsLyricsOpen = true
        // Always start with the music and no sheet on top.
        root.fsQueueOpen = false
    }
    // Toggles the cinema mode (same logic for L, F and Ctrl+L).
    function toggleFullscreenLyrics() {
        if (root.fsLyricsOpen)
            root.fsLyricsOpen = false
        else
            root.openFullscreenLyrics()
    }
    function closeFullscreenLyrics() {
        root.fsLyricsOpen = false
        // Leaving the cinema also closes the queue sheet: it lives on top
        // of the cinema and has no meaning outside it.
        root.fsQueueOpen = false
    }

    // ---- navigation with a stack ("back") --------------------------------
    // Simple page stack: opening a list/album stores the page you came
    // from (usually Home), so Esc or the top bar's "back" button go
    // there and not to the Library cover.
    property var navStack: []
    // "Forward" stack (the mouse side button): it fills when going back
    // and empties as soon as you navigate somewhere else.
    property var forwardStack: []

    // Current navigable state (page + whether it is the library tracks
    // view).
    function curState() {
        return { p: page,
                 t: (page === "library" ? libPage.showingTracks : false),
                 f: (page === "library" ? libPage.openDownloadFolder : ""),
                 // A genre view is a tracks view too. Without these the
                 // back/forward buttons restored showingTracks but showed
                 // the catalogue instead of the genre's songs.
                 g: (page === "library" ? libPage.genreTracksOpen : false),
                 n: (page === "library" ? libPage.selectedGenre : ""),
                 // The artist page is an overlay, not a page: without this
                 // flag, going back from a record opened on the artist page
                 // landed on the search that was behind it, not on the
                 // artist.
                 a: root.artistOpen }
    }
    function applyState(s) {
        if (!s) return
        page = s.p
        if (s.p === "library") {
            libPage.openDownloadFolder = String(s.f || "")
            libPage.genreTracksOpen = !!s.g
            libPage.selectedGenre = String(s.n || "")
            libPage.showingTracks = !!s.t
        }
        if (s.a !== undefined)
            root.artistOpen = !!s.a
    }

    // Navigates to `p` storing the current page in the stack (force: store
    // even if it is the same page, e.g. Library -> tracks view).
    function pushPage(p, force) {
        // A list request that is still in flight shows a "Cargando la
        // lista..." toast. Navigating away used to leave that toast (and
        // the loading flag) hanging over the player on another page.
        clearPendingListToast()
        if (p !== page || force) {
            let s = navStack.concat([curState()])
            if (s.length > 12)
                s = s.slice(s.length - 12)
            navStack = s
            forwardStack = []
        }
        page = p
    }

    // Goes back to the previous page. Returns false if there is nothing
    // behind.
    function clearPendingListToast() {
        if (!listLoading)
            return
        listLoading = false
        pendingPlay = false
        toastText = ""
        toastAction = null
        toastTimer.stop()
    }

    function navBack() {
        if (navStack.length === 0)
            return false
        clearPendingListToast()
        const prev = navStack[navStack.length - 1]
        navStack = navStack.slice(0, -1)
        forwardStack = forwardStack.concat([curState()])
        applyState(prev)
        return true
    }

    // Goes to the next page (the mouse "forward" side button).
    function navForward() {
        if (forwardStack.length === 0)
            return false
        clearPendingListToast()
        const nxt = forwardStack[forwardStack.length - 1]
        forwardStack = forwardStack.slice(0, -1)
        navStack = navStack.concat([curState()])
        applyState(nxt)
        return true
    }

    // Mouse side buttons (4 = back, 5 = forward): the window's event
    // filter calls them (MouseNavFilter in main.cpp).
    function mouseNavBack() {
        if (typeof sfx !== "undefined") sfx.play("tap")
        goBack()
    }
    function mouseNavForward() {
        if (typeof sfx !== "undefined") sfx.play("tap")
        navForward()
    }

    // Root navigation (side rail / Home): we store where we came from.
    function navTo(p) {
        // A rail/bottom-nav click leaves whatever overlay was on top: the
        // artist page, the cinema or the side panel. Without this, pressing
        // "Inicio" while the artist page was open did nothing: the page
        // behind was already "home" and the overlay kept covering it.
        root.artistOpen = false
        root.fsLyricsOpen = false
        root.panelOpen = false
        // These overlays also cover the page: closing only the three above
        // left the launcher or a context menu on top after Ctrl+1/2/3.
        root.ctxOpen = false
        root.confirmOpen = false
        root.editorOpen = false
        root.playlistPickerOpen = false
        if (root.whatsNewOpen)
            closeWhatsNew()
        if (root.launcherOpen)
            closeLauncher()
        if (p === "library")
            libPage.showPlaylists()
        pushPage(p)
    }

    // Esc "back": closes overlays, the side panel, leaves fullscreen or
    // - at the end - goes back to the previous page (a list/album ->
    // Home).
    function goBack() {
        // Android's back gesture peels one layer: presentation -> focus ->
        // cinema -> app, matching Escape. The first back from the mic
        // restores the cinema with its artwork and controls.
        if (root.fsLyricsOpen && fsLyrics.presentationMode) {
            fsLyrics.togglePresentationMode()
            return
        }
        if (root.fsLyricsOpen && fsLyrics.focusMode) {
            fsLyrics.toggleFocusMode()
            return
        }
        if (root.whatsNewOpen) { root.closeWhatsNew(); return }
        if (root.ctxOpen) { root.ctxOpen = false; return }
        if (root.fsLyricsOpen) { root.closeFullscreenLyrics(); return }
        if (root.confirmOpen) { root.confirmOpen = false; return }
        if (root.editorOpen) { root.editorOpen = false; return }
        if (root.playlistPickerOpen) { root.playlistPickerOpen = false; return }
        if (root.launcherOpen) { root.closeLauncher(); return }
        if (root.settingsOpen) {
            if (settingsOverlay.activeSection !== "") {
                settingsOverlay.activeSection = ""
                settingsScroll.contentY = 0
            } else {
                root.settingsOpen = false
            }
            return
        }
        if (root.artistOpen) { root.closeArtist(); return }
        if (root.panelOpen) { root.panelOpen = false; return }
        if (root.fullscreen) { root.toggleFullscreen(); return }
        if (navBack())
            return
        // Fallback: a list/album with no back stack goes to Home. Push it
        // like any other navigation so mouse-forward can come back here.
        if (page === "library" && libPage.showingTracks) {
            libPage.showPlaylists()
            pushPage("home")
        }
    }

    // ---- Android back gesture --------------------------------------------
    // Mirror of Esc: overlays first, then straight back to Inicio; from
    // Inicio the first press warns with the exit prompt and the second
    // one (within the arm window) minimises. Only reached on the phone,
    // the window-level "Back" Shortcut is desktop-disabled.
    function handleAndroidBack() {
        if (root.whatsNewOpen || root.ctxOpen || root.fsLyricsOpen
                || root.confirmOpen || root.editorOpen
                || root.playlistPickerOpen || root.launcherOpen
                || root.settingsOpen || root.artistOpen || root.panelOpen) {
            root.goBack()
            return
        }
        if (page !== "home") {
            // If we arrived here from inside the app (a record opened on
            // an artist page, a list), back returns exactly there: the
            // artist page comes back instead of jumping to Inicio.
            if (root.navBack())
                return
            // Leave the library in a clean state so the next visit does
            // not land inside a forgotten list.
            if (page === "library" && libPage.showingTracks)
                libPage.showPlaylists()
            pushPage("home")
            return
        }
        if (root.exitArmed) {
            // Second press inside the arm window: minimise "to the
            // background" instead of quitting, like any Android app.
            root.exitArmed = false
            root.exitPrompt = false
            // TODO(Android): replace with MainActivity.minimizeApp() via
            // JNI once a context property is exposed (no C++ edits were
            // allowed for this change; Qt.quit() is the fallback).
            Qt.quit()
        } else {
            root.exitPrompt = true
            root.exitArmed = true
            exitPromptTimer.restart()
            exitArmTimer.restart()
        }
    }

    // ---- Android back: exit prompt state -----------------------------------
    // `exitPrompt` shows the small popup (auto-hides after ~2 s);
    // `exitArmed` is the second-press window (~3 s), a touch wider than
    // the popup so the "press again" message reads first.
    property bool exitPrompt: false
    property bool exitArmed: false
    Timer {
        id: exitPromptTimer
        interval: 2000
        onTriggered: root.exitPrompt = false
    }
    Timer {
        id: exitArmTimer
        interval: 3000
        onTriggered: root.exitArmed = false
    }

    // When asking for a list: it marks the load as running and decides
    // whether, once the tracks arrive, they have to be played (play
    // button) or only opened (click on the cover / the list). Opening does
    // NOT play.
    function beginOpenList(play) {
        pendingPlay = !!play
        listLoading = true
        toast(play ? qsTr("Cargando la lista para reproducir…") : qsTr("Cargando la lista…"))
    }

    // Is `url` the list that is ALREADY loaded? Then entering it again does
    // not touch the network, does not show "Cargando..." and does not rebuild
    // the view: it just opens it, instant, with the scroll where it was.
    // It is what makes the "Me gusta" tab open at once after the first time.
    function listAlreadyOpen(url) {
        return String(catalog.openListUrl || "") === String(url)
               && catalog.tracks.length > 0
    }

    // "Me gusta" = YouTube Music's LM list.
    function openLiked() {
        const lm = "https://music.youtube.com/playlist?list=LM"
        if (listAlreadyOpen(lm)) {
            openTracksView()
            return
        }
        beginOpenList(false)
        catalog.openUrl(lm, qsTr("Me gusta"))
    }

    // Shows the tracks view of the open list. It is called when the
    // tracks are ALREADY loaded: a single jump to the album, without
    // going through the Library cover.
    function openTracksView() {
        const from = page
        if (!(page === "library" && libPage.showingTracks))
            pushPage("library", true)   // it stores the page you came from
        libPage.openTracks()
        // The record was opened from the artist page: the overlay hides
        // (its state stays in memory) so the list is visible. The pushed
        // state keeps `artistOpen`, so going back brings the artist back.
        if (root.artistOpen)
            root.artistOpen = false
    }

    property int preMuteVolume: 70
    function toggleMute() {
        if (player.volume > 0) {
            root.preMuteVolume = player.volume
            player.setVolume(0)
        } else {
            player.setVolume(root.preMuteVolume > 0 ? root.preMuteVolume : 70)
        }
    }
    function nudgeVolume(delta) {
        player.setVolume(Math.max(0, Math.min(150, player.volume + delta)))
    }

    function pickSource(id) {
        sources.select(id)
        for (var i = 0; i < sources.list.length; i++) {
            if (sources.list[i].id === id) {
                if (sources.list[i].status !== "ready")
                    root.toast(sources.list[i].name + ": " + sources.list[i].note)
                else
                    root.toast(qsTr("Fuente activa: %1").arg(sources.list[i].name))
                return
            }
        }
    }

    Shortcut {
        sequence: "Ctrl+,"
        enabled: settingsOverlay.capturing === ""
        onActivated: { if (typeof sfx !== "undefined") sfx.play("tap"); root.toggleSettings() }
    }
    // Ctrl+1/2/3: van a la pagina por su nombre, no por su posicion,
    // de modo que reordenar la barra no cambie el atajo.
    Shortcut {
        sequence: "Ctrl+1"
        enabled: settingsOverlay.capturing === ""
        onActivated: { if (typeof sfx !== "undefined") sfx.play("tap"); root.navTo("home") }
    }
    Shortcut {
        sequence: "Ctrl+2"
        enabled: settingsOverlay.capturing === ""
        onActivated: { if (typeof sfx !== "undefined") sfx.play("tap"); root.navTo("search") }
    }
    Shortcut {
        sequence: "Ctrl+3"
        enabled: settingsOverlay.capturing === ""
        onActivated: { if (typeof sfx !== "undefined") sfx.play("tap"); root.navTo("library") }
    }
    Shortcut {
        sequence: "Ctrl+Space"
        enabled: settingsOverlay.capturing === ""
        onActivated: { if (typeof sfx !== "undefined") sfx.play("tap"); root.toggleLauncher() }
    }
    // Space: play / pause (unless typing in a field).
    Shortcut {
        sequence: "Space"
        enabled: settingsOverlay.capturing === "" && !root.typing()
        onActivated: { if (typeof sfx !== "undefined") sfx.play("play"); if (root.currentTitle) root.togglePlay() }
    }
    // Arrows: +/-5 s of seeking; Ctrl+arrows or Media: previous/next track.
    Shortcut {
        sequence: "Right"
        enabled: settingsOverlay.capturing === "" && !root.typing() && root.currentTitle !== ""
        onActivated: { if (typeof sfx !== "undefined") sfx.play("tap"); player.seek(Math.min(player.position + 5, player.duration)) }
    }
    Shortcut {
        sequence: "Left"
        enabled: settingsOverlay.capturing === "" && !root.typing() && root.currentTitle !== ""
        onActivated: { if (typeof sfx !== "undefined") sfx.play("tap"); player.seek(Math.max(0, player.position - 5)) }
    }
    Shortcut {
        sequence: "Ctrl+Right"
        enabled: settingsOverlay.capturing === "" && !root.typing()
        onActivated: { if (typeof sfx !== "undefined") sfx.play("tap"); root.next() }
    }
    Shortcut {
        sequence: "Ctrl+Left"
        enabled: settingsOverlay.capturing === "" && !root.typing()
        onActivated: { if (typeof sfx !== "undefined") sfx.play("tap"); root.prev() }
    }
    // Volume with up/down; M mutes.
    Shortcut {
        sequence: "Up"
        enabled: settingsOverlay.capturing === "" && !root.typing()
        onActivated: { if (typeof sfx !== "undefined") sfx.play("tap"); root.nudgeVolume(5) }
    }
    Shortcut {
        sequence: "Down"
        enabled: settingsOverlay.capturing === "" && !root.typing()
        onActivated: { if (typeof sfx !== "undefined") sfx.play("tap"); root.nudgeVolume(-5) }
    }
    Shortcut {
        sequence: "M"
        enabled: settingsOverlay.capturing === "" && !root.typing()
        onActivated: { if (typeof sfx !== "undefined") sfx.play("tap"); root.toggleMute() }
    }
    Shortcut {
        sequence: "S"
        enabled: settingsOverlay.capturing === "" && !root.typing()
        onActivated: { if (typeof sfx !== "undefined") sfx.play("toggle"); root.toggleShuffle() }
    }
    Shortcut {
        sequence: "R"
        enabled: settingsOverlay.capturing === "" && !root.typing()
        onActivated: { if (typeof sfx !== "undefined") sfx.play("toggle"); root.toggleRepeat() }
    }
    // Ctrl+R: ask the sources for this track's lyrics again (useful after
    // fixing a source or when a song got its timed lyrics later).
    // [ and ] nudge the lyric sync without leaving the fullscreen view.
    Shortcut {
        sequence: "["
        enabled: settingsOverlay.capturing === "" && !root.typing()
        onActivated: {
            if (typeof sfx !== "undefined") sfx.play("tap")
            root.setLyricsOffset(root.lyricsOffset - 0.1)
        }
    }
    Shortcut {
        sequence: "]"
        enabled: settingsOverlay.capturing === "" && !root.typing()
        onActivated: {
            if (typeof sfx !== "undefined") sfx.play("tap")
            root.setLyricsOffset(root.lyricsOffset + 0.1)
        }
    }
    Shortcut {
        sequence: "Ctrl+D"
        enabled: settingsOverlay.capturing === "" && !root.typing() && root.currentTitle !== ""
        onActivated: { if (typeof sfx !== "undefined") sfx.play("like"); root.toggleLike() }
    }
    Shortcut {
        sequence: "Ctrl+Shift+A"
        enabled: settingsOverlay.capturing === "" && !root.typing() && root.currentTitle !== ""
        onActivated: {
            if (typeof sfx !== "undefined") sfx.play("tap")
            root.enqueueTrack(root.nowPlayingTrack())
            root.toast(qsTr("Añadida a la cola"))
        }
    }
    Shortcut {
        sequence: "Ctrl+R"
        enabled: !root.typing() && settingsOverlay.capturing === ""
        onActivated: {
            if (typeof sfx !== "undefined") sfx.play("tap")
            root.lyricsKey = ""
            lyrics.clear()
            root.fetchLyrics()
        }
    }
    // L, F and Ctrl+L: fullscreen lyrics, the two column cinema mode.
    // Q: queue; F11: fullscreen. (The old "Now playing" with the cover
    // on top and the lyrics below is gone: the cinema mode replaces
    // it.)
    Shortcut {
        sequence: root.shortcutLyrics
        enabled: !root.typing() && settingsOverlay.capturing === ""
        onActivated: { if (typeof sfx !== "undefined") sfx.play("tap"); root.toggleFullscreenLyrics() }
    }
    Shortcut {
        sequence: root.shortcutQueue
        enabled: !root.typing() && settingsOverlay.capturing === ""
        onActivated: { if (typeof sfx !== "undefined") sfx.play("tap"); root.togglePanel(0) }
    }
    Shortcut {
        sequence: "Tab"
        enabled: !root.typing() && !root.settingsOpen && !root.launcherOpen
                 && settingsOverlay.capturing === ""
        onActivated: { root.togglePanel(root.panelTab) }
    }
    Shortcut {
        sequence: root.shortcutFullscreen
        enabled: settingsOverlay.capturing === ""
        onActivated: { if (typeof sfx !== "undefined") sfx.play("tap"); root.toggleFullscreen() }
    }
    Shortcut {
        sequence: "F12"
        enabled: settingsOverlay.capturing === ""
        onActivated: { if (typeof sfx !== "undefined") sfx.play("tap"); root.toggleFullscreen() }
    }
    // F: two column cinema mode, as long as it is not being typed in a
    // text field (searches, URLs...). Fullscreen stays on F11 (and
    // Mod+Shift+F at the compositor level).
    Shortcut {
        sequence: "F"
        enabled: !root.typing() && settingsOverlay.capturing === ""
        onActivated: { if (typeof sfx !== "undefined") sfx.play("tap"); root.toggleFullscreenLyrics() }
    }
    // Ctrl+L: same as L and F. This one IS allowed with the search box
    // focused: Ctrl+L writes nothing, so it does not interfere.
    // Ctrl+K: search (the hint shown in Home actually does something).
    Shortcut {
        sequence: "Ctrl+K"
        enabled: settingsOverlay.capturing === ""
        onActivated: {
            if (typeof sfx !== "undefined") sfx.play("tap")
            root.navTo("search")
            searchPage.focusField()
        }
    }
    // Ctrl+F: queue or library search field, or copy the lyric line in cinema.
    Shortcut {
        sequence: "Ctrl+F"
        enabled: settingsOverlay.capturing === ""
                 && (root.page === "library" || root.fsLyricsOpen
                 || (root.panelOpen && root.panelTab === 0))
        onActivated: {
            if (root.fsLyricsOpen)
                root.copyToClipboard(lyrics.lyricsText(), qsTr("Linea copiada"))
            else if (root.panelOpen && root.panelTab === 0)
                root.focusQueueSearch()
            else
                root.focusLibrarySearch()
        }
    }

    Shortcut {
        sequence: "Ctrl+L"
        enabled: settingsOverlay.capturing === "" && true
        onActivated: {
            if (typeof sfx !== "undefined") sfx.play("tap")
            root.toggleFullscreenLyrics()
        }
    }

    // ---- launcher data ---------------------------------------------------
    // Enter in the palette: the query goes to the Search page (the full
    // general search, every source, with filters and artist cards).
    function launcherSubmit() {
        const q = String(launchInput ? launchInput.text : "").trim()
        if (q.length < 2)
            return
        closeLauncher()
        root.navTo("search")
        searchPage.startSearch(q)
    }

    function launcherActivate(row) {
        if (!row)
            return
        if (row.kind === "source") {
            if (row.locked) {
                closeLauncher()
                settingsOpen = true
            } else {
                // The search already goes to every source: here only the
                // default source is changed. It does NOT redirect to Search.
                sources.select(row.id)
                closeLauncher()
            }
        } else if (row.kind === "playlist") {
            root.beginOpenList(false)
            catalog.openPlaylist(row.i)
            closeLauncher()
        } else if (row.kind === "recent") {
            root.playTracks(catalog.recent, row.i)
            closeLauncher()
        } else if (row.kind === "music") {
            // A searched song plays on its own: fill the queue with its
            // radio (recommendations for THAT song), not with the rest of
            // the search results. startSongRadio asks for the radio even
            // when autoplay is off.
            root.startSongRadio(row)
            closeLauncher()
        }
    }

    function buildLauncher(q) {
        q = String(q || "").trim().toLowerCase()
        const out = []
        const l = sources.list
        for (let i = 0; i < l.length; i++) {
            const s = l[i]
            if (q && s.name.toLowerCase().indexOf(q) < 0)
                continue
            out.push({ h: false, kind: "source", id: s.id, t: s.name,
                       s: s.status === "ready" ? qsTr("Fuente por defecto") : qsTr("Bloqueada · abre Ajustes"),
                       locked: s.status !== "ready" })
        }
        if (out.length && out[0].kind === "source")
            out.unshift({ h: true, t: "FUENTES" })
        let plFirst = -1
        for (let i = 0; i < catalog.playlists.length; i++) {
            const p = catalog.playlists[i]
            if (q && (p.name || "").toLowerCase().indexOf(q) < 0)
                continue
            if (plFirst < 0) {
                out.push({ h: true, t: "PLAYLISTS" })
                plFirst = out.length
            }
            out.push({ h: false, kind: "playlist", i: i, t: p.name || qsTr("Sin nombre"), s: p.url || "" })
        }
        let recFirst = -1
        for (let i = 0; i < catalog.recent.length; i++) {
            const r = catalog.recent[i]
            if (q && (r.title || "").toLowerCase().indexOf(q) < 0)
                continue
            if (recFirst < 0) {
                out.push({ h: true, t: "RECIENTES" })
                recFirst = out.length
            }
            out.push({ h: false, kind: "recent", i: i, t: r.title || "", s: r.artist || "" })
        }
        if (q) {
            // MUSIC: the results of the search across ALL the sources,
            // grouped by source (YouTube Music first). Every group has
            // its own header.
            for (let i = 0; i < launcherMusic.length; i++) {
                const g = launcherMusic[i]
                if (g.h) {
                    out.push({ h: true, t: String(g.t || "").toUpperCase() })
                    continue
                }
                out.push({ h: false, kind: "music", i: g.i,
                           t: g.title || "", s: g.artist || "" })
            }
            // Still waiting for the sources: it says so instead of
            // pretending there is nothing (the local rows alone made the
            // launcher look like a "recent" finder).
            if (q.length >= 3 && root.launcherSearching
                    && launcherMusic.length === 0) {
                out.push({ h: true, t: qsTr("MÚSICA") })
                out.push({ h: false, kind: "searching", t: "Buscando…",
                           s: qsTr("YouTube Music y SoundCloud") })
            }
        }
        launcherRows = out
    }

    // Launcher debounce: a short pause after the last keystroke and the
    // remote search is fired (it avoids one API call per letter, without
    // making the launcher feel slow).
    Timer {
        id: launcherSearch
        interval: 220
        onTriggered: {
            if (!root.launcherOpen)
                return
            const q = launchInput.text.trim()
            if (q.length < 3) {
                root.launcherMusic = []
                root.launcherSearching = false
                launcherRetry.stop()
                return
            }
            root.launcherQ = q
            // All the sources at once: there is no need to pick one
            // before searching (and the launcher does not redirect to
            // Search: it searches right here).
            //
            // `searchAll` REJECTS the request while the catalogue is busy
            // (a list still loading, a prefetch, the previous search): the
            // launcher ended up showing only the local rows -sources, saved
            // lists, recent-, i.e. "it only finds what was already played".
            // Now the query waits instead of being dropped.
            root.launcherSearching = true
            launcherGiveUp.restart()
            if (catalog.busy) {
                launcherRetry.restart()
                return
            }
            catalog.searchAll(q)
        }
    }

    // A search that never answers does not leave the launcher saying
    // "Buscando..." for ever (a dead network, a blocked source).
    Timer {
        id: launcherGiveUp
        interval: 15000
        onTriggered: {
            if (!root.launcherSearching)
                return
            // Still busy (a long list loading/prefetching): keep waiting,
            // the query is not lost.
            if (catalog.busy) {
                restart()
                return
            }
            root.launcherSearching = false
            if (launchInput)
                root.buildLauncher(launchInput.text)
        }
    }

    // While the catalogue is busy the search waits here and is fired as
    // soon as it is free (the launcher is not left empty).
    Timer {
        id: launcherRetry
        interval: 500
        repeat: true
        onTriggered: {
            if (!root.launcherOpen || !root.launcherSearching) {
                stop()
                return
            }
            if (catalog.busy)
                return
            stop()
            if (root.launcherQ.length >= 3)
                catalog.searchAll(root.launcherQ)
        }
    }

    // The results of that search arrive: we keep the first songs of each
    // A sign-in completes in the background: if a library query was already
    // running, Catalog skipped the refresh and the lists stayed stale until
    // the app was restarted. Retry once the UI is idle and the query is free.
    Connections {
        target: catalog
        function onLoginChanged() {
            if (String(catalog.loginState || "") !== "ok")
                return
            Qt.callLater(function() {
                catalog.refreshYtmLibrary()
                // refreshLikedSet() is private in C++; the QML-facing
                // method is syncLiked(). Calling the private one threw a
                // TypeError and the "liked" set was never refreshed after
                // login, so likes from other devices never appeared.
                catalog.syncLiked()
            })
        }
    }

    // source (podcasts and lists are dropped) and group them by source,
    // with a header for each.
    Connections {
        target: catalog
        function onChanged() {
            if (!root.launcherOpen || root.launcherQ.length < 3)
                return
            if (String(catalog.resultsQuery) !== root.launcherQ)
                return
            if (catalog.busy)
                return
            const groups = catalog.resultsBySource
            const out = []
            for (let gi = 0; gi < groups.length; gi++) {
                const g = groups[gi]
                const items = g.items || []
                if (items.length === 0)
                    continue
                const songs = []
                for (let i = 0; i < items.length && songs.length < 5; i++) {
                    const e = items[i]
                    // The multi source search returns the NORMALISED tracks
                    // (title/artist/thumb), not the old "channel" format: the
                    // launcher used to filter by channel and it dropped
                    // EVERY result, so it always said "no results".
                    const title = String(e.title || "")
                    if (title.length === 0)
                        continue
                    songs.push({ title: title, artist: String(e.artist || ""),
                                 thumb: e.thumbnail || e.thumb || "",
                                 url: e.url || "" })
                }
                if (!songs.length)
                    continue
                out.push({ h: true, t: String(g.name || "") })
                for (let i = 0; i < songs.length; i++)
                    out.push({ h: false, i: i, title: songs[i].title,
                               artist: songs[i].artist, thumb: songs[i].thumb,
                               url: songs[i].url, src: String(g.id || "") })
            }
            root.launcherMusic = out
            root.launcherSearching = false
            launcherRetry.stop()
            if (launchInput)
                root.buildLauncher(launchInput.text)
        }
    }

    // ---- navigation ------------------------------------------------------
    property string page: "home"

    // Orden de las paginas principales en la navegacion. Solo estos tres
    // ids se reordenan; "liked"/"downloads" quedan fijos al final.
    property var pageOrder: ["home", "search", "library"]

    function savePageOrder() {
        cfgSet("pageOrder", root.pageOrder.join(","))
    }

    // Mueve una pagina una posicion. dir = -1 sube, +1 baja.
    function movePage(id, dir) {
        const a = root.pageOrder.slice()
        const i = a.indexOf(id)
        const j = i + dir
        if (i < 0 || j < 0 || j >= a.length)
            return
        const t = a[i]
        a[i] = a[j]
        a[j] = t
        root.pageOrder = a
        root.savePageOrder()
    }

    function orderedPagesFromString(s) {
        const known = { home: 1, search: 1, library: 1 }
        const out = String(s || "").split(",").filter(function (p) { return known[p] })
        ;["home", "search", "library"].forEach(function (p) {
            if (out.indexOf(p) < 0) out.push(p)
        })
        return out
    }

    function orderedPages() {
        // El telefono siempre lleva Inicio en medio (entre Biblioteca y
        // Buscar); el escritorio respeta el orden elegido por el usuario.
        if (root.isPhone)
            return ["library", "search", "home"]
        const known = { home: 1, search: 1, library: 1 }
        const out = root.pageOrder.slice().filter(function (p) { return known[p] })
        ;["home", "search", "library"].forEach(function (p) {
            if (out.indexOf(p) < 0) out.push(p)
        })
        return out
    }
    // QA query (--search=): it is fired on startup.
    property string cliSearch: ""

    function pageIndex(p) {
        return p === "search" ? 1 : (p === "library" ? 2 : 0)
    }

    // QA: `--page=home|search|library`, `--src=ytm|soundcloud`,
    //     `--settings`, `--launcher`, `--accent=#rrggbb` ('' clears the override)
    Component.onCompleted: {
        console.log("[boot] Main.onCompleted start", Date.now())
        // The new versions of the app are looked up in the repository.
        if (typeof updates !== "undefined")
            updateTimer.start()
        const args = Qt.application.arguments
        let cliOpen = false
        for (let i = 1; i < args.length; i++) {
            const a = args[i]
            if (a.startsWith("--page=")) {
                const p = a.substring(7)
                if (p === "home" || p === "search" || p === "library")
                    page = p
            } else if (a.startsWith("--src=")) {
                root.qaHasSrc = true
                const s = a.substring(6)
                for (let j = 0; j < sources.list.length; j++)
                    if (sources.list[j].id === s)
                        sources.select(s)
            } else if (a === "--settings") {
                settingsOpen = true
            } else if (a === "--launcher") {
                root.toggleLauncher()
            } else if (a.startsWith("--search=")) {
                // QA: opens Search and runs the query (multi source).
                const q = a.substring(9)
                page = "search"
                cliSearch = q
            } else if (a.startsWith("--panel=")) {
                const t = a.substring(8)
                root.openPanel(t === "letras" || t === "lyrics" ? 1 : 0)
            } else if (a.startsWith("--launchersearch=")) {
                // QA: opens the launcher with a query already typed (the
                // launcher search is a different path from the page one).
                root.qaLauncherSearch = a.substring(17)
            } else if (a === "--fslyrics" || a === "--nowplaying") {
                // QA: opens the fullscreen lyrics directly.
                // (--nowplaying is the old name of the same mode.)
                // It waits for the track to be there: the cinema mode needs
                // one to open.
                root.qaFsLyrics = true
            } else if (a === "--shuffle") {
                // QA: turns the shuffle on before loading anything.
                shuffle = true
                mpris.setShuffle(true)
            } else if (a === "--autoplay") {
                // QA: plays the list once it is loaded (play button).
                pendingPlay = true
            } else if (a.startsWith("--accent=")) {
                cfgSet("accent", a.substring(9))
            } else if (a.startsWith("--update=")) {
                // QA: shows the notice of a new version without waiting for
                // the repository (it is what the screenshots use).
                const fake = a.substring(9)
                Qt.callLater(function() { root.offerUpdate(fake) })
            } else if (a === "--whatsnew") {
                // QA: opens the notes of this version even if they were
                // already read in this build. It is what the screenshots use.
                Qt.callLater(function() { root.whatsNewOpen = true })
            } else if (a.startsWith("--openurl=")) {
                cliOpen = true   // QA: it does not restore the session, it opens this URL
                Qt.callLater(function() { catalog.openUrl(a.substring(10), "selftest") })
            }
        }
        // Apply the source chosen in Settings. A --src= argument above
        // wins for that run; otherwise the saved default takes effect.
        if (!root.qaHasSrc) {
            const defSrc = root.cfgGet("defaultSource")
            if (defSrc !== "") {
                for (let j = 0; j < sources.list.length; j++)
                    if (sources.list[j].id === defSrc)
                        sources.select(defSrc)
            }
        }
        // The QA launcher query: the launcher is opened with it typed in.
        if (root.qaLauncherSearch.length > 0)
            Qt.callLater(root.toggleLauncher)
        // The QA query is fired once the page is already mounted. It asks
        // for the same three things the page does by hand, so a screenshot
        // of --search= looks like a real search.
        if (cliSearch.length > 0) {
            Qt.callLater(function() {
                catalog.searchAll(cliSearch)
                catalog.searchArtists(cliSearch)
                catalog.searchPlaylists(cliSearch)
            })
        }
        root.loadHiddenSections()
        root.shortcutLyrics = cfgGet("shortcutLyrics") || "L"
        root.shortcutQueue = cfgGet("shortcutQueue") || "Q"
        root.shortcutFullscreen = cfgGet("shortcutFullscreen") || "F11"
        followSys = cfgGet("followSystem") !== "false"
        // Phone: compact spacing and type are the default (the desktop
        // layout felt too spread out on a 6" screen). It can still be
        // turned off explicitly in Ajustes -> Apariencia.
        root.compactUi = cfgGet("compactUi") === "true"
                         || (root.isPhone && cfgGet("compactUi") === "")
        root.pageOrder = root.orderedPagesFromString(cfgGet("pageOrder"))
        {
            const cs = parseInt(cfgGet("coverSizeMode"))
            root.coverSizeMode = (cs >= 0 && cs <= 2) ? cs : 1
        }
        root.homeViewMode = parseInt(cfgGet("homeViewMode")) === 1 ? 1 : 0

        // Player, lyrics, Discord and download preferences.
        skipNoLyrics = cfgGet("skipNoLyrics") === "true"   // off by default
        offlineOnly = cfgGet("offlineOnly") === "true"
        lyricsEnabled = cfgGet("lyricsEnabled") !== "false"
        {
            const fs = parseFloat(cfgGet("lyricsFontSize"))
            root.lyricsFontSize = (!isNaN(fs) && fs >= -2 && fs <= 2 && fs !== 0)
                                  ? fs : 0
        }
        discordEnabled = cfgGet("discordRpc") === "true"
        autoplayEnabled = cfgGet("autoplay") !== "false"
        queueEndMode = parseInt(cfgGet("queueEndMode"))
        if (isNaN(queueEndMode) || queueEndMode < 0 || queueEndMode > 2)
            queueEndMode = 2
        resumeOnOpen = cfgGet("resumeOnOpen") !== "false"
        {
            const sm = parseInt(cfgGet("sleepTimerMinutes"))
            root.sleepTimerMinutes = (sm > 0) ? sm : 0
            root.sleepRemaining = root.sleepTimerMinutes * 60
            if (root.sleepTimerMinutes > 0)
                sleepTick.running = true
        }
        // Dynamic background (the blurred artwork behind everything): on a
        // phone the veil is 5x larger and the artwork turns into a smear
        // that eats the contrast, so it is OFF by default there. It stays
        // available in Ajustes -> Apariencia.
        {
            const dyn = cfgGet("dynamicBg")
            Sys.dynamicBg = (dyn === "") ? !Theme.touch : (dyn !== "false")
        }
        // First wash computation: if the restored session already brings a
        // track, its thumbnail is blurred now (if not, the track change will
        // do it). ALWAYS, not only when the dynamic background is on: the
        // cinema mode (fullscreen lyrics) paints this wash regardless of
        // that setting, so the backend must keep it fresh.
        // The CPU blur is heavy: run it after the first frame so it does not
        // starve the startup animation on a phone.
        if (root.currentThumb) {
            const startThumb = root.currentThumb
            Qt.callLater(function() { wash.setSource(startThumb) })
        }
        // Repeat mode (0/1/2) and word level karaoke. They are pushed to
        // the backend so the published state starts with the right value.
        {
            const rm = parseInt(cfgGet("repeatMode"))
            root.repeatMode = (rm >= 1 && rm <= 2) ? rm : 0
            mpris.setLoopStatus(root.repeatMode === 1 ? "Playlist"
                                  : root.repeatMode === 2 ? "Track" : "None")
        }
        // Remember which side panel the user had open (queue or lyrics).
        root.panelTab = cfgGet("panelTab") === "1" ? 1 : 0
        root.panelOpen = cfgGet("panelOpen") === "true"
        root.karaokeWords = cfgGet("karaokeWords") !== "false"
        root.lyricsLiriqo = cfgGet("lyricsLiriqo") !== "false"
        root.lyricsTranslate = cfgGet("lyricsTranslate") === "true"
        lyrics.setLiriqoEnabled(root.lyricsLiriqo)
        lyrics.setOfflineOnly(root.offlineOnly)
        lyrics.setTranslateTo(root.lyricsTranslate
                              ? (lang.current === "en" ? "en" : "es") : "")
        if (typeof lyrics !== "undefined")
            lyrics.karaoke = root.karaokeWords
        // Saved compensation: the backend publishes it as is so the
        // desktop widgets match the audio from the first second.
        applyCalibratedOffset()
        player.setQuality(cfgGet("audioQuality") || "max")
        // On a phone the resolver is a single-lane WebView chain: a high
        // count queues nine resolves behind one and stalls the UI, which is
        // worse on mobile data. Cap the restored value to a sane default.
        root.prefetchCount = Math.min(isPhone ? 4 : 10, Math.max(1,
            parseInt(cfgGet("prefetchCount"), 10) || 1))
        // The app's Client ID is already embedded in the backend; the user
        // only cares about the on/off switch.
        discord.configure(discordEnabled, "")
        if (cfgGet("downloadFolder"))
            downloads.setFolder(cfgGet("downloadFolder"))

        // Restores the last session (queue + track PAUSED + volume + repeat).
        // On the phone this filled the queue, updated the notification and
        // started a lyrics lookup inside Component.onCompleted, holding the
        // first frame for 3.5 s. Defer it until the window is already up.
        Qt.callLater(function() { root.restoreSession(cliOpen) })

        // First start after an update: what changed, once per version. It
        // waits a moment so it does not fight with the window opening (on a
        // phone the panel landed while the surface was still being created).
        if (root.whatsNewVersion.length > 0
                && cfgGet("whatsNewForVersion") !== root.whatsNewVersion) {
            // The fixes of this version change how lyrics are split, timed
            // and cached. A cache written by the previous build would keep
            // the old glued words and wrong stamps forever, so clear it once
            // on the first run of the new version (all three platforms).
            if (typeof lyrics !== "undefined"
                    && typeof lyrics.clearAllCachedLyrics === "function") {
                const dropped = lyrics.clearAllCachedLyrics()
                if (dropped > 0)
                    console.log("[lyrics] descartadas", dropped,
                                "letras de la versión anterior")
            }
            Qt.callLater(function() { root.whatsNewOpen = true })
        }
        console.log("[boot] Main.onCompleted end", Date.now())
    }

    // Esc "back": closes overlays/panel or leaves fullscreen.
    Shortcut {
        sequence: "Escape"
        // While waiting for a shortcut key, Escape cancels the capture in
        // keyCapture. It must not also run goBack() and close the overlay.
        enabled: settingsOverlay.capturing === ""
        onActivated: { if (typeof sfx !== "undefined") sfx.play("tap"); root.goBack() }
    }

    // Android back gesture (phone only). Window-level "Back" shortcut,
    // the way the Qt Android platform notes recommend: it fires no
    // matter which item has active focus, and accepting the press stops
    // Qt from minimising the app behind our back. NOT enabled on the
    // desktop: there "Back" also binds Backspace/Alt+Left and back is
    // not a quit key anyway.
    Shortcut {
        sequence: "Back"
        enabled: settingsOverlay.capturing === "" && root.isPhone
        onActivated: { if (typeof sfx !== "undefined") sfx.play("tap"); root.handleAndroidBack() }
    }

    // ---- mouse side buttons (4 = back, 5 = forward) --------------------
    // It goes to the back (z:-1) and only accepts those two buttons, so
    // it does not bother the rest of the interface: normal clicks reach
    // the items on top.
    MouseArea {
        anchors.fill: parent
        z: -1
        acceptedButtons: Qt.BackButton | Qt.ForwardButton
        onPressed: (mouse) => {
            if (mouse.button === Qt.BackButton)
                root.mouseNavBack()
            else if (mouse.button === Qt.ForwardButton)
                root.mouseNavForward()
        }
    }

    // ---- queue -----------------------------------------------------------
    // The `queue` model is ALWAYS the real playback order. With the
    // shuffle on it is shuffled when the list is loaded and
    // `next()`/`prev()` just walk the model up and down, so the queue in
    // the side panel shows exactly "how the playback will go".
    ListModel { id: queue }
    property int queueIndex: -1
    property string currentTitle: ""
    property string currentArtist: ""
    property string currentThumb: ""
    // The background wash is recomputed with the current track's
    // thumbnail: the backend downloads it, blurs it in the CPU and
    // publishes it through its provider ("image://wash"). Without the
    // dynamic background no network is used.
    onCurrentThumbChanged: wash.setSource(root.currentThumb)
    // YouTube videoId of the playing track ("" if it does not apply).
    property string currentVideoId: ""
    // Local "liked" state of the current track (refreshed on change).
    property bool currentLiked: false
    // setVideoId (row in its playlist) if the track was opened from a YTM list.
    property string currentSetId: ""
    // List picker for "add to list".
    property bool playlistPickerOpen: false
    // Bulk mode: the picker can add many tracks, merge two lists or clone
    // one. `pickerMode` is "", "many", "merge" or "clone".
    property string pickerMode: ""
    property string pickerSourceId: ""
    property var pickerVideoIds: []
    property int pickerLimit: 200
    // Target track of the picker (+ button of a row or of the bottom bar).
    property string pickerVideoId: ""
    property bool shuffle: false
    // Repeat in three states (button cycle): 0 = off, 1 = repeat the LIST
    // (when it runs out it goes back to the first track), 2 = repeat the
    // current TRACK. It used to be a boolean that only meant "repeat the
    // track".
    property int repeatMode: 0
    // Fullscreen lyrics (cinema mode, Liner style): an overlay on top of
    // everything.
    property bool fsLyricsOpen: false
    // Queue sheet drawn ON TOP of the cinema (the cinema does not close:
    // the queue adapts to it instead of opening the side panel).
    property bool fsQueueOpen: false
    // QA: open the cinema mode as soon as there is a track playing.
    property bool qaFsLyrics: false
    property bool qaHasSrc: false
    property bool npPlaying: false
    // QA: open the launcher with a query already in the field.
    property string qaLauncherSearch: ""

    Timer {
        running: root.qaFsLyrics && root.currentTitle.length > 0
        interval: 400
        repeat: false
        onTriggered: { root.qaFsLyrics = false; root.openFullscreenLyrics() }
    }
    // Word level karaoke for the views that bring word level timings; if
    // it is off (or there are no timings) the whole line lights up when
    // it is sung.
    property bool karaokeWords: true
    property bool lyricsLiriqo: true
    property bool lyricsTranslate: false
    // Lyrics compensation in seconds (+ advances, - delays). The backend
    // publishes it for the widgets; the views share it that way.
    // The compensation that is applied: the backend is the one that holds
    // it (the view of the lyrics and the settings write there).
    readonly property real lyricsOffset: (typeof lyrics !== "undefined")
        ? Number(lyrics.offset || 0) : 0
    // Original order of the loaded list (to restore it when the shuffle is
    // turned off).
    property var originalOrder: []
    // Does the queue already reflect the shuffled order?
    property bool queueShuffled: false
    // A list is loading / it has to be played as soon as it arrives.
    property bool listLoading: false
    property bool pendingPlay: false
    // List URL whose lyrics cache is being cleared once its tracks arrive.
    property string pendingLyricsClearUrl: ""
    // Avoids repeating the lyrics request for the same track+duration.
    property string lyricsKey: ""
    // Avoids resending the MPRIS/Discord metadata on every position
    // tick.
    property string metaKey: ""
    property string metaArtist: ""
    // Last.fm: metadata of the track being played and the position it
    // reached, so the previous track can be scrobbled when it changes.
    property string scrobbleArtist: ""
    property string scrobbleTitle: ""
    property real scrobbleDuration: 0
    property real scrobblePlayPos: 0
    Connections {
        target: player
        function onPositionChanged() {
            if (root.currentTitle.length > 0)
                root.scrobblePlayPos = Math.max(root.scrobblePlayPos, Number(player.position))
        }
    }
    // ---- persistent session (restored PAUSED on startup) ---------------
    // sessionLoaded avoids saving before the session has been restored.
    property bool sessionLoaded: false
    // Saved volume waiting to be applied when mpv is ready (-1 = none).
    property int pendingVolume: -1
    // Is a YouTube Music radio/autoplay on the way for the current track?
    property bool autoplayRadioPending: false
    property string autoplayRadioSeed: ""
    // Title/artist of the radio seed, captured when the radio is asked
    // so the filter does not depend on whatever is playing later.
    property string radioSeedTitle: ""
    property string radioSeedArtist: ""
    // The queue ran out while waiting for that radio: when it arrives the
    // playback has to start with the first new track (not just add it to
    // the queue).
    property bool radioResumePending: false
    // Radio asked by hand from the track menu (not by autoplay): the
    // queue grows the same way, but nothing is resumed when the seed
    // ends. The retry lives in manualRadioTimer: fetchRadio is
    // best-effort and it is ignored while the catalogue is still busy
    // with the previous request.
    property bool manualRadioPending: false
    property string manualRadioSeed: ""
    // Name of the artist whose radio is being built ("Radio of X" menu);
    // empty when no request is running.
    property string artistRadioPending: ""
    // Attempts made for the manual radio request (see tryManualRadio).
    property int manualRadioTries: 0
    // ---- replacing a failed track ----------------------------------------
    // A YouTube track may come from a list whose video no longer exists
    // (deleted, blocked): after the engine's retries another version of
    // the SAME song is looked up in YouTube Music and it replaces the
    // row. If there is none, it moves on with a notice. It is only tried
    // once per track.
    property string swapVideoId: ""

    // "Play radio of this song": the track plays right away and the radio
    // arrives as "up next" entries. If the autoplay is on, playTracks
    // already asks for the radio with that same seed; if not, we ask for
    // it explicitly and retry it while the catalogue is busy.
    function startSongRadio(t) {
        const vid = root.videoIdOf(String((t || {}).url || ""))
        if (!vid)
            return
        root.playTracks([t], 0)
        if (!root.autoplayEnabled)
            root.requestManualRadio(vid, t.title, t.artist)
    }

    // "Radio of the artist": first their main track has to be resolved
    // (the most played one), which sounds as the seed, and then their
    // radio arrives.
    function startArtistRadio(t) {
        const name = String((t || {}).artist || "")
        if (!name)
            return
        root.artistRadioPending = name
        root.toast(qsTr("Montando la radio de %1…").arg(name))
        catalog.resolveArtistRadio(name)
    }

    // Request (with retry) of the radio of a seed already in the queue.
    function requestManualRadio(vid, seedTitle, seedArtist) {
        root.manualRadioPending = true
        root.manualRadioSeed = vid
        root.radioSeedTitle = String(seedTitle || root.currentTitle || "")
        root.radioSeedArtist = String(seedArtist || root.currentArtist || "")
        root.manualRadioTries = 0
        manualRadioTimer.restart()
        root.tryManualRadio()
    }

    function tryManualRadio() {
        if (!root.manualRadioPending)
            return
        root.manualRadioTries++
        // fetchRadio does nothing while the catalogue is busy; the timer
        // retries every second up to 12 attempts and then gives up.
        catalog.fetchRadio(root.manualRadioSeed)
        if (root.manualRadioTries >= 12) {
            root.manualRadioPending = false
            root.manualRadioSeed = ""
            root.toast(qsTr("La radio no responde, inténtalo otra vez"))
        }
    }

    // Normalised copy of a track: it keeps title/artist/url/duration/
    // source/cover and, when the source provides them, album and index.
    function trackObj(t) {
        t = t || {}
        const thumb = String(t.thumb || "")
        const cover = String(t.cover || "")
        const ar = String(t.artist || "")
        return {
            title: String(t.title || ""),
            // On some lists the artist column carries the play count
            // ("19 M reproducciones"). That is never the artist.
            artist: root.looksLikePlayCount(ar) ? "" : ar,
            url: String(t.url || ""),
            duration: Number(t.duration || 0),
            source: String(t.source || ""),
            thumb: thumb || cover,
            cover: cover || thumb,
            album: String(t.album || ""),
            liked: t.liked === true || t.liked === "true",
            setId: String(t.setId || ""),
            index: (typeof t.index === "number") ? t.index : -1
        }
    }

    // JS array or ListModel (including the current queue) -> list of copies.
    // It is copied BEFORE emptying the queue: if the list "already comes
    // from the queue" nothing is duplicated or lost that way.
    function toTrackList(list) {
        const out = []
        if (!list)
            return out
        if (typeof list.get === "function" && typeof list.count === "number") {
            for (let i = 0; i < list.count; i++)
                out.push(trackObj(list.get(i)))
        } else {
            const n = Number(list.length || 0)
            for (let i = 0; i < n; i++)
                out.push(trackObj(list[i]))
        }
        return out
    }

    // (Re)fills the model with the given list, in that exact order.
    function fillQueue(arr) {
        queue.clear()
        for (let i = 0; i < arr.length; i++) {
            const t = trackObj(arr[i])
            queue.append({ title: t.title, artist: t.artist, url: t.url,
                           duration: t.duration, source: t.source,
                           thumb: t.thumb, cover: t.cover, album: t.album,
                           liked: t.liked, setId: t.setId })
        }
    }

    // Fisher-Yates, in place.
    function fisherYates(a) {
        for (let i = a.length - 1; i > 0; i--) {
            const j = Math.floor(Math.random() * (i + 1))
            const tmp = a[i]
            a[i] = a[j]
            a[j] = tmp
        }
        return a
    }

    // Shuffles the queue IN PLACE: the current track stays where it was
    // (the playback is not cut) and the rest is reordered around it.
    function reshuffleQueue() {
        const arr = toTrackList(queue)
        if (arr.length < 2) {
            queueShuffled = arr.length > 0
            return
        }
        const cur = queueIndex
        const rest = []
        for (let i = 0; i < arr.length; i++)
            if (i !== cur)
                rest.push(arr[i])
        fisherYates(rest)
        const out = []
        let k = 0
        for (let i = 0; i < arr.length; i++)
            out.push(i === cur ? arr[i] : rest[k++])
        fillQueue(out)
        queueIndex = cur
        queueShuffled = true
        // The playback order changed: what was pre-fetched is useless now.
        player.clearPrefetch()
    }

    // Goes back to the original order of the list. The playing track keeps
    // playing (it is not reloaded) and only the model around it is
    // reordered.
    function restoreOriginalOrder() {
        const cur = toTrackList(queue)
        const playing = (queueIndex >= 0 && queueIndex < cur.length)
                        ? cur[queueIndex] : null
        const order = (originalOrder && originalOrder.length)
                      ? originalOrder.slice() : cur.slice()
        let idx = -1
        if (playing) {
            for (let i = 0; i < order.length; i++)
                if (order[i].url === playing.url
                        && order[i].title === playing.title) {
                    idx = i
                    break
                }
            // Leftover (e.g. the queue came from another source): it is not
            // lost.
            if (idx < 0) {
                order.unshift(playing)
                idx = 0
            }
        }
        fillQueue(order)
        if (idx >= 0)
            queueIndex = idx
        else if (queueIndex >= order.length)
            queueIndex = order.length - 1
        queueShuffled = false
        // The playback order changed: what was pre-fetched is useless now.
        player.clearPrefetch()
    }

    // ---- Artist (search, discography and "play all") ---------------------
    // Full artist page: their discography arrives from the newest to the
    // oldest. "Play all" starts with the first album and asks for the
    // others one by one, adding their tracks to the queue on the fly; the
    // shuffle shuffles the whole queue once it is complete.
    property bool artistOpen: false
    property var artistCur: null           // { name, browseId, thumb }
    // Sections of the open artist page (songs, albums, singles, radios,
    // similar) + the full discography for "Play all".
    property var artistPageData: ({})
    property var artistAlbums: []
    property bool artistBusy: false
    // What the app expects from the albums: "" none, "all", "shuffle",
    // "album".
    property string artistWant: ""
    property string artistWantBrowse: ""   // browseId requested in flight
    property var artistFetchQueue: []      // browseIds still missing
    property bool artistStarted: false     // the first track already played
    property int artistAdded: 0            // tracks added from the batch

    // Opens an artist's page and asks for their discography.
    function openArtist(a) {
        if (!a || !a.browseId)
            return
        root.artistCur = a
        root.artistAlbums = []
        root.artistPageData = ({})
        root.artistBusy = true
        root.artistOpen = true
        catalog.fetchArtistPage(a.browseId, a.name)
    }

    // Info of the playing track for the context menus of the bar and of
    // the cinema mode: it is built with what the player and the app
    // publish.
    function nowPlayingTrack() {
        const vid = String(root.currentVideoId || "")
        return {
            title: String(root.currentTitle || ""),
            artist: String(root.currentArtist || ""),
            url: vid !== "" ? "https://www.youtube.com/watch?v=" + vid
                             : String(player.currentUrl || ""),
            thumb: String(root.currentThumb || ""),
            cover: String(root.currentThumb || ""),
            duration: Number(player.duration || 0),
            liked: root.currentLiked === true,
            source: ""
        }
    }

    // The loose artist names (bar, cinema) have no browseId: the artist is
    // looked up and the closest one is opened - the first results of the
    // search - preferring the one with exactly the same name.
    property string artistNavPending: ""
    // The text that goes where the artist goes on some lists is really how
    // many times the song has been played ("19 M reproducciones").
    // Covers, nightcore edits and fan uploads of the seed song are not
    // the track the user asked for. Used both when a radio arrives and
    // when a saved queue is restored at startup.
    function isRadioJunk(title, artist, seedTitle, seedArtist) {
        const t = String(title || "").toLowerCase()
        // Some uploads put the view count in the artist column
        // ("Slipknot • 6,6 M de visualizaciones"). Strip it before comparing.
        const a = String(artist || "").split("•")[0].trim().toLowerCase()
        if (!t && !a)
            return false
        const bad = /nightcore|cover|slowed|sped[ -]?up|reverb|bass boosted|not mine|karaoke|instrumental version|\(live\)|live at|performance|plays |drum|tutorial|reaction|\(fan|(?:^|\s)live(\s|$)|^episodio|episodio\b|rock feed news|favorite band album ranking/i
        if (bad.test(t) || bad.test(a))
            return true
        const seed = String(seedTitle || "").toLowerCase()
        if (seed.length >= 4 && t.indexOf(seed) >= 0 && seedArtist
            && a !== String(seedArtist).toLowerCase())
            return true
        return false
    }

    function looksLikePlayCount(text) {
        const t = String(text || "").trim()
        return /^[\d.,]+\s*([kmb]|mil|mill[oó]n(es)?|million)?\s*(reproducciones|reproducci[oó]n|plays?|visualizaciones|vistas|views)$/i.test(t)
    }
    // YouTube's "Isirecords and 2 more" is a UI hint, not an artist name.
    function cleanArtist(text) {
        return String(text || "")
            .replace(/,?\s+(?:and|y)\s+\d+\s+(?:more|m[aá]s)\s*$/i, "")
            .trim()
    }
    // Some providers put "Artist - Title" in the title field. Strip the
    // artist prefix and trailing video tags so the dock shows only the name.
    // Shared tap feedback: a quick grow then settle with a soft overshoot.
    // Call from any control's click/tap handler to give it a lively pop.
    property real popAmount: 1.18
    SequentialAnimation {
        id: tapPopAnim
        property var popTarget: null
        NumberAnimation { target: tapPopAnim.popTarget; property: "scale"; to: root.popAmount; duration: Theme.animMs(90) }
        NumberAnimation { target: tapPopAnim.popTarget; property: "scale"; to: 1; duration: Theme.animMs(240); easing.type: Easing.OutBack }
    }
    function tapPop(item, amount) {
        tapPopAnim.stop()
        tapPopAnim.popTarget = item
        root.popAmount = amount || 1.18
        tapPopAnim.restart()
    }

    function displayTitle(title, artist) {
        let t = String(title || "").trim()
        const a = root.cleanArtist(artist)
        // The provider often puts "Artist - Title" in the title even when
        // its artist field is the uploader ("SUMERIAN"): strip any leading
        // "Name - " when the title has that shape.
        const dash = t.indexOf(" - ")
        if (dash > 0 && dash < 40)
            t = t.slice(dash + 3)
        else if (a !== "" && t.toLowerCase().indexOf(a.toLowerCase() + " - ") === 0)
            t = t.slice(a.length + 3)
        // Video suffixes, with or without brackets.
        t = t.replace(/[\s\[\(]*(?:official\s*)?(?:music\s*)?(?:lyric\s*)?(?:video|audio|visualizer|hd|hq|4k)[\s\]\)]*$/gi, "")
        return t.trim()
    }
    // Some providers put the record label / uploader in the artist field
    // ("SUMERIAN") while the real artist is the prefix of the title.
    function displayArtist(title, artist) {
        let a = root.cleanArtist(artist)
        const t = String(title || "").trim()
        const dash = t.indexOf(" - ")
        if (dash > 0 && dash < 40) {
            const prefix = t.slice(0, dash).trim()
            if (prefix !== "" && !/^(?:official|video|audio|music|hd|hq|4k)$/i.test(prefix))
                a = root.cleanArtist(prefix)
        }
        return a
    }
    // A line with more than one artist: a separator between names, or a
    // "feat."/"ft." inside it.
    function looksMultiArtist(name) {
        const n = String(name || "")
        return /,|&|\bfeat\b|\bft\b|\bfeaturing\b| con /i.test(n)
    }
    function openArtistByName(name) {
        const n = String(name || "").trim()
        if (n === "" || root.artistNavPending !== "")
            return
        root.artistNavPending = n
        catalog.searchArtists(n)
    }

    // The searched artists arrive: open the chosen one and forget the
    // wait.
    Connections {
        target: catalog
        function onArtistsReady(artists) {
            const n = root.artistNavPending
            if (n === "")
                return
            root.artistNavPending = ""
            const list = artists || []
            if (list.length === 0) {
                root.toast(qsTr("No encuentro a %1").arg(n))
                return
            }
            const ln = n.toLowerCase()
            let pick = null
            for (const a of list) {
                if (String(a.name || "").trim().toLowerCase() === ln) {
                    pick = a
                    break
                }
            }
            // "A, B", "A & B", "A feat. B": that line is not one artist, so
            // the search of the whole string never matches exactly. Instead
            // of opening the first thing that comes back (which used to be
            // the wrong one), the artists found are offered one by one.
            if (!pick && root.looksMultiArtist(n)) {
                // The ones whose name really appears in the line come
                // first: the search also brings back artists that are not
                // in it, and they would be noise.
                const inside = []
                const rest = []
                for (const ar of list) {
                    const an = String(ar.name || "").trim()
                    if (an === "")
                        continue
                    if (ln.indexOf(an.toLowerCase()) >= 0)
                        inside.push(ar)
                    else
                        rest.push(ar)
                }
                const pool = inside.length > 0 ? inside : rest
                const items = []
                const top = Math.min(6, pool.length)
                for (let i = 0; i < top; i++) {
                    const ar = pool[i]
                    items.push({
                        label: String(ar.name || "").trim(),
                        icon: "",
                        action: function() { root.openArtist(ar) }
                    })
                }
                if (items.length > 0) {
                    // Above the playback bar, where the name was tapped.
                    const h = playBar.visible ? playBar.height : 0
                    root.showContextMenu(items, root.width / 2,
                                         Math.max(90, root.height - h - 120))
                    return
                }
            }
            if (!pick)
                pick = list[0]
            root.openArtist(pick)
        }

        // The artist of the track that was playing with the play count in
        // its artist column ("19 M reproducciones"): it is put in the bar
        // and in the queue so it does not come back wrong.
        function onTrackArtistReady(url, artist) {
            const a = String(artist || "").trim()
            if (a === "" || root.videoIdOf(url) !== root.currentVideoId)
                return
            const cur = String(root.currentArtist || "")
            if (cur !== "" && !root.looksLikePlayCount(cur))
                return
            root.currentArtist = a
            for (let i = 0; i < queue.count; i++) {
                const e = queue.get(i)
                if (!e || root.videoIdOf(e.url) !== root.currentVideoId)
                    continue
                if (String(e.artist || "") !== a) {
                    queue.set(i, { title: e.title, artist: a, url: e.url,
                                   duration: e.duration, source: e.source,
                                   thumb: e.thumb, cover: e.cover,
                                   album: e.album, liked: e.liked,
                                   setId: e.setId })
                    // The history feeds the "Radio de ..." cards of the
                    // home page: it is corrected too, and this is the last
                    // song played, so it goes first.
                    catalog.addRecent({ title: e.title, artist: a, url: e.url,
                                        duration: e.duration,
                                        source: e.source, thumb: e.thumb,
                                        cover: e.cover, album: e.album,
                                        liked: e.liked, setId: e.setId })
                }
                break
            }
        }

        // The artist page arrived: it fills the sections. The discography
        // (complete, not cut to the page shelves) is what "Play all" walks;
        // if it did not arrive, the albums + singles of the page do.
        function onArtistPageReady(browseId, page) {
            if (!root.artistCur
                    || String(root.artistCur.browseId || "") !== String(browseId))
                return
            const d = page || ({})
            root.artistPageData = d
            const disc = (d.discography && d.discography.length) ? d.discography : []
            const al = (d.albums && d.albums.length) ? d.albums : []
            const sg = (d.singles && d.singles.length) ? d.singles : []
            root.artistAlbums = disc.length ? disc : al.concat(sg)
            root.artistBusy = false
        }
    }

    function closeArtist() {
        root.artistOpen = false
    }

    // Air that the artist page has to leave at the bottom so the playback
    // bar keeps showing (its rounded island with the blur, not only the
    // transport): the page ends right above it. On the phone the tab bar
    // stays visible too.
    function artistBottomInset() {
        let inset = Theme.panelMargin + Theme.safeBottom(Sys.safeBottom)
        if (root.isPhone)
            inset += bottomNav.height + Theme.panelGap
        if (playBar.visible)
            inset += playBar.height + Theme.panelGap
        return inset
    }

    // "Play all" / "Shuffle" over the loaded discography. The list arrives
    // newest first; `oldestFirst` reverses it. Shuffle adds everything and
    // then shuffles the queue, so it is the whole artist in random order.
    // ---- downloading albums / the whole discography ---------------------
    // Every record has an audio list on YouTube Music (OLAK5uy...) that yt-dlp
    // can enumerate. It is resolved one album at a time in the background
    // (Catalog::fetchAlbumPlaylist) and then queued in Downloads.
    property var albumDlQueue: []
    property int albumDlTotal: 0
    property int albumDlDone: 0
    // Titles of the records of the batch: Downloads uses them to count
    // how many of its downloads are still alive (the preparation queue is
    // empty long before the files finish, so the progress cannot rely on
    // albumDlQueue alone).
    property var albumDlTitles: []
    // Titles already covered by the batch: a single whose tracks are all
    // inside an album of the same discography is not downloaded twice.
    property var albumDlSeen: ({})
    property int albumDlSkipped: 0
    // Artist of the batch that is being queued ("" = loose albums):
    // Downloads shows it as a single "Discografia de X" group.
    property string albumDlArtist: ""

    function downloadAlbums(list) {
        if (typeof downloads === "undefined") {
            root.toast(qsTr("Las descargas no están disponibles aquí"))
            return
        }
        const clean = []
        for (var i = 0; i < (list || []).length; i++) {
            const a = list[i]
            if (!a || String(a.browseId || "") === "")
                continue
            const sub = String(a.subtitle || "")
            const ls = sub.toLowerCase()
            clean.push({ browseId: String(a.browseId),
                         title: String(a.title || ""),
                         subtitle: sub,
                         single: ls.indexOf("single") === 0
                                 || ls.indexOf("sencillo") === 0 })
        }
        if (clean.length === 0) {
            root.toast(qsTr("No hay discos que descargar"))
            return
        }
        // Albums/EPs first and singles last: that way, when a single
        // arrives, the tracks of the records are already listed and it is
        // possible to know whether it is already included in one of them.
        clean.sort(function (a, b) {
            return (a.single ? 1 : 0) - (b.single ? 1 : 0)
        })
        // What is going to happen and, above all, how much space it will
        // take: a whole discography is a big download and it must be
        // confirmed first (Cancelar leaves everything as it was).
        let mins = 0
        for (var m = 0; m < clean.length; m++) {
            const ls = String(clean[m].subtitle || "").toLowerCase()
            mins += ls.indexOf("single") === 0 || ls.indexOf("sencillo") === 0
                    ? 4 : (ls.indexOf("ep") === 0 ? 15 : 42)
        }
        const size = downloads.estimateSize(mins)
        const who = root.artistCur ? String(root.artistCur.name || "") : ""
        const what = clean.length === 1
                     ? qsTr("«%1»").arg(clean[0].title)
                     : qsTr("la discografía de %1 (%2 discos)")
                         .arg(who || qsTr("este artista")).arg(clean.length)
        root.askConfirm(qsTr("Vas a descargar %1. Ocupará aproximadamente %2 en disco. ¿Continuar?")
                        .arg(what).arg(size),
                        qsTr("Descargar"), function () {
            root.albumDlSeen = ({})
            root.albumDlSkipped = 0
            root.albumDlQueue = clean
            root.albumDlTotal = clean.length
            root.albumDlDone = 0
            root.albumDlTitles = clean.map(function (a) { return String(a.title || "") })
            root.albumDlArtist = (clean.length > 1 && root.artistCur)
                                 ? String(root.artistCur.name || "") : ""
            root.toast(clean.length === 1
                       ? qsTr("Preparando «%1»…").arg(clean[0].title)
                       : qsTr("Preparando %1 discos…").arg(clean.length))
            root.nextAlbumDownload()
        }, false)
    }

    function nextAlbumDownload() {
        if (root.albumDlQueue.length === 0) {
            if (root.albumDlTotal > 1 && root.albumDlDone > 0)
                root.toast(qsTr("%1 discos en la cola de descargas").arg(root.albumDlDone)
                           + (root.albumDlSkipped > 0
                              ? qsTr(" (%1 singles ya incluidos, omitidos)").arg(root.albumDlSkipped)
                              : ""))
            // The batch is only PREPARED, not downloaded: the counters are
            // kept so Downloads can show "Discografia de X - N discos"
            // while the files are still queued (they are cleaned up when
            // the batch starts again).
            root.albumDlDone = root.albumDlTotal
            return
        }
        const a = root.albumDlQueue[0]
        catalog.fetchAlbumPlaylist(a.browseId, a.title)
    }

    function artistPlayAll(albums, random, oldestFirst) {
        let list = (albums || []).slice()
        if (list.length === 0) {
            root.toast(qsTr("Este artista no tiene discos que reproducir"))
            return
        }
        if (oldestFirst)
            list.reverse()
        root.artistWant = random ? "aleatorio" : "todo"
        root.artistStarted = false
        root.artistAdded = 0
        root.artistFetchQueue = list.slice(1).map(a => String(a.browseId || ""))
        root.artistWantBrowse = String(list[0].browseId || "")
        root.toast(qsTr("Añadiendo la discografía de %1…")
                   .arg(String(root.artistCur ? root.artistCur.name : "")))
        catalog.fetchAlbumTracks(root.artistWantBrowse)
    }

    // Play only one album: the queue becomes that album.
    function artistPlayAlbum(album) {
        if (!album || !album.browseId)
            return
        root.artistWant = "album"
        root.artistWantBrowse = String(album.browseId)
        root.artistStarted = false
        root.artistAdded = 0
        catalog.fetchAlbumTracks(root.artistWantBrowse)
    }

    // Click on the cover of a record (artist page): it OPENS the album's
    // track list without playing it. It reuses the `album` request the
    // play button already does (the tracks of the record) and shows them
    // as the open list, so it works on Android too: the audio-list request
    // the download uses needs the python helper, which is not there.
    property string albumOpenName: ""

    function artistOpenAlbum(album) {
        if (!album || String(album.browseId || "") === "")
            return
        root.albumOpenName = String(album.title || "")
        root.artistWant = "open"
        root.artistWantBrowse = String(album.browseId)
        root.beginOpenList(false)
        catalog.fetchAlbumTracks(root.artistWantBrowse)
    }

    // Goes on with the album batch: asks for the next pending one or
    // closes the operation (shuffling the whole queue if it was the
    // shuffle).
    function artistAdvance() {
        const nextBid = root.artistFetchQueue.length > 0
                        ? root.artistFetchQueue.shift() : ""
        if (nextBid) {
            root.artistWantBrowse = nextBid
            catalog.fetchAlbumTracks(nextBid)
            return
        }
        const wasRandom = root.artistWant === "aleatorio"
        const added = root.artistAdded
        const who = root.artistCur ? String(root.artistCur.name) : ""
        root.artistWant = ""
        root.artistWantBrowse = ""
        root.artistFetchQueue = []
        if (wasRandom && queue.count > 1)
            reshuffleQueue()
        if (added > 0)
            root.toast(qsTr("%1 temas de %2 en la cola").arg(added).arg(who))
    }

    // Appends tracks to the end of the queue without repeating any that is
    // already there (by url). Returns how many really went in.
    function appendTracksUnique(tracks) {
        const have = {}
        for (let i = 0; i < queue.count; i++) {
            const q = queue.get(i)
            if (q && q.url)
                have[q.url] = true
        }
        let added = 0
        for (let j = 0; j < tracks.length; j++) {
            const t = tracks[j]
            if (!t || !t.url || have[t.url])
                continue
            have[t.url] = true
            queue.append(root.queueRow(t))
            added++
        }
        return added
    }

    // ---- persistent session ---------------------------------------------
    // Stores queue + playing track + shuffle/repeat + volume. The
    // significant changes call it; the volume, when it changes, is saved
    // with a debounce so it does not write to disk on every slider tick.
    function saveSession() {
        if (typeof appcfg === "undefined" || !root.sessionLoaded)
            return
        appcfg.set("playerVolume", String(player.volume))
        if (queue.count > 0) {
            const st = { queue: toTrackList(queue), index: queueIndex,
                         shuffle: shuffle, repeatMode: repeatMode }
            appcfg.set("sessionState", JSON.stringify(st))
        }
        appcfg.save()
    }

    // Restores the last session: queue + playing track + volume +
    // shuffle/repeat. The track is NOT loaded in mpv (it is ready but
    // PAUSED): the first play starts it. `skipQueue` (QA with --openurl)
    // leaves the queue empty but still recovers the volume.
    function restoreSession(skipQueue) {
        root.sessionLoaded = true
        // The Playback section of the settings: "Continuar al abrir" off
        // means a clean start (no queue, no track), which is handy to
        // always land on Inicio instead of on the last disk. The volume is
        // still restored.
        if (!skipQueue && root.resumeOnOpen) {
            const raw = cfgGet("sessionState")
            var st = null
            if (raw) {
                try {
                    st = JSON.parse(raw)
                } catch (e) {
                    st = null
                }
            }
            if (st && st.queue && st.queue.length) {
                let arr = toTrackList(st.queue)
                // A saved radio can hold covers and fan uploads picked up
                // before the filter existed. Clean it on restore too, but
                // only when it looks like a song radio (many entries share
                // the first track's title).
                if (arr.length > 3) {
                    const seedTitle = String(arr[0].title || "")
                    const seedArtist = String(arr[0].artist || "")
                    if (seedTitle.length >= 3) {
                        const clean = arr.filter(t =>
                            !root.isRadioJunk(t.title, t.artist,
                                              seedTitle, seedArtist))
                        if (clean.length)
                            arr = clean
                    }
                }
                originalOrder = arr
                fillQueue(arr)
                let idx = Number(st.index)
                if (!(idx >= 0 && idx < arr.length))
                    idx = 0
                queueIndex = idx
                const t = queue.get(idx)
                if (t) {
                    currentTitle = t.title
                    currentArtist = root.looksLikePlayCount(t.artist)
                                   ? "" : root.cleanArtist(t.artist)
                    // Prefer thumb, but if it's empty derive it from the video ID
                    // (YouTube tracks always have a videoId; this avoids a frozen
                    // background when the song has no explicit thumbnail).
                    currentThumb = root.preferCover(t.thumb, t.url)
                    root.currentVideoId = videoIdOf(t.url)
                    root.currentSetId = t.setId || ""
                    root.currentLiked = catalog.likedReady
                        ? catalog.isLiked(root.currentVideoId)
                        : (t.liked === true)
                }
                shuffle = st.shuffle === true
                // repeatMode (number) or the old boolean `repeat`: both
                // are accepted. With nothing repeatable in the queue it
                // turns off.
                if (typeof st.repeatMode === "number")
                    root.repeatMode = Math.max(0, Math.min(2, st.repeatMode))
                else if (st.repeat === true)
                    root.repeatMode = 2
                else
                    root.repeatMode = 0
                mpris.setLoopStatus(root.repeatMode === 1 ? "Playlist"
                                      : root.repeatMode === 2 ? "Track" : "None")
                // The stored queue is ALREADY in playback order (if the
                // shuffle was on it comes shuffled): marking it as such
                // stops the first next() from shuffling it again and
                // changing the order (which invalidated the pre-fetched
                // tracks).
                queueShuffled = shuffle && arr.length > 1
                mpris.setShuffle(shuffle)
                root.updateNowPlaying()
                // Warm only the CURRENT track at startup. Warming four songs
                // on a phone fills the single WebView resolve chain for
                // seconds: the window appeared late and the mini-player's
                // cover waited behind those jobs. The rest is prefetched on
                // the first real change of track, when the UI is already up.
                const warm = toTrackList(st.queue)
                Qt.callLater(function() {
                    root.prefetchHead(warm, 1)
                })
            }
        }
        // Without a stored value the volume is not touched (mpv starts
        // with its own); "" -> -1 avoids falling to 0 and muting the
        // app on the first startup.
        const pv = cfgGet("playerVolume")
        root.pendingVolume = pv === "" ? -1 : Number(pv)
        if (player.ready)
            root.applyPendingVolume()
    }

    function applyPendingVolume() {
        if (root.pendingVolume < 0)
            return
        const v = root.pendingVolume
        root.pendingVolume = -1
        if (v >= 0 && v <= 150)
            player.setVolume(v)
    }

    // First play after restoring the session: if mpv has nothing loaded
    // it starts the current track; if there is something, it only
    // toggles the pause.
    function togglePlay() {
        if (!player.hasFile && root.currentTitle.length > 0
                && root.queueIndex >= 0 && root.queueIndex < queue.count) {
            root.startCurrent()
            return
        }
        player.playPause()
    }

    function setSleepTimer(min) {
        root.sleepTimerMinutes = min
        root.sleepRemaining = min * 60
        root.cfgSet("sleepTimerMinutes", min)
        if (min > 0)
            sleepTick.running = true
        else
            sleepTick.stop()
    }

    // Counts down only while music plays. When it reaches zero: pause,
    // clear the setting and tell the user.
    Timer {
        id: sleepTick
        interval: 1000
        running: false
        repeat: true
        onTriggered: {
            if (!player.playing)
                return
            root.sleepRemaining--
            if (root.sleepRemaining <= 0) {
                root.sleepRemaining = 0
                root.setSleepTimer(0)
                if (player.playing)
                    player.playPause()
                root.toast(qsTr("Temporizador terminado"))
            }
        }
    }

    function requestPlay() {
        if (!player.hasFile && root.currentTitle.length > 0
                && root.queueIndex >= 0 && root.queueIndex < queue.count) {
            root.startCurrent()
        } else if (!player.playing) {
            player.playPause()
        }
    }

    // Queue panel "Mezclar": turn shuffle on if needed, then reshuffle the
    // visible order in place. The current track keeps its index.
    function reshuffleQueueFromPanel() {
        if (!shuffle) {
            shuffle = true
            mpris.setShuffle(true)
        }
        if (queue.count > 1)
            reshuffleQueue()
        queueShuffled = shuffle && queue.count > 1
        toast(qsTr("Cola mezclada"))
        saveSession()
    }

    function toggleShuffle() {
        shuffle = !shuffle
        if (queue.count > 0) {
            if (shuffle)
                reshuffleQueue()      // the visible queue goes to random order
            else
                restoreOriginalOrder() // original stable order
        }
        mpris.setShuffle(shuffle)
        toast(shuffle ? qsTr("Aleatorio activado") : qsTr("Aleatorio desactivado"))
        root.saveSession()
        // Repaint the notification button right away, not on the next song.
        root.updateNowPlaying()
    }

    // Extracts the videoId (youtube.com/watch?v= / youtu.be/ /
    // music.youtube.com) from a track's URL. Empty if the track is not
    // from YouTube.
    function videoIdOf(url) {
        const u = String(url || "")
        var m = /[?&]v=([A-Za-z0-9_-]{6,})/.exec(u)
        if (m)
            return m[1]
        const m2 = u.match(/youtu\.be\/([A-Za-z0-9_-]+)/)
        return m2 ? m2[1] : ""
    }

    // A stored 120x120 Google avatar (w120 / s-l90) is NOT the cover: as a
    // wash it paints the artist's face, often from the previous track. When
    // the video is known, the YouTube thumbnail is the real artwork.
    function preferCover(thumb, url) {
        const vid = videoIdOf(url)
        const t = String(thumb || "")
        const avatar = t.indexOf("yt3.googleusercontent.com") >= 0
                    && /w120|s-l90|w48|s68/.test(t)
        if (vid && (t === "" || avatar))
            return "https://i.ytimg.com/vi/" + vid + "/mqdefault.jpg"
        return t
    }

    // Extracts the id from a YouTube Music playlist URL (?list=XXXX).
    function listIdOf(url) {
        const m = /[?&]list=([A-Za-z0-9_-]+)/.exec(String(url || ""))
        return m ? m[1] : ""
    }

    function toggleRepeat() {
        // Repeat button cycle: off -> list -> track -> off.
        root.repeatMode = (root.repeatMode + 1) % 3
        cfgSet("repeatMode", root.repeatMode)
        mpris.setLoopStatus(root.repeatMode === 1 ? "Playlist"
                              : root.repeatMode === 2 ? "Track" : "None")
        toast(root.repeatMode === 0 ? qsTr("Repetición desactivada")
            : root.repeatMode === 1 ? qsTr("Repetir la lista") : qsTr("Repetir la canción"))
        root.saveSession()
        root.updateNowPlaying()
    }

    // Lyrics compensation (seconds). It is saved in the config, sent to
    // the backend - which publishes it for the desktop widgets - and the
    // on screen views pick it up when the notice arrives.
    // Applies the saved compensation for the track that is about to load.
    // The audio check writes a per-track value in 50 ms steps, so a small
    // drift is kept instead of being rounded to the nearest quarter second.
    function applyCalibratedOffset() {
        if (typeof lyrics === "undefined")
            return
        const lo = parseFloat(cfgGet("lyricsOffset"))
        let offset = isNaN(lo) ? 0 : Math.round(lo * 4) / 4
        let map = {}
        try {
            map = JSON.parse(cfgGet("lyricsOffsetByTrack") || "{}")
        } catch (e) {
            map = {}
        }
        const keys = []
        // The current track wins: trackKey can still name the previous
        // song when this runs from maybeFetchLyrics().
        keys.push(String(root.currentArtist || "") + " - "
                  + String(root.currentTitle || ""))
        if (typeof lyrics.trackKey === "string" && lyrics.trackKey)
            keys.push(lyrics.trackKey)
        for (const k of keys) {
            const saved = parseFloat(map[k])
            if (!isNaN(saved)) {
                offset = Math.round(saved * 20) / 20
                break
            }
        }
        lyrics.setPublishedOffset(offset)
    }

    function setLyricsOffset(v) {
        // The same range as the view of the lyrics.
        // 50 ms steps: the reader (applyCalibratedOffset) also uses 20ths
        // of a second. 250 ms steps made the karaoke jump visibly when
        // nudging the timing.
        const x = Math.round(Theme.clamp(v, -180, 180) * 20) / 20
        cfgSet("lyricsOffset", x.toFixed(2))
        // The setting changes the SAME per-track value the lyrics view
        // uses: before, the panel wrote only the global one and the next
        // song came out with the previous one's adjustment.
        if (typeof lyrics !== "undefined" && lyrics.trackKey) {
            let map = {}
            try {
                map = JSON.parse(cfgGet("lyricsOffsetByTrack") || "{}")
            } catch (e) {
                map = {}
            }
            map[String(lyrics.trackKey)] = x
            cfgSet("lyricsOffsetByTrack", JSON.stringify(map))
        }
        if (typeof lyrics !== "undefined") {
            // The backend is the one that holds the value: the panel and
            // the view of the lyrics read it from there (so they never
            // show a stale one).
            lyrics.setPublishedOffset(x)
        }
    }

    // ---- integrations (lyrics / Discord / MPRIS) ------------------------
    // Asks for the lyrics only once the real duration of the track is
    // known. It also serves as a retry: if the immediate attempt
    // (without duration) found no lyrics, here it is asked again with
    // the real duration as soon as mpv reports it. That way there is no
    // need to pause/resume for it to "detect".
    function fetchLyrics() {
        if (!root.lyricsEnabled || !root.currentTitle)
            return
        let dur = player.duration
        // During fast skips the engine still reports the PREVIOUS track's
        // length while currentTitle is already the new one: asking the
        // providers with that length fetched lyrics for the wrong version
        // (and the wrong song). Use the queue's duration until they agree.
        const row = queueIndex >= 0 && queueIndex < queue.count
                    ? queue.get(queueIndex) : null
        const wantDur = row ? Number(row.duration || 0) : 0
        if (dur <= 0)
            dur = wantDur
        else if (wantDur > 0 && Math.abs(dur - wantDur) > 3)
            dur = wantDur
        // Which track the lyrics in memory belong to. If they are not
        // from THIS one, the lyrics on screen (and the ones the desktop
        // widget reads) are from the PREVIOUS song: the new ones have to be
        // asked for.
        const want = root.currentArtist + " - " + root.currentTitle
        const sameTrack = String(lyrics.trackKey || "") === want
        // Length that was used for the lookup. 0 means the immediate
        // attempt did not know it yet: the providers may have picked
        // another version of the song (the studio timings fitted to an
        // acoustic video make the lyrics run ahead), so they are asked
        // for again now that the real length is known.
        const gotDur = Number(lyrics.duration || 0)
        const fits = sameTrack && gotDur > 0 && Math.abs(gotDur - dur) <= 10
        // A cached track never reaches fetch(), so the calibrated offset
        // has to be applied before any of the early returns below.
        applyCalibratedOffset()
        // The lyrics of this version are already on screen.
        if (fits && (lyrics.hasLyrics || lyrics.hasSynced))
            return
        // A request for THIS track is already in flight with a length
        // that fits (or without one yet): it is left to finish. If it was
        // asked for another length, the real one wins and it is repeated.
        if (sameTrack && lyrics.loading
                && (gotDur <= 0 || Math.abs(gotDur - dur) <= 10))
            return
        const key = want + "|" + Math.round(dur)
        if (root.lyricsKey === key)
            return
        root.lyricsKey = key
        lyrics.fetch(root.currentArtist, root.currentTitle, dur,
                     root.currentVideoId)
    }

    // Refreshes Discord + MPRIS with the current position/state. The
    // metadata (title/artist/cover/duration) is only resent when it
    // changes.
    function updateNowPlaying() {
        const dur = player.duration
        const clean = root.cleanArtist(root.currentArtist)
        const key = root.currentTitle + "|" + clean + "|"
                    + Math.round(dur) + "|" + root.currentThumb
        // A track loaded before the artist cleanup had a raw "and N more"
        // value: republish once with the cleaned name.
        if (key === root.metaKey && root.metaArtist !== clean)
            root.metaKey = ""
        if (key !== root.metaKey) {
            root.metaArtist = clean
            // A new track: scrobble the previous one with the time it
            // actually played (LastFm applies the 30 s / 50% rule).
            if (root.scrobbleTitle.length > 0
                    && typeof lastfm !== "undefined") {
                lastfm.scrobble(root.scrobbleArtist, root.scrobbleTitle,
                                root.scrobbleDuration, root.scrobblePlayPos)
            }
            if (typeof lastfm !== "undefined")
                lastfm.nowPlaying(root.currentArtist, root.currentTitle)
            root.scrobbleArtist = root.currentArtist
            root.scrobbleTitle = root.currentTitle
            root.scrobbleDuration = dur
            root.scrobblePlayPos = 0
            root.metaKey = key
            const publishArtist = root.displayArtist(root.currentTitle, root.currentArtist)
            // Keep the desktop widget's published state in sync with the
            // track (title, artist, cover) as soon as it changes.
            if (typeof lyrics.setPublishedArt === "function") {
                lyrics.setPublishedMeta(root.displayTitle(root.currentTitle,
                                                          root.currentArtist),
                                        publishArtist, root.currentVideoId)
                lyrics.setPublishedArt(root.currentThumb)
            }
            // MPRIS and the now-playing.json file are desktop-only. On the
            // phone they did D-Bus and JSON writes for nobody, adding cost
            // to every track change.
            if (!root.isPhone) {
                mpris.updateMetadata(root.currentTitle, publishArtist, "", dur, root.currentThumb)
            }
            if (!root.isPhone && typeof appcfg !== "undefined") {
                const np = {
                    app: "lotus-tune",
                    title: String(root.currentTitle || ""),
                    artist: String(publishArtist || ""),
                    album: "",
                    art: String(root.currentThumb || ""),
                    duration: dur,
                    playing: player.playing,
                    ts: Date.now()
                }
                appcfg.writeNowPlaying(JSON.stringify(np))
            }
        }
        if (!root.isPhone && typeof appcfg !== "undefined"
            && root.npPlaying !== player.playing) {
            root.npPlaying = player.playing
            const np = {
                app: "lotus-tune",
                title: String(root.currentTitle || ""),
                artist: String(root.displayArtist(root.currentTitle, root.currentArtist) || ""),
                album: "",
                art: String(root.currentThumb || ""),
                duration: dur,
                playing: player.playing,
                ts: Date.now()
            }
            appcfg.writeNowPlaying(JSON.stringify(np))
        }
        // Discord and MPRIS have no consumer on the phone.
        if (!root.isPhone) {
            discord.setActivity(root.currentTitle, root.displayArtist(root.currentTitle, root.currentArtist), "", root.currentThumb,
                                player.position, dur, player.playing)
            // stopped=false on EVERY call: default parameters are not
            // filled in when invoking from QML (Qt demands all arguments).
            mpris.updatePlayback(player.playing, player.position, false)
            mpris.updateVolume(player.volume)
        }
        // The home widgets are gone; this only refreshes the Android
        // notification, which shares the same state object.
        if (typeof player.updateWidget === "function")
            player.updateWidget(root.currentTitle, root.currentArtist,
                                player.playing, root.shuffle, root.repeatMode,
                                root.currentLiked, root.currentThumb,
                                player.position, dur)
        root.fetchLyrics()
    }

    // Loads a list into the queue. If the shuffle is on, the song that
    // was pressed plays FIRST and the rest of the queue is shuffled
    // (Fisher-Yates); from then on `next()` walks the queue linearly (no
    // jumps).
    function playTracks(list, idx, randomStart) {
        const arr = toTrackList(list)
        if (arr.length === 0 || idx < 0 || idx >= arr.length)
            return
        originalOrder = arr            // original order (copy without shuffling)
        let order = arr
        if (shuffle && arr.length > 1) {
            // "Play all" has no pressed track: with shuffle on it must not
            // always begin with the first song of the list.
            if (randomStart)
                idx = Math.floor(Math.random() * arr.length)
            // The pressed track goes first; the rest, shuffled.
            const first = arr[idx]
            const rest = arr.slice()
            rest.splice(idx, 1)
            fisherYates(rest)
            order = [first].concat(rest)
            idx = 0
        }
        fillQueue(order)
        queueShuffled = shuffle && arr.length > 1
        queueIndex = idx
        startCurrent()
        // A single song: it goes on alone with YouTube Music's
        // radio/autoplay (the "next" songs YouTube Music would use
        // without adding them by hand).
        root.autoplayRadioPending = false
        root.autoplayRadioSeed = ""
        root.radioResumePending = false
        // Any radio asked by hand for the previous queue no longer
        // makes sense: its request and its retry are dropped.
        root.manualRadioPending = false
        root.manualRadioSeed = ""
        root.artistRadioPending = ""
        manualRadioTimer.stop()
        if (arr.length === 1 && root.autoplayEnabled) {
            const only = queue.get(0)
            const vid = only ? videoIdOf(only.url) : ""
            if (vid && typeof catalog.fetchRadio === "function") {
                root.autoplayRadioPending = true
                root.autoplayRadioSeed = vid
                root.radioSeedTitle = String(only.title || "")
                root.radioSeedArtist = String(only.artist || "")
                // Deferred: if we come from tracksReady the backend still
                // has its operation running in this same tick; the
                // callLater lets it finish before asking for the radio.
                Qt.callLater(function() {
                    if (root.autoplayRadioPending
                            && root.autoplayRadioSeed === vid)
                        catalog.fetchRadio(vid)
                })
            }
        }
    }

    // How many blocked tracks were skipped in this chain. Reset whenever a
    // track really plays, so it cannot loop forever on a full-blocked queue.
    property int _blockedSkips: 0

    // ONLY what the user SEES and HEARS. Disk writes, lyrics lookups and
    // prefetch used to run here: 170-320 ms per skip on the phone froze the
    // UI when skipping quickly. They now run once, when the song STARTs
    // playing (settlePlayback), so intermediate skips cost almost nothing.
    function applyTrack(t) {
        player.hintDuration = Number(t.duration || 0)
        player.load(t.url)
        root.settlePlayback(t)
    }

    // Runs once per song that actually starts, not once per tap.
    property string _settledUrl: ""
    property var _pendingSettle: null
    function settlePlayback(t) {
        if (!t || !t.url)
            return
        // Coalesce a burst of skips: only the last song gets the heavy
        // history/lyrics/session work, and only after the UI has stopped
        // being tapped.
        root._pendingSettle = t
        settleTimer.restart()
    }
    property var _pendingDisk: null
    Timer {
        id: settleTimer
        interval: 220
        repeat: false
        onTriggered: {
            const t = root._pendingSettle
            root._pendingSettle = null
            if (t && root._settledUrl !== t.url) {
                root._settledUrl = t.url
                settleNow(t)
            }
        }
    }

    // Disk writes are a second, later step: writing library.json and the
    // session in the same frame as the lyrics/notification caused a small
    // hitch right after the song change. 700 ms later the UI is idle.
    Timer {
        id: diskTimer
        interval: 700
        repeat: false
        onTriggered: {
            const t = root._pendingDisk
            root._pendingDisk = null
            if (!t)
                return
            catalog.addRecent({ title: t.title, artist: t.artist, url: t.url,
                                duration: t.duration, source: t.source, thumb: t.thumb || "",
                                setId: t.setId || "" })
            root.saveSession()
        }
    }

    function settleNow(t) {
        if (root.lyricsEnabled && root.currentTitle) {
            applyCalibratedOffset()
            lyrics.fetch(root.currentArtist, root.currentTitle,
                         Number(t.duration || 0), root.currentVideoId)
        }
        prefetchAhead(queueIndex, root.prefetchCount)
        root.updateNowPlaying()
        root._pendingDisk = t
        diskTimer.restart()
    }
    // Counts real listening seconds. The old version compared positions
    // across track changes and never fired; adding one tick of "heard"
    // time is enough for "Más escuchado" to rank by seconds, not plays.
    function noteListened() {
        if (typeof catalog === "undefined" || typeof player === "undefined")
            return
        const url = String(player.currentUrl || "")
        if (url && player.playing)
            catalog.notePlayed(url, 5)
    }

    Timer {
        id: listenedTimer
        interval: 5000
        repeat: true
        running: player.playing
        onTriggered: root.noteListened()
    }

    function startCurrent() {
        if (queueIndex < 0 || queueIndex >= queue.count)
            return
        const t = queue.get(queueIndex)
        if (!t || !t.url)
            return
        if (catalog.isBlocked(t.url)) {
            root.toast(qsTr("Pista bloqueada: se omite"), "", 2200)
            if (root._blockedSkips >= queue.count)
                return
            root._blockedSkips++
            root.next(true)
            return
        }
        root._blockedSkips = 0
        root.noteListened()
        currentTitle = t.title
        const rawArtist = String(t.artist || "")
        currentArtist = root.looksLikePlayCount(rawArtist) ? "" : root.cleanArtist(rawArtist)
        // No artist in the list (or it carried the play count): it is
        // looked up while the song starts.
        if (currentArtist === "" && typeof catalog !== "undefined")
            catalog.resolveTrackArtist(t.url, t.title)
        currentThumb = root.preferCover(t.thumb, t.url)
        root.currentVideoId = videoIdOf(t.url)
        root.currentSetId = t.setId || ""
        root.currentLiked = catalog.likedReady
                            ? catalog.isLiked(root.currentVideoId)
                            : t.liked === true
        root.lyricsKey = ""
        // Load NOW. The old 180 ms debounce dropped every load when the
        // user skipped faster than that: the title changed but the audio
        // stayed on the previous song and further taps did nothing until
        // the timer finally fired. enqueueResolve() and beginChain() already
        // dedupe, so an immediate load costs nothing extra.
        root.applyTrack(t)
    }

    // Pre-resolves up to `n` tracks from `from` in the queue (in series,
    // the Player enqueues them; here only the valid URLs are pre-resolved).
    // It is fired when each track starts, to have the stream already
    // resolved when moving on.
    function prefetchAhead(from, n) {
        // The prefetch count is an explicit setting. On metered data the
        // default is low, but if the user raises it we honour it.
        if (!n || from < 0 || from >= queue.count)
            return
        prefetchStreamsAhead(from, n)
        // The lyrics providers (4 per track) are fetched on the UI thread:
        // warming the upcoming songs fired 16 network requests on every
        // change. Worse, several candidates of the SAME song accumulated
        // and pickWorded() chose the one with fewer lines, dropping
        // verses. The current track fetches its own lyrics once.
        return
        for (let i = from + 1; i <= from + n && i < queue.count; i++) {
            const t = queue.get(i)
            // Warm the lyrics cache too: when the track starts, the
            // providers have already answered and the widget shows
            // the right lines from the first second.
            if (t && typeof lyricsNext !== "undefined"
                    && t.title && Number(t.duration) > 0)
                lyricsNext.fetch(String(t.artist || ""), String(t.title),
                                 Number(t.duration), videoIdOf(t.url))
        }
    }

    // Pre-resolves the first `n` tracks of a freshly shown list (open
    // list or search results). That way a click on any of the first rows
    // already finds the stream resolved and sounds instantly.
    function prefetchHead(list, n) {
        if (!list || !list.length)
            return
        n = n || 4
        const total = Math.min(n, list.length)
        for (let i = 0; i < total; i++) {
            const t = list[i]
            if (t && t.url)
                player.prefetch(t.url)
        }
    }

    // Applies the chosen prefetch count to the queue that is playing now.
    // Called when the setting changes and on startup. It drops the old
    // background queue and fills it again up to the new number: lowering
    // the value keeps what is already resolved (player.prefetch dedupes)
    // and simply stops queuing more; raising it starts the extra ones.
    // Several +/- taps in a row write the setting once, after the last one.
    // QSettings::sync() on every tap is what made the chip feel sticky.
    Timer {
        id: prefetchSaveTimer
        interval: 300
        onTriggered: root.cfgSet("prefetchCount", root.prefetchCount)
    }
    function queuePrefetchSave() {
        prefetchSaveTimer.restart()
    }

    function applyPrefetchCount() {
        if (queueIndex < 0 || queueIndex >= queue.count)
            return
        // Only streams here. The lyrics prefetch fires network requests to
        // four providers per track and was running on every chip tap: that
        // was the lag, not the yt-dlp queue. Lyrics warm up on track change.
        Qt.callLater(function () {
            player.clearPrefetch()
            prefetchStreamsAhead(queueIndex, root.prefetchCount)
        })
    }

    // Stream-only version used when the setting changes.
    function prefetchStreamsAhead(from, n) {
        if (!n || from < 0 || from >= queue.count)
            return
        for (let i = from + 1; i <= from + n && i < queue.count; i++) {
            const t = queue.get(i)
            if (t && t.url)
                player.prefetch(t.url)
        }
    }

    // Short fade before changing track. There is no second player here
    // (Android has only one MediaPlayer), so it is not a real crossfade:
    // it just avoids the hard cut at the change. The volume comes back
    // right after the new song is loaded.
    property real _fadeBase: 70
    property int _fadeStep: 0
    property var _fadeAction: null
    Timer {
        id: fadeTimer
        interval: 45
        repeat: true
        onTriggered: {
            root._fadeStep++
            player.volume = root._fadeBase
                            * (1 - root._fadeStep / 4)
            if (root._fadeStep >= 4) {
                stop()
                const fn = root._fadeAction
                root._fadeAction = null
                if (fn)
                    fn()
                player.volume = root._fadeBase
            }
        }
    }
    function cancelFade() {
        if (fadeTimer.running) {
            fadeTimer.stop()
            player.volume = root._fadeBase
        }
        root._fadeAction = null
    }
    function switchTrack(fn) {
        if (!fn)
            return
        if (!player.playing || fadeTimer.running || player.volume <= 1) {
            fn()
            return
        }
        root._fadeBase = player.volume
        root._fadeStep = 0
        root._fadeAction = fn
        fadeTimer.start()
    }

    function next(immediate) {
        // At the end of a track the engine is already stopping. Fading here
        // left the queue frozen at 0:00 when the timer fired after the new
        // load, so the change is direct in that case.
        if (immediate)
            cancelFade()
        // Leftover case: the shuffle is on but the queue is not shuffled
        // yet. In normal conditions the queue IS the shuffled order and
        // it just walks linearly (that is what the queue view shows).
        if (shuffle && !queueShuffled && queue.count > 1) {
            reshuffleQueue()
        }
        if (queueIndex + 1 < queue.count) {
            queueIndex++
            startCurrent()
            return
        }
        // End of the queue with the LIST on repeat: it goes back to the
        // first track without asking for autoplay (the music returns on
        // its own).
        if (root.repeatMode === 1 && queue.count > 0) {
            queueIndex = 0
            startCurrent()
            return
        }
        // Al terminar la cola, el modo elegido en Ajustes decide: parar,
        // volver al inicio o seguir con la radio.
        if (root.queueEndMode === 0) {
            // Just pause: the title and metadata stay on screen.
            if (player.playing)
                player.playPause()
            return
        }
        if (root.queueEndMode === 1 && queue.count > 0) {
            root.queueIndex = 0
            root.startCurrent()
            return
        }
        // End of the queue. With the autoplay on it does not stop: YouTube
        // Music is asked to continue from the last track (it arrives in
        // ~1.4 s with prefetchRadio). While it arrives, the last song
        // stays on screen; the radioWaitTimer silences it if the network
        // does not answer.
        const inRange = queueIndex >= 0 && queueIndex < queue.count
        const vid = (root.autoplayEnabled && queue.count > 0 && inRange)
                    ? videoIdOf(queue.get(queueIndex).url) : ""
        if (vid && typeof catalog.prefetchRadio === "function") {
            root.autoplayRadioPending = true
            root.autoplayRadioSeed = vid
            const seedRow = queue.get(queueIndex)
            root.radioSeedTitle = String(seedRow ? seedRow.title : currentTitle || "")
            root.radioSeedArtist = String(seedRow ? seedRow.artist : currentArtist || "")
            root.radioResumePending = true
            radioWaitTimer.restart()
            catalog.prefetchRadio(vid, currentTitle)
            return
        }
        root.stopAndClear()
    }

    // Silence and clean up when the queue runs out without autoplay: it
    // stops the engine, the caption, the lyrics and the external
    // routers. The queue is kept (going back with "prev" still has a
    // way in).
    function stopAndClear() {
        player.stopPlayback()
        currentTitle = ""
        currentArtist = ""
        currentThumb = ""
        // The videoId too: otherwise the cinema mode would keep asking
        // for the sharp artwork of the previous video and show the wrong
        // cover.
        root.currentVideoId = ""
        root.lyricsKey = ""
        root.metaKey = ""
        root.scrobbleTitle = ""
        root.scrobblePlayPos = 0
        lyrics.clear()
        discord.clear()
        mpris.updatePlayback(false, 0, true)
    }

    function prev() {
        if (player.position > 4) {
            player.seek(0)
            return
        }
        if (queueIndex > 0) {
            queueIndex--
            startCurrent()
        } else {
            player.seek(0)
        }
    }

    // Dead video replacement: it starts the search for another version
    // of the SAME song (the original video is deleted or blocked). It
    // returns true if the replacement has to be waited for; the result
    // takes care of the row in onAlternateResolved. The `swapTriedKey`
    // mark is the "artist|title", so the same song only tries the
    // replacement once: if the replacement video fails too, it moves on
    // (it does not loop).
    property string swapTriedKey: ""
    function trySwap() {
        if (!root.currentTitle)
            return false
        const key = root.currentArtist + "|" + root.currentTitle
        if (root.swapTriedKey === key)
            return false
        const idx = root.queueIndex
        const row = idx >= 0 && idx < queue.count ? queue.get(idx) : null
        const vid = row ? root.videoIdOf(String(row.url || "")) : ""
        if (!vid)
            return false
        root.swapTriedKey = key
        root.swapVideoId = vid
        console.warn(qsTr("[queue] vídeo no disponible, buscando otra versión:"), vid)
        catalog.resolveAlternate(root.currentArtist, root.currentTitle, vid,
                                 player.duration)
        swapWaitTimer.restart()
        return true
    }

    // Replacement valve: if the search does not answer in 12 s (no YTM
    // session, cut network...), it moves on to the next track.
    Timer {
        id: swapWaitTimer
        interval: 12000
        onTriggered: root.swapGiveUp()
    }

    // The replacement did not arrive (or there was none): notice and next
    // track.
    function swapGiveUp() {
        if (root.swapVideoId.length === 0)
            return
        root.swapVideoId = ""
        swapWaitTimer.stop()
        toast(qsTr("«%1» no está disponible; avanzando").arg(root.currentTitle))
        root.next()
    }

    Connections {
        target: player
        function onEndOfFile(ok) {
            if (!ok) {
                // Failed track (after the engine's two retries): before
                // moving on, another version of the same song is looked
                // up, in case the original video no longer exists.
                if (root.trySwap())
                    return
                console.warn("[queue] pista fallida, avanzando")
                if (root.currentTitle.length > 0)
                    root.toast(qsTr("No se pudo reproducir «%1»").arg(root.currentTitle))
                root.next(true)
                return
            }
            // Repeat ONLY the song: the same track starts again.
            if (root.repeatMode === 2 && root.currentTitle.length > 0) {
                root.cancelFade()
                root.startCurrent()
                return
            }
            // Skip tracks without lyrics at end of file (not on manual
            // next). The current track missing lyrics is the trigger; the
            // forward search only picks a track whose lyrics are already
            // cached, so the next song shows them right away.
            if (root.skipNoLyrics && !lyrics.hasLyrics
                    && typeof lyrics.isCached === "function") {
                for (let i = root.queueIndex + 1; i < queue.count; ++i) {
                    const row = queue.get(i)
                    if (!row || !row.url)
                        continue
                    if (!lyrics.isCached(String(row.url)))
                        continue
                    root.queueIndex = i
                    root.startCurrent()
                    return
                }
            }
            root.next(true)
        }
        function onEngineStatusChanged() {
            if (player.engineStatus && player.engineStatus !== "ready"
                    && player.engineStatus !== "starting") {
                root.toast(qsTr("Motor de audio: %1").arg(player.engineStatus))
            }
        }
        // The volume changes often (slider/keys): it is saved with a
        // debounce.
        function onVolumeChanged() { sessionSaveTimer.restart() }
        // mpv ready: applies the volume recovered from the last session.
        function onReadyChanged() { if (player.ready) root.applyPendingVolume() }
    }

    // Session write with debounce (for the continuous volume).
    Timer {
        id: sessionSaveTimer
        interval: 700
        onTriggered: root.saveSession()
    }

    // Autoplay valve: if, when the queue runs out, the YouTube Music
    // continuation does not arrive in 12 s (cut network, blocked
    // extractor), it silences instead of leaving the interface waiting
    // for nothing.
    Timer {
        id: radioWaitTimer
        interval: 12000
        repeat: false
        onTriggered: {
            if (!root.autoplayRadioPending)
                return
            root.autoplayRadioPending = false
            root.autoplayRadioSeed = ""
            root.radioResumePending = false
            root.stopAndClear()
        }
    }

    // Retry of the radio asked by hand (track menu): every second it is
    // fired again until the catalogue is free or the attempts run out
    // (see tryManualRadio).
    Timer {
        id: manualRadioTimer
        interval: 1000
        repeat: true
        running: false
        onTriggered: root.tryManualRadio()
    }

    // Periodic beat for the progress in Discord/MPRIS. On the phone the
    // notification clock is corrected by C++ once a second, so this beat
    // (discord, MPRIS, JSON file, lyrics lookup) would be pure overhead.
    Timer {
        interval: 1000
        repeat: true
        running: player.playing && Qt.platform.os !== "android"
        onTriggered: root.updateNowPlaying()
    }

    // Commands coming from the system media centre (MPRIS2).
    Connections {
        target: mpris
        function onPlayRequested() { root.requestPlay() }
        function onPauseRequested() { if (player.playing) player.playPause() }
        function onPlayPauseRequested() { root.togglePlay() }
        function onNextRequested() { root.next() }
        function onPreviousRequested() { root.prev() }
        function onStopRequested() { player.stopPlayback() }
        function onSeekRequested(seconds) { player.seek(seconds) }
        function onSetPositionRequested(seconds) { player.seek(seconds) }
        function onVolumeRequested(v) { player.setVolume(Math.round(v * 100)) }
        function onOpenUriRequested(uri) {
            root.playTracks([ { title: "", artist: "", url: uri, duration: 0, source: "" } ], 0)
        }
        function onQuitRequested() { Qt.quit() }
    }

    // The session of YouTube Music can be imported from the file that was
    // exported in the other device.
    property string sessionPath: (downloads.folder || "") + "/lotus-tune-sesion.json"
    property bool sessionExported: false
    FileDialog {
        id: libraryDialog
        title: qsTr("Importar la biblioteca de Lotus Tune")
        nameFilters: [qsTr("Biblioteca de LotusTune (*.json)")]
        onAccepted: {
            if (catalog.importLibrary(selectedFile.toString().replace("file://", "")))
                root.toast(qsTr("Biblioteca importada"))
            else
                root.toast(qsTr("No se pudo importar la biblioteca"))
        }
    }
    FileDialog {
        id: settingsDialog
        title: qsTr("Importar los ajustes de Lotus Tune")
        nameFilters: [qsTr("Ajustes (*.json)")]
        onAccepted: {
            const p = selectedFile.toString().replace("file://", "")
            root.toast(appcfg.importSettingsFile(p)
                       ? qsTr("Ajustes importados; reinicia la app")
                       : qsTr("No se pudo importar los ajustes"))
        }
    }
    FileDialog {
        id: lyricsDialog
        title: qsTr("Importar una letra (LRC)")
        nameFilters: [qsTr("Letra LRC (*.lrc)"), qsTr("Todos los archivos (*)")]
        onAccepted: {
            const p = selectedFile.toString().replace("file://", "")
            root.toast(lyrics.importLrc(p)
                       ? qsTr("Letra importada")
                       : qsTr("No se pudo importar la letra"))
        }
    }
    FileDialog {
        id: sessionDialog
        title: qsTr("Importar la sesión de YouTube Music")
        nameFilters: [qsTr("Sesión de LotusTune (*.json)")]
        onAccepted: {
            if (catalog.importSession(selectedFile.toString().replace("file://", "")))
                root.toast(qsTr("Sesión importada"))
            else
                root.toast(qsTr("No se pudo importar la sesión"))
        }
    }
    FileDialog {
        id: queueDialog
        title: qsTr("Importar la cola de reproducción")
        nameFilters: [qsTr("Cola de LotusTune (*.json)")]
        onAccepted: {
            const p = selectedFile.toString().replace("file://", "")
            const raw = appcfg.readQueueFile(p)
            let ok = false
            try {
                const o = JSON.parse(raw)
                const arr = Array.isArray(o.tracks) ? o.tracks : []
                const idx = Number(o.index)
                if (arr.length > 0 && idx >= 0 && idx < arr.length) {
                    // playTracks shuffles when shuffle is on: keep the saved order.
                    const wasShuffled = root.shuffle
                    root.shuffle = false
                    root.playTracks(arr, idx)
                    root.shuffle = wasShuffled
                    ok = true
                }
            } catch (e) { ok = false }
            root.toast(ok ? qsTr("Cola importada")
                          : qsTr("No se pudo importar la cola"))
        }
    }

    // The new versions of the app are looked up in the repository when it
    // starts (and when the user asks for it in the settings).
    Timer {
        id: updateTimer
        interval: 4000
        onTriggered: {
            if (typeof updates === "undefined")
                return
            updates.check()
        }
    }
    // A new version: told once per version, in the notice of the bottom
    // (no question). Tapping it starts the update of this device: the .apk
    // of the release on a phone, the installer on Linux, the download that
    // replaces the files on Windows. The version is kept in the config, so
    // the notice does not come back on every start and the settings page
    // stays as the place to look for it later.
    function offerUpdate(v) {
        if (typeof updates === "undefined")
            return
        const latest = String(v || updates.latestVersion || "")
        if (!latest)
            return
        if (!v && !updates.available)
            return
        if (cfgGet("updateNotified") === latest)
            return
        cfgSet("updateNotified", latest)
        root.toast(Theme.touch
                   ? qsTr("Hay una versión nueva: %1. Toca aquí para descargarla.").arg(latest)
                   : qsTr("Hay una versión nueva: %1. Toca aquí para actualizarla.").arg(latest),
                   function() { updates.openDownload() }, 9000)
    }
    Connections {
        target: typeof updates !== "undefined" ? updates : null
        function onChanged() { root.offerUpdate() }
    }

    // ---- whats new after an update --------------------------------------
    // The notes of the build that is installed, shown the first time the app
    // opens after updating. Written for whoever just updated: what they get,
    // not how it is built. It goes in the build (and not only in the release
    // on the web) because the app has to be able to say it with no network,
    // the moment the new version is opened.
    property bool whatsNewOpen: false
    readonly property string whatsNewVersion: Qt.application.version
    // Only the notes of the platform that is running: a phone does not care
    // about the installer of the desktop, and the reverse. Both lists are
    // per version and are replaced when the version goes up.
    // The release body is preferred: it is written once, for every platform,
    // and this file no longer has to be edited on each release. The text
    // below stays as the offline fallback (the dialog can open before the
    // update check answers, or with no network at all).
    // GitHub writes "## Section" and "- bullet". Qt's Markdown understands
    // bold and asterisks, so translate the two before showing the notes.
    function normalizeNotes(s) {
        return String(s || "").replace(/\r\n?/g, "\n").trim()
    }

    // A release body may carry one block per language, marked with
    // <!-- lang:es --> ... <!-- lang:en --> ... Pick the app's language,
    // then Spanish, then the first available block.
    function notesForLanguage(s, language) {
        const text = root.normalizeNotes(s)
        const parts = text.split(/(<!--\s*lang:([a-zA-Z-]+)\s*-->)/i)
        if (parts.length < 4)
            return text
        const byCode = {}
        for (let i = 1; i + 2 < parts.length; i += 3)
            byCode[parts[i + 1].toLowerCase().split("-")[0]] = parts[i + 2].trim()
        const code = String(language || "es").toLowerCase().split("-")[0]
        return byCode[code] || byCode["es"] || Object.values(byCode)[0] || text
    }

    // Headings become section titles, bullets become individual changes.
    // The dialog shows "title + change" instead of a flat wall of Markdown.
    function parseNotes(s, language) {
        const text = root.notesForLanguage(s, language)
        const sections = []
        let section = null
        for (const raw of text.split("\n")) {
            const line = raw.trim()
            if (!line)
                continue
            if (/^Descargas:/i.test(line))
                break
            const heading = line.match(/^#{1,4}\s+(.*)$/)
            if (heading) {
                section = { title: heading[1].replace(/\*\*/g, "").trim(), items: [] }
                sections.push(section)
                continue
            }
            const item = line.replace(/^[-*]\s+/, "").replace(/^•\s+/, "").trim()
            if (!item)
                continue
            if (!section) {
                section = { title: "", items: [] }
                sections.push(section)
            }
            section.items.push(item)
        }
        return sections
    }

    // Notes of the installed build, written once here so the dialog works
    // offline and in the language chosen in Ajustes. Every string is qsTr():
    // lupdate picks them up and lrelease embeds them with the other texts.
    function notes2_1_9() {
        return [
            { title: qsTr("Interfaz"), items: [
                qsTr("Nueva apariencia Lotus, seleccionable en Ajustes. La clásica sigue siendo la que viene por defecto."),
                qsTr("Temas de color, modo compacto, vistas de Inicio y orden de las páginas de navegación."),
                qsTr("Animaciones en botones, tarjetas, letra y menús, con respeto al movimiento reducido del sistema."),
                qsTr("Barra del reproductor rediseñada, panel lateral flotante y cola con resumen y mezcla."),
                qsTr("Atajos configurables y botones de control nuevos en la barra y en la pantalla de letras.")
            ] },
            { title: qsTr("Letras"), items: [
                qsTr("Más correcciones de palabras pegadas y de letras duplicadas."),
                qsTr("Instrumentales con barrido, traducción al copiar y exportación e importación en LRC."),
                qsTr("Más fuentes encontradas al buscar letras y edición de la línea activa.")
            ] },
            { title: qsTr("Reproducción y datos"), items: [
                qsTr("Temporizador de sueño, scrobble a Last.fm y archivo now-playing.json para barras de escritorio."),
                qsTr("Perfiles de audio en escritorio, opciones al terminar la cola y saltar canciones sin letra."),
                qsTr("Exportación e importación de ajustes, historial y cola; borrado de cachés por canción, artista y lista."),
                qsTr("Búsqueda global, ordenación de listas, filtros por fuente y vistas de artistas y géneros.")
            ] },
            { title: qsTr("Correcciones"), items: [
                qsTr("Los botones de estilo de interfaz y color de acento de Ajustes vuelven a responder."),
                qsTr("La cola deja de mostrar 0:00 en las pistas al reordenar la lista."),
                qsTr("La cabecera de las listas propias dice «Mi cuenta · YouTube Music» en vez del artista de la primera canción."),
                qsTr("Se quita el velo oscuro que cubría la cabecera y el fondo de las listas abiertas."),
                qsTr("El control de volumen aparece también en ventanas estrechas de escritorio."),
                qsTr("La barra de progreso avanza de forma continua en escritorio."),
                qsTr("En el teléfono, la interfaz es más compacta: reproductor de una sola fila, filtros más bajos y sin botón de reproducción duplicado."),
                qsTr("La barra inferior no se sale del ancho de la pantalla y las listas se muestran en tres columnas."),
                qsTr("Las descargas reintentan la resolución con un cliente de YouTube distinto cuando falla el primero."),
                qsTr("Los vídeos con bloqueo por edad explican que hay que confirmar la edad en YouTube, en vez de dar un error genérico."),
                qsTr("La interfaz se actualiza sola al iniciar sesión, sin necesidad de reabrir la app.")
            ] },
            { title: qsTr("Correcciones (build actual)"), items: [
                qsTr("El artista y el título se muestran limpios en la barra, el widget y la pantalla de letras."),
                qsTr("La pantalla de letras sale del modo presentación con Escape, con el gesto de atrás o tocando el fondo."),
                qsTr("En el teléfono, los controles de una lista dejan de superponerse y el botón de cola vuelve a funcionar."),
                qsTr("Rendimiento y fluidez mejorados en listas largas y en Android.")
            ] }
        ]
    }

    // Notes from GitHub for versions we did not embed here. Kept as Markdown
    // text; parseNotes() turns it into the same title/change structure.
    readonly property string whatsNewSource: (typeof updates !== "undefined"
            && String(updates.notes || "").trim().length > 0)
        ? updates.notes
        : (root.isPhone ? [
            qsTr("Correcciones"),
            qsTr("• Las carátulas, la búsqueda y la comprobación de actualizaciones dejan de esperar para siempre si una página no responde."),
            "",
            qsTr("Audio"),
            qsTr("• Se ha corregido el fallo que hacía que algunas canciones empezaran con chasquidos y petardeos."),
            "",
            qsTr("Artistas"),
            qsTr("• Cuando una canción tiene varios artistas, al pulsar el nombre sale la lista y cada uno se abre por separado."),
            qsTr("• Las canciones de un artista ya no aparecen con el número de reproducciones en lugar del nombre."),
            qsTr("• Las radios del inicio ya no llevan el número de reproducciones en el nombre."),
            "",
            qsTr("Sesión"),
            qsTr("• Si la sesión de YouTube deja de ser válida, la app lo dice y ofrece volver a iniciar sesión."),
            "",
            qsTr("Letras"),
            qsTr("• Las letras se guardan al buscarlas y no se vuelven a pedir cada vez."),
            qsTr("• Ajustes > Letras tiene un catálogo más de letras por palabra y la opción de traducirlas."),
            "",
            qsTr("Ajustes"),
            qsTr("• Pestañas reales por sección, con Cuentas primero."),
            qsTr("• Se pueden importar playlists públicas de Spotify desde Cuentas o desde Biblioteca."),
            qsTr("• El acento es el morado del logo y el idioma se elige en un desplegable.")
        ].join("\n") : [
            qsTr("Artistas"),
            qsTr("• Con varios artistas en una canción, el nombre abre la lista de los encontrados y cada uno se abre por separado."),
            qsTr("• En la página de un artista, sus canciones ya no llevan el número de reproducciones como nombre."),
            qsTr("• Las radios del inicio ya no llevan el número de reproducciones en el nombre."),
            qsTr("• Las letras se guardan al buscarlas y no se vuelven a pedir cada vez."),
            qsTr("• Ajustes > Letras tiene un catálogo más de letras por palabra y la opción de traducirlas."),
            qsTr("• Las letras se sincronizan al abrir la pantalla completa, sin esperar a la siguiente línea."),
            qsTr("• Los sonidos de la interfaz funcionan en el teléfono, el aleatorio se ve activo y hay cinco idiomas."),
            qsTr("• Pestañas reales en Ajustes, con Cuentas primero, e importación de playlists de Spotify desde Biblioteca."),
            qsTr("• El acento es el morado del logo y el arranque es más ligero."),
            "",
            qsTr("Buscador"),
            qsTr("• Las listas de otra gente salen en su propia fila y se abren tal cual, sin guardarlas antes."),
            "",
            qsTr("Windows"),
            qsTr("• La descarga es un instalador normal, con sus accesos directos y su desinstalador, y ya no abre una ventana de consola detrás del reproductor.")
        ].join("\n"))

    function notes2_2_0() {
        return [
            { title: qsTr("Novedades"), items: [
                qsTr("«Qué hay de nuevo» muestra el título y cada cambio por separado, en el idioma de la app y también en el teléfono y en Linux."),
                qsTr("El reproductor y el inicio de sesión funcionan en Windows sin instalar Python, yt-dlp ni un motor JavaScript aparte.")
            ] },
            { title: qsTr("Correcciones"), items: [
                qsTr("La barra de progreso vuelve a rellenarse siguiendo al punto en Windows."),
                qsTr("YouTube Music usa la sesión de tu navegador y las listas cargan con los acentos correctos en Windows."),
                qsTr("Las notas de la versión conservan los saltos de línea y ya no salen como un párrafo plano.")
            ] }
        ]
    }

    function notes2_2_1() {
        return [
            { title: qsTr("Correcciones"), items: [
                qsTr("Las carátulas en WebP cargan en Windows, Linux y Android."),
                qsTr("Las canciones nuevas se resuelven con yt-dlp y suenan sin depender de la caché."),
                qsTr("Las descargas guardan el audio Opus/WebM directamente, sin necesitar ffmpeg."),
                qsTr("Discord Rich Presence conecta en Windows mediante canalizaciones con nombre."),
                qsTr("Los ajustes y el idioma se conservan al reiniciar; el diálogo de novedades sale traducido y sin texto plano."),
                qsTr("El actualizador de Windows elige solo el paquete zip, y el login usa la sesión del navegador del usuario.")
            ] }
        ]
    }

    function notes2_2_2() {
        return [
            { title: qsTr("Rendimiento"), items: [
                qsTr("La primera canción empieza a resolverse al abrir la app, antes de pulsar play."),
                qsTr("Se cancelan las descargas de listas que ya no vas a escuchar."),
                qsTr("Se resolvían hasta nueve audios por adelantado; ahora son dos como mucho.")
            ] }
        ]
    }

    function notes2_2_3() {
        return [
            { title: qsTr("Rendimiento"), items: [
                qsTr("El cambio de canción se agrupa en una sola carga: al saltar varias veces seguidas sólo se resuelve y se busca letra para la pista final."),
                qsTr("El fondo animado (el difuminado de la carátula) se calcula ahora en un hilo de trabajo: de 89 ms por fotograma a 15-17 ms estables."),
                qsTr("El cambio de canción suena en cuanto se resuelve el stream: el audio arranca directamente mientras la copia local se descarga en segundo plano."),
                qsTr("El gesto de deslizar en la barra funciona por fin en el teléfono, con retorno inmediato a su sitio."),
                qsTr("Los botones de la barra responden al dedo con el mismo feedback visual que al ratón."),
                qsTr("Se eliminó una prueba automática que retrasaba el arranque unos tres segundos."),
                qsTr("La precarga de letras ya no se hace por adelantado: lanzaba dieciséis peticiones de red en cada cambio."),
                qsTr("La precarga de streams se ajusta al instante de 1 a 10 desde Ajustes > Reproducción.")
            ] },
            { title: qsTr("Correcciones"), items: [
                qsTr("Se reproduce una canción aunque venga de un videoclip con otro título: las respuestas tardías ya no sustituyen al audio elegido."),
                qsTr("Una URL rechazada por YouTube (loading failed) se reintenta una vez con resolución nueva antes de pasar de canción."),
                qsTr("Las letras dejaron de acumular candidatos de varias fuentes que recortaban versos."),
                qsTr("Se corrige la capitalización extraña de proveedores (.iMMerse, soUL) usando la letra limpia."),
                qsTr("Se reconstruyen palabras pegadas y espacios perdidos antes de mostrar la letra."),
                qsTr("La letra se alinea con la duración real del audio: un videoclip de 229 s ya no usa tiempos de 163 s."),
                qsTr("El desfase calculado se guarda en caché y se reutiliza en sesiones posteriores."),
                qsTr("Las canciones sin letra se reintentan una vez y el marcador caduca a las doce horas."),
                qsTr("Los favoritos sólo se marcan si el voto puede enviarse a YouTube Music."),
                qsTr("La barra y la letra dejan de avanzar cuando todavía no hay audio, y no retroceden después."),
                qsTr("Artistas con «y» o «,» se comparan por palabras; los acentos se normalizan."),
                qsTr("La duración pasada al buscador de letras es la de la cola cuando el motor arrastra la anterior."),
                qsTr("Corregido el error ReferenceError: artistList is not defined en la búsqueda.")
            ] },
            { title: qsTr("Interfaz"), items: [
                qsTr("Cerrar el modo cine con la cola abierta ya no deja la pantalla bloqueada."),
                qsTr("El aviso «Cargando la lista…» desaparece al cambiar de página."),
                qsTr("Los atajos de teclado y los textos con «Ctrl+», «Escape» o «Windows» no se muestran en el teléfono."),
                qsTr("Se puede volver a ver «Qué hay de nuevo» desde Ajustes > Personalizar ajustes."),
                qsTr("Ajustada la aceleración por hardware en Android para evitar cierres del proceso gráfico en Redmi/MIUI.")
            ] }
        ]
    }

    function notes2_3_0() {
        return [
            { title: qsTr("Novedades"), items: [
                qsTr("Operaciones en bloque con listas: copiar una lista completa conservando la original, fusionar listas y añadir muchas pistas a la vez."),
                qsTr("Hasta 200 pistas por operación, enviadas en lotes de 100 en una sola llamada al asistente."),
                qsTr("La precarga se ajusta al instante desde Ajustes > Reproducción (1 a 10)."),
                qsTr("Se puede volver a ver «Qué hay de nuevo» desde Ajustes > Personalizar ajustes.")
            ] },
            { title: qsTr("Rendimiento"), items: [
                qsTr("El cambio de canción se agrupa en una sola carga: al saltar rápido sólo se carga la pista final."),
                qsTr("El fondo difuminado se calcula en otro hilo: de 89 ms por fotograma a 15-17 ms."),
                qsTr("El audio arranca en cuanto se resuelve el stream, sin esperar a la copia local."),
                qsTr("El deslizamiento en la barra funciona en el móvil, con retorno inmediato."),
                qsTr('Los botones de la barra responden al dedo con el mismo feedback que al ratón.'),
                qsTr("Se eliminó una prueba automática que retrasaba el arranque tres segundos."),
                qsTr("La precarga de letras ya no lanza dieciséis peticiones de red en cada cambio."),
                qsTr("clearPrefetch() cancela las descargas de listas que ya no vas a escuchar.")
            ] },
            { title: qsTr("Correcciones"), items: [
                qsTr("Se reproduce una canción aunque venga de un videoclip con otro título."),
                qsTr("Una URL rechazada por YouTube se reintenta una vez con resolución nueva."),
                qsTr("Las letras dejaron de acumular fuentes que recortaban versos."),
                qsTr("Se corrige la capitalización rara (.iMMerse, soUL) y las palabras pegadas."),
                qsTr("La letra se alinea con la duración real del audio y guarda el desfase en caché."),
                qsTr("Las canciones sin letra se reintentan una vez y el marcador caduca en 12 horas."),
                qsTr("Los favoritos sólo se marcan si el voto llega a YouTube Music."),
                qsTr("La barra y la letra no avanzan cuando todavía no hay audio."),
                qsTr("Los artistas con «y» o «,» se comparan por palabras y se normalizan los acentos."),
                qsTr("Corregido el error ReferenceError: artistList is not defined en la búsqueda.")
            ] },
            { title: qsTr("Interfaz"), items: [
                qsTr("Cerrar el modo cine con la cola abierta ya no deja la pantalla bloqueada."),
                qsTr("El aviso «Cargando la lista…» desaparece al cambiar de página."),
                qsTr("Los atajos de teclado y los textos de Windows no se muestran en el teléfono."),
                qsTr("Ajustada la aceleración por hardware en Android para evitar cierres en Redmi/MIUI.")
            ] }
        ]
    }

    function notes2_3_3() {
        return [
            { title: qsTr("Cambio de canción"), items: [
                qsTr("El nombre y la carátula aparecen en el mismo instante del toque, antes de que cargue el audio."),
                qsTr("Saltar rápido ya no pierde canciones por un temporizador de 180 milisegundos."),
                qsTr("La letra, el historial y la precarga se reparten en pasos posteriores, lejos del toque."),
                qsTr("Las escrituras de disco van 700 milisegundos después."),
                qsTr("En el cine la letra ya no se desvanece al cambiar de tema.")
            ] },
            { title: qsTr("Letras y artistas"), items: [
                qsTr("Se separan inaway, imaway e imnaway, entre otras palabras pegadas."),
                qsTr("La traducción se alinea con la altura real de la línea cantada."),
                qsTr("Cada artista de una colaboración se abre por separado desde cualquier pantalla."),
                qsTr("El tiempo escuchado se conserva al volver a reproducir una canción.")
            ] },
            { title: qsTr("Más escuchado e invitado"), items: [
                qsTr("Más escuchado tiene su propia radio compacta, fuera de Recomendado."),
                qsTr("Se puede buscar, reproducir, abrir radios y ver artistas sin iniciar sesión."),
                qsTr("Me gusta se oculta cuando no hay cuenta, con una etiqueta discreta.")
            ] },
            (root.isPhone
             ? { title: qsTr("Android"), items: [
                 qsTr("Se eliminan los widgets de inicio; queda la notificación con seis acciones."),
                 qsTr("La notificación indica si el aleatorio y el bucle están activados."),
                 qsTr("El arranque baja a 1,3 segundos y la canción se resuelve en menos de un segundo."),
                 qsTr("Discord y MPRIS no se ejecutan en el teléfono.")
             ] }
             : { title: qsTr("Escritorio"), items: [
                 qsTr("La descarga local del stream evita el error loading failed en mpv."),
                 qsTr("Discord y MPRIS siguen activos en el escritorio."),
                 qsTr("El modo invitado funciona sin cuenta de Google.")
             ] })
        ]
    }

    function notes2_3_2() {
        return [
            { title: qsTr("Letras"), items: [
                qsTr("Se separan las palabras pegadas por el proveedor, también en los tiempos de palabra."),
                qsTr("La reparación usa letras Unicode, así que no vuelve a pegar palabras con acento."),
                qsTr("Se limpia el corchete suelto al principio de las líneas."),
                qsTr("Se conservan las frases repetidas más de 2 segundos después de la anterior."),
                qsTr("Los marcadores instrumentales tienen tres puntos con tiempos propios."),
                qsTr("Las palabras de menos de 20 milisegundos se estiran cuando hay hueco.")
            ] },
            { title: qsTr("Sincronía"), items: [
                qsTr("La comprobación palabra a palabra aplica el desplazamiento activo antes de comparar."),
                qsTr("Los ajustes por canción se leen con pasos de 50 milisegundos."),
                qsTr("El reintento de canción sin letra solo se gasta cuando se conoce la duración real.")
            ] },
            { title: qsTr("Títulos"), items: [
                qsTr("Un paréntesis al principio del nombre, como en (D)eath, ya no se elimina como ruido.")
            ] },
            { title: qsTr("Arranque e interfaz"), items: [
                qsTr("El arranque ya no lanza varias resoluciones de radio a la vez."),
                qsTr("La carátula del mini usa la variante pequeña y aparece antes."),
                qsTr("Pulsación larga en pantalla completa para ver opciones de la pista o del artista.")
            ] },
            { title: qsTr("Android"), items: [
                qsTr("Al desconectar los cascos o el Bluetooth la música se pausa y no se reanuda sola."),
                qsTr("La canción ya no salta antes de tiempo cuando la posición se congela."),
                qsTr("Cambiar de pista no borra la precarga de las siguientes.")
            ] }
        ]
    }

    function notes2_3_5() {
        return [
            { title: qsTr("Letras"), items: [
                qsTr("Los proveedores se inician escalonados y no mezclan letras al saltar rapido."),
                qsTr("El ajuste manual del desfase va en pasos de 50 milisegundos, sin saltos.")
            ] },
            { title: qsTr("Sesion"), items: [
                qsTr("Iniciar sesion con una consulta en curso ya no deja las listas vacias."),
                qsTr("Al cerrar sesion, las listas de la cuenta desaparecen al instante.")
            ] },
            { title: qsTr("Reproduccion"), items: [
                qsTr("Pausar antes de abrir otra media no reanuda la musica al volver."),
                qsTr("Abrir una lista ya no frena la interfaz calentando canciones.")
            ] },
            { title: qsTr("Android"), items: [
                qsTr("La notificacion muestra aleatorio, bucle y me gusta en los botones."),
                qsTr("Arranque mas rapido y menos memoria usada.")
            ] }
        ]
    }

    function notes2_3_7() {
        return [
            { title: qsTr("Reproduccion en Windows"), items: [
                qsTr("Las canciones ya no se quedan en Cargando: el resolutor usa el yt-dlp incluido y no opciones que lo bloquean.")
            ] },
            { title: qsTr("Sesion"), items: [
                qsTr("Iniciar sesion aplica las cookies al momento, sin reiniciar.")
            ] },
            { title: qsTr("Me gusta"), items: [
                qsTr("Las listas automaticas ya no se limitan a 100 canciones."),
                qsTr("Importar Me gusta de Spotify muestra progreso y funciona con YourLibrary.json.")
            ] },
            { title: qsTr("Android"), items: [
                qsTr("Pausar manualmente no reanuda la musica al cerrar TikTok u otra app."),
                qsTr("Interfaz mas compacta en Inicio, Libreria y listas.")
            ] }
        ]
    }

    function notes2_3_9() {
        return [
            { title: qsTr("Interfaz"), items: [
                qsTr("El dialogo Novedades muestra los cambios reales de la version, en telefono y escritorio."),
                qsTr("Inicio, Libreria y vista de lista mas compactos en el telefono."),
                qsTr("Estilo Lotus y modo compacto por defecto en el telefono.")
            ] },
            { title: qsTr("Sesion"), items: [
                qsTr("Iniciar sesion aplica las cookies al momento, sin reiniciar."),
                qsTr("Las listas y los Me gusta se cargan solos tras entrar."),
                qsTr("Sin cookies validas se muestra Modo invitado en vez de una sesion falsa.")
            ] },
            { title: qsTr("Me gusta y listas"), items: [
                qsTr("Las listas automaticas ya no se limitan a 100 canciones."),
                qsTr("Importar Me gusta de Spotify funciona con YourLibrary.json y muestra progreso.")
            ] },
            { title: qsTr("Reproduccion"), items: [
                qsTr("Pausar manualmente no reanuda la musica al cerrar otra app."),
                qsTr("Windows usa el yt-dlp incluido y las canciones no se quedan en Cargando.")
            ] },
            { title: qsTr("Rendimiento"), items: [
                qsTr("Windows deja de recargar el tema en bucle al escribir la configuracion.")
            ] }
        ]
    }

    readonly property var whatsNewSections: root.whatsNewVersion === "2.3.10"
        ? root.notes2_3_9()
        : (root.whatsNewVersion === "2.3.9"
        ? root.notes2_3_9()
        : (root.whatsNewVersion === "2.3.8"
        ? root.notes2_3_7()
        : (root.whatsNewVersion === "2.3.7"
        ? root.notes2_3_7()
        : (root.whatsNewVersion === "2.3.6"
        ? root.notes2_3_7()
        : (root.whatsNewVersion === "2.3.5"
        ? root.notes2_3_5()
        : (root.whatsNewVersion === "2.3.3"
        ? root.notes2_3_3()
        : (root.whatsNewVersion === "2.3.2"
        ? root.notes2_3_2()
        : (root.whatsNewVersion === "2.3.0"
        ? root.notes2_3_0()
        : (root.whatsNewVersion === "2.2.3"
        ? root.notes2_2_3()
        : (root.whatsNewVersion === "2.2.2"
        ? root.notes2_2_2()
        : (root.whatsNewVersion === "2.2.1"
        ? root.notes2_2_1()
        : (root.whatsNewVersion === "2.2.0"
            ? root.notes2_2_0()
            : (root.whatsNewVersion === "2.1.9"
                ? root.notes2_1_9()
                : root.parseNotes(root.whatsNewSource, lang.current))))))))))))))

    function closeWhatsNew() {
        if (!root.whatsNewOpen)
            return
        root.whatsNewOpen = false
        // Remembered per version: the notes come back with the next update,
        // and never again for this one.
        if (cfgGet("whatsNewForVersion") !== root.whatsNewVersion)
            cfgSet("whatsNewForVersion", root.whatsNewVersion)
    }

    // ---- toast -----------------------------------------------------------
    property string toastText: ""
    // What a tap on the notice does (the update starts from it).
    property var toastAction: null

    function toast(msg, action, ms) {
        if (!msg)
            return
        toastText = msg
        toastAction = action || null
        toastTimer.interval = ms > 0 ? ms : 4200
        toastTimer.restart()
    }

    Timer {
        id: toastTimer
        interval: 4200
        onTriggered: {
            root.toastText = ""
            root.toastAction = null
        }
    }

    // ---- YouTube Music interaction (like / lists) -------------------
    function toggleLike() {
        if (!root.currentVideoId) {
            root.toast(qsTr("La pista actual no es de YouTube"))
            return
        }
        // catalog.toggleLiked votes and updates the set; the heart (here
        // and in the rows) repaints when likedRevision/onLikedChanged
        // goes up.
        catalog.toggleLiked(root.currentVideoId, root.currentLiked)
    }

    // Opens the list picker for a specific track (+ button of a row or
    // of the bottom bar). Without an argument it uses the current track.
    function openPlaylistPicker(videoId) {
        root.pickerMode = ""
        root.pickerVideoIds = []
        root.pickerVideoId = videoId || root.currentVideoId
        root.playlistPickerOpen = true
    }

    // Bulk: add many video ids to one list, merge a whole list into another
    // or clone a list (original kept). All go through the catalog helpers.
    function openBulkPicker(mode, sourceId, videoIds, limit) {
        root.pickerMode = mode
        root.pickerSourceId = sourceId || ""
        root.pickerVideoIds = videoIds || []
        root.pickerLimit = limit || 200
        root.pickerVideoId = ""
        root.playlistPickerOpen = true
    }

    function bulkPick(playlistId) {
        const id = root.listIdOf(playlistId)
        const mode = root.pickerMode
        root.playlistPickerOpen = false
        if (mode === "merge") {
            if (id === root.pickerSourceId) {
                root.toast(qsTr("La lista de origen y destino son la misma"))
                return
            }
            catalog.mergePlaylists(root.pickerSourceId, id, root.pickerLimit)
        } else if (mode === "many") {
            catalog.addManyToPlaylist(id, root.pickerVideoIds)
        } else {
            catalog.addToPlaylist(id, root.pickerVideoId)
        }
        root.pickerMode = ""
    }

    function addCurrentToPlaylist(playlistId) {
        const vid = root.pickerVideoId || root.currentVideoId
        root.playlistPickerOpen = false
        if (!vid) {
            root.toast(qsTr("La pista actual no es de YouTube"))
            return
        }
        catalog.addToPlaylist(playlistId, vid)
    }

    // Removes a specific track (right click on a row) from the open list.
    function removeTrackFromOpenPlaylist(t) {
        t = t || {}
        const vid = root.videoIdOf(String(t.url || ""))
        const sid = String(t.setId || "")
        if (!catalog.openPlaylistId || !vid || !sid) {
            root.toast(qsTr("Esta pista no se puede quitar de la lista"))
            return
        }
        catalog.removeOpenPlaylistTrack(vid, sid)
    }

    // Removes the current track from the list it was opened with (it
    // needs the setVideoId the playlist entry carries).
    function removeCurrentFromPlaylist(playlistId) {
        root.playlistPickerOpen = false
        if (!root.currentVideoId || !root.currentSetId) {
            root.toast(qsTr("Esta pista no se puede quitar de la lista"))
            return
        }
        catalog.removeFromPlaylist(playlistId, root.currentVideoId,
                                   root.currentSetId)
    }

    // Connection for the result of voting/adding/removing from a list.
    Connections {
        target: catalog
        function onInteractionDone(ok, message) {
            root.toast(message)
        }
        // The "liked" set changed (loaded or after a vote): refreshes the
        // heart of the playing track.
        function onLikedChanged() {
            if (root.currentVideoId) {
                const was = root.currentLiked
                root.currentLiked = catalog.isLiked(root.currentVideoId)
                if (was !== root.currentLiked)
                    root.updateNowPlaying()
            }
        }
        // Metadata of a list (answer to fetchPlaylistInfo): it completes
        // the editor with the real title and privacy.
        function onPlaylistInfoReady(info) {
            if (!root.editorOpen || root.editorCreate)
                return
            if (!info || !info.id || String(info.id) !== root.editorInfoId)
                return
            if (info.title)
                root.editorTitle = String(info.title)
            if (info.privacy)
                root.editorPrivate = (String(info.privacy).toUpperCase() === "PRIVATE")
        }
        // One record of the album download queue is ready: it is handed to
        // yt-dlp as the album's audio list and the next one is asked for.
        function onAlbumPlaylistReady(browseId, playlistId, name, tracks) {
            if (root.albumDlQueue.length === 0
                || String(root.albumDlQueue[0].browseId) !== String(browseId))
                return
            const item = root.albumDlQueue[0]
            // Are all of its tracks already in another record of the batch?
            // A single of a song the album already carries is not
            // downloaded again (it showed up as a separate list with the
            // same song). Albums are never skipped.
            const titles = []
            for (var i = 0; i < (tracks || []).length; i++) {
                const t = String(tracks[i] || "").trim().toLowerCase()
                if (t !== "")
                    titles.push(t)
            }
            let already = item.single === true && titles.length > 0
            for (var j = 0; j < titles.length && already; j++)
                if (!root.albumDlSeen[titles[j]])
                    already = false
            if (already) {
                root.albumDlSkipped++
                root.toast(qsTr("«%1» ya está en un disco: se omite")
                           .arg(String(name || item.title)))
            } else if (String(playlistId) !== "" && typeof downloads !== "undefined") {
                downloads.downloadPlaylist(
                    "https://music.youtube.com/playlist?list=" + playlistId,
                    String(name || item.title || qsTr("Álbum")),
                    item.single === true ? "single" : "album")
                for (var k = 0; k < titles.length; k++)
                    root.albumDlSeen[titles[k]] = true
            }
            root.albumDlDone++
            root.albumDlQueue.shift()
            root.nextAlbumDownload()
        }
        function onAlbumPlaylistFailed(browseId, name) {
            if (root.albumDlQueue.length === 0
                || String(root.albumDlQueue[0].browseId) !== String(browseId))
                return
            root.toast(qsTr("No se pudo preparar «%1»")
                       .arg(String(name || qsTr("el disco"))))
            root.albumDlQueue.shift()
            root.nextAlbumDownload()
        }
        // Answer to the replacement search of a track whose video died:
        // the queue row is replaced with the new video and that same row
        // is played. The user's queue is fixed in place (their local
        // playlist stops failing on that song).
        function onAlternateResolved(key, track) {
            if (!root.swapVideoId || String(key) !== root.swapVideoId)
                return
            swapWaitTimer.stop()
            const idx = root.queueIndex
            let row = idx >= 0 && idx < queue.count ? queue.get(idx) : null
            const t = track || {}
            // The queue changed while searching (the user moved on): the
            // replacement is dropped, replacing that row is pointless
            // now.
            if (row && root.videoIdOf(String(row.url || "")) !== root.swapVideoId)
                row = null
            if (!row || !t.url) {
                root.swapVideoId = ""
                if (row)
                    root.toast(qsTr("«%1» no está disponible").arg(row.title))
                root.next()
                return
            }
            const newVid = root.videoIdOf(String(t.url))
            if (newVid === root.swapVideoId) {
                // The search returned the same broken video: there is
                // nothing left to try; it moves to the next.
                root.swapVideoId = ""
                root.toast(qsTr("«%1» no está disponible").arg(row.title))
                root.next()
                return
            }
            console.warn("[queue] vídeo muerto " + root.swapVideoId
                         + " -> recambio " + newVid)
            queue.set(idx, { title: row.title, artist: row.artist,
                             url: String(t.url),
                             duration: Number(t.duration) > 0 ? t.duration : row.duration,
                             source: row.source, thumb: t.thumb || row.thumb,
                             cover: row.cover, album: row.album,
                             liked: row.liked, setId: row.setId })
            root.swapVideoId = ""
            root.toast(qsTr("Suena otra versión de «%1»").arg(row.title))
            root.startCurrent()
        }
    }

    Connections {
        target: catalog
        function onChanged() {
            if (catalog.error) {
                // A failed opening: nothing to open or play afterwards.
                root.listLoading = false
                root.pendingPlay = false
                // A backend failure leaves without effect the
                // radio/autoplay that was on its way: there is no need
                // to wait for it any more.
                if (root.autoplayRadioPending) {
                    root.autoplayRadioPending = false
                    root.autoplayRadioSeed = ""
                    if (root.radioResumePending) {
                        root.radioResumePending = false
                        root.stopAndClear()
                    }
                }
                root.toast(catalog.error)
                catalog.dismissError()
            }
        }
        function onTracksReady(tracks, title) {
            if (root.pendingLyricsClearUrl) {
                const want = root.pendingLyricsClearUrl
                root.pendingLyricsClearUrl = ""
                if (String(catalog.openListUrl || "") === want
                        && typeof lyrics.clearCacheForUrls === "function") {
                    const urls = []
                    for (let i = 0; i < tracks.length; i++)
                        if (tracks[i].url) urls.push(String(tracks[i].url))
                    root.toast(qsTr("Borradas %1 letras")
                               .arg(lyrics.clearCacheForUrls(urls)))
                    return
                }
            }
            const play = root.pendingPlay
            root.pendingPlay = false
            root.listLoading = false
            if (play) {
                // Play button: it plays without leaving the current page.
                root.playTracks(tracks, 0, true)
                return
            }
            // A list of a single track is, in practice, a loose song:
            // play it now instead of opening a list view.
            if (tracks && tracks.length === 1) {
                root.playTracks(tracks, 0)
                return
            }
            // Only open: a direct jump to the list/album (without playing).
            root.openTracksView()
            // Warming the first streams used to run in the same frame that
            // opened the list, making navigation stutter. Defer it and warm
            // fewer songs on the phone (each one is a full download there).
            const warm = root.isPhone ? Math.min(2, root.prefetchCount)
                                      : root.prefetchCount
            Qt.callLater(function() { root.prefetchHead(tracks, warm) })
        }
        function onLibraryChanged() {
            if (root.launcherOpen)
                root.buildLauncher(launchInput.text)
        }
        // YouTube Music radio/autoplay: if it came from a single song, it
        // adds the "next" songs to the queue (without duplicating the
        // one already playing). If the queue had also run out (autoplay at
        // the end), it starts with the first of the new ones as soon as
        // they arrive. The radios asked by hand from the track menu arrive
        // through the same signal and grow the same way, but without
        // resuming anything.
        function onRadioReady(seed, tracks) {
            // Keep the seed info: the flags are cleared below and the
            // bad-edit filter needs to know which song the radio is for.
            const radioSeedTitle = String(root.radioSeedTitle || "")
            const radioSeedArtist = String(root.radioSeedArtist || "")
            const isAuto = root.autoplayRadioPending
                           && seed === root.autoplayRadioSeed
            const isManual = root.manualRadioPending
                             && seed === root.manualRadioSeed
            // The backend may answer with a normalised seed (title or a
            // different id). A pending request has only one answer, so
            // accept it instead of dropping the whole radio over a seed
            // mismatch.
            const fallback = root.autoplayRadioPending || root.manualRadioPending
            if (!isAuto && !isManual && !fallback)
                return
            root.autoplayRadioPending = false
            root.autoplayRadioSeed = ""
            root.manualRadioPending = false
            root.manualRadioSeed = ""
            manualRadioTimer.stop()
            radioWaitTimer.stop()
            const resume = root.radioResumePending
            root.radioResumePending = false
            if (!tracks || !tracks.length) {
                if (resume)
                    root.stopAndClear()
                return
            }
            const have = {}
            const cur = toTrackList(queue)
            for (let i = 0; i < cur.length; i++) {
                have[cur[i].url] = true
                have[String(cur[i].title).toLowerCase() + "|"
                     + String(cur[i].artist).toLowerCase()] = true
            }
            // Radios often bring covers, nightcore edits and fan uploads
            // of the seed song: drop them before they enter the queue.
            // Keep at most 25: a 80-track radio is unusable as a queue.
            const kept = []
            for (let j = 0; j < tracks.length && kept.length < 25; j++) {
                const t = tracks[j]
                if (!t || !t.url)
                    continue
                if (root.isRadioJunk(t.title, t.artist,
                                     radioSeedTitle, radioSeedArtist))
                    continue
                const k = String(t.title || "").toLowerCase() + "|"
                          + String(t.artist || "").toLowerCase()
                if (have[t.url] || have[k])
                    continue
                have[t.url] = true
                have[k] = true
                kept.push(t)
            }
            // If the filter removed everything, keep the raw radio rather
            // than leaving the user with a single-song queue.
            const add = kept.length ? kept : tracks.slice(0, 25)
            for (let j = 0; j < add.length; j++) {
                if (add[j] && add[j].url)
                    queue.append(root.queueRow(add[j]))
            }
            root.saveSession()
            if (resume && queueIndex + 1 < queue.count) {
                queueIndex++
                startCurrent()
            }
        }
        // Discography received: only the one of the open artist counts.
        function onArtistReady(browseId, albums) {
            if (!root.artistCur || browseId !== String(root.artistCur.browseId))
                return
            root.artistBusy = false
            root.artistAlbums = albums || []
        }
        // An artist's main track resolved ("Radio of X" menu): it is
        // used as the seed and its radio arrives as "up next" through
        // the same path as the song radio.
        function onArtistTopTrackResolved(name, track) {
            if (name !== root.artistRadioPending)
                return
            root.artistRadioPending = ""
            if (!track || !String(track.url || "")) {
                root.toast(qsTr("No se pudo montar la radio de %1").arg(name))
                return
            }
            root.playTracks([track], 0)
            if (!root.autoplayEnabled)
                root.requestManualRadio(root.videoIdOf(String(track.url)))
        }
        // Album tracks: the playback starts with the first batch and the
        // rest are added without cutting what sounds (see artistAdvance).
        function onAlbumTracksReady(browseId, tracks) {
            if (root.artistWant === "" || browseId !== root.artistWantBrowse)
                return   // answer of an already cancelled request
            if (!tracks || !tracks.length) {
                if (root.artistWant === "album") {
                    root.artistWant = ""
                    root.artistWantBrowse = ""
                    root.toast(qsTr("Ese álbum no trae pistas reproducibles"))
                } else if (root.artistWant === "open") {
                    root.artistWant = ""
                    root.artistWantBrowse = ""
                    root.albumOpenName = ""
                    root.listLoading = false
                    root.pendingPlay = false
                    root.toast(qsTr("Ese álbum no trae pistas"))
                } else {
                    root.artistAdvance()
                }
                return
            }
            if (root.artistWant === "open") {
                // Cover of a record: the list is painted, nothing sounds.
                // `showTracks` emits tracksReady and the usual handler
                // opens the view (pendingPlay is false).
                const openName = root.albumOpenName
                root.albumOpenName = ""
                root.artistWant = ""
                root.artistWantBrowse = ""
                catalog.showTracks(tracks, openName)
                return
            }
            if (!root.artistStarted) {
                // First batch: the music starts right away, without
                // waiting for the rest.
                root.playTracks(tracks, 0)
                root.artistStarted = true
                root.artistAdded += tracks.length
            } else {
                root.artistAdded += root.appendTracksUnique(tracks)
            }
            if (root.artistWant === "album") {
                root.artistWant = ""
                root.artistWantBrowse = ""
                return
            }
            root.artistAdvance()
        }
    }

    // ---- dynamic background (Liner style wash) ---------------------------
    // The current track's artwork tinted as the background: it is loaded
    // at a tiny size (56 px) and softly stretched over the whole window,
    // which is a cheap blur with no GPU (the backend is software and niri
    // has no compositor blur). The Panel islands go on top: opaque
    // without the dynamic background, frosted with it (see Panel.qml). It
    // is dimmed so it does not eat the text's contrast.
    Item {
        id: bgWash
        anchors.fill: parent
        visible: Sys.dynamicBg
        opacity: washImg.status === Image.Ready ? 1 : 0
        Behavior on opacity { NumberAnimation { duration: 500 } }

        Image {
            id: washImg
            anchors.fill: parent
            // The blur is done by the backend in the CPU ("wash"): a
            // 480 px veil so soft that stretching it over the whole screen
            // shows no block at all. The serial breaks the cache when the
            // track changes.
            source: Sys.dynamicBg && root.currentThumb && wash.valid
                    ? "image://wash/" + wash.serial : ""
            // STRETCHED, not cropped: the veil adapts to the window and the
            // whole artwork is seen. Cropped (PreserveAspectCrop) in a
            // tall window it was blown up x5 and only the middle of the
            // art was visible, with dark edges on the sides.
            fillMode: Image.Stretch
            smooth: true
            asynchronous: true
            cache: false
        }

        // The wash has to let you RECOGNISE the artwork (not be a blob):
        // the veil lowers the light at the top, where the greeting and
        // the titles go, and lets a lot of colour through at the
        // bottom.
        Rectangle {
            anchors.fill: parent
            gradient: Gradient {
                GradientStop { position: 0.0; color: Theme.alpha(Sys.bg, 0.60) }
                GradientStop { position: 1.0; color: Theme.alpha(Sys.bg, 0.34) }
            }
        }

        // Open library list: the blur backdrop card has a margin, so the
        // wash peeked out around it as a bright frame. It is dimmed over
        // the whole window (top bar included) and the rounded card stays
        // the only lit surface.
        Rectangle {
            anchors.fill: parent
            // Test build: no shade over the playlist track view.
            color: "transparent"
            opacity: 0
            visible: false
            Behavior on opacity { NumberAnimation { duration: 240 } }
        }
    }

    // ---- layout ----------------------------------------------------------
    // "Floating islands" interface: the window background (Sys.bg) is
    // the desktop and every zone - rail, header, content, panel and
    // playback bar - is a rounded surface separated by `panelGap`.
    ColumnLayout {
        anchors.fill: parent
        anchors.margins: Theme.panelMargin
        // Edge to edge on the phone: the gesture handle eats the bottom of
        // the window, so the whole frame (bottom tab bar included) is
        // lifted by the system inset. On the desktop it is 0.
        anchors.bottomMargin: Theme.panelMargin + Theme.safeBottom(Sys.safeBottom)
        spacing: Theme.spacing(root.compactUi, Theme.panelGapFor(Sys.interfaceStyle))

        RowLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: Theme.spacing(root.compactUi, Theme.panelGapFor(Sys.interfaceStyle))

            Item {
                id: sideCol
                // The rail is painted on its own layer (sideDock, below):
                // this is only the empty strip that keeps the pages clear
                // of it. Phone: the rail moves to a bottom bar (BottomNav).
                Layout.preferredWidth: root.isPhone ? 0 : sidebar.railWidth
                Layout.fillHeight: true
            }

            ColumnLayout {
                Layout.fillWidth: true
                Layout.fillHeight: true
                spacing: Theme.spacing(root.compactUi, Theme.panelGapFor(Sys.interfaceStyle))

                Item {
                    Layout.fillWidth: true
                    Layout.preferredHeight: Theme.topBarH

                    TopBar {
                        anchors.fill: parent
                        title: root.pageTitle()
                    subtitle: root.pageSubtitle()
                    // Inicio is the default place: no back arrow there, even
                    // if the stack still has steps (there is nothing above
                    // Home to go back to).
                    showBack: root.page !== "home" && root.navStack.length > 0
                    onBackRequested: root.navBack()
                    onLauncherRequested: root.toggleLauncher()
                    onSettingsRequested: root.toggleSettings()
                    }

                    // Lotus interface only: a quiet lotus drawn with Path
                    // (Canvas) in the header, behind the actions. Classic
                    // never paints it, so that interface stays untouched.
                    LotusMark {
                        z: -1
                        visible: Sys.interfaceStyle === "lotus"
                        enabled: false
                        anchors.right: parent.right
                        anchors.rightMargin: Theme.s6
                        anchors.verticalCenter: parent.verticalCenter
                        width: Theme.topBarH * (Theme.touch ? 1.15 : 1.25)
                        height: Theme.topBarH * (Theme.touch ? 1.15 : 1.25)
                        petalColor: Theme.accentOn(Sys.accent, Sys.bg)
                        baseScale: 1.25
                        opacity: Sys.interfaceStyle === "lotus" ? 0.18 : 0
                        Behavior on opacity {
                            NumberAnimation {
                                duration: Theme.animMs(Theme.medMs)
                                easing.type: Easing.InOutSine
                            }
                        }
                    }
                }

                // FLAT content like the reference repo: no box of its
                // own - the pages go straight on the washed background
                // and only the dialogs (settings, side panel) keep a
                // surface.
                Panel {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    // Reserve room for the tab bar, and for the mini-player
                    // only while it is actually visible: with nothing
                    // playing an empty black band appeared at the bottom.
                    Layout.bottomMargin: Theme.touch
                        ? 60 + ((player.playing || player.loading
                                 || root.currentVideoId !== "")
                                ? Theme.playerBarH + 36 : 0)
                        : 0
                    clipContent: true
                    color: "transparent"

                    StackLayout {
                        id: stack
                        anchors.fill: parent
                        currentIndex: root.pageIndex(root.page)

                        // Previous index gives the slide its direction.
                        property int prevIndex: 0

                        // Fade + slide, driven by the Behaviors below.
                        // Only opacity/transform: no layout, no focus loss.
                        onCurrentIndexChanged: {
                            // Reloads the home search history (it is
                            // written from Search while it is not visible).
                            homePage.refreshSearchHistory()
                            const dir = currentIndex >= prevIndex ? 1 : -1
                            stack.opacity = 0
                            pageShift.x = dir * (Theme.touch ? 12 : 24)
                            pageShift.y = 10
                            stack.opacity = 1
                            pageShift.x = 0
                            pageShift.y = 0
                            prevIndex = currentIndex
                        }

                        Behavior on opacity {
                            NumberAnimation { duration: Theme.medMs; easing.type: Easing.OutCubic }
                        }

                        transform: Translate {
                            id: pageShift
                            Behavior on x {
                                NumberAnimation { duration: Theme.medMs; easing.type: Easing.OutCubic }
                            }
                            Behavior on y {
                                NumberAnimation { duration: Theme.medMs; easing.type: Easing.OutCubic }
                            }
                        }

                        HomePage {
                            id: homePage
                            Layout.fillWidth: true
                            Layout.fillHeight: true
                            viewMode: root.homeViewMode
                            compact: root.compactUi
                            onItemMenuRequested: (item, x, y) => {
                                const p = homePage.mapToItem(root, x, y)
                                root.showHomeItemMenu(item, p.x, p.y)
                            }
                            // Lotus opens the shortcut grid to 4 columns on
                            // wide screens, 3 on tablets, 2 on phones and classic.
                            picksCols: Theme.lotusLayout(Sys.interfaceStyle, root.width) === "wide"
                                       ? Theme.homeGridCols(Sys.interfaceStyle, true, 3)
                                       : (Theme.lotusLayout(Sys.interfaceStyle, root.width) === "tablet"
                                          ? 3 : Theme.homeGridCols(Sys.interfaceStyle, false, 3))
                            onPlayRequested: (list, idx) => root.playTracks(list, idx)
                            onNavigateRequested: (p) => root.navTo(p)
                            onArtistRequested: (name) => root.openArtistByName(name)
                            onOpenListRequested: (play) => root.beginOpenList(play)
                            onOpenSettingsRequested: {
                                root.listLoading = false
                                root.pendingPlay = false
                                root.settingsOpen = true
                            }
                            onOpenLauncherRequested: root.toggleLauncher()
                            // History chip: opens Search and re-runs the
                            // query.
                            onSearchRequested: (q) => {
                            root.navTo("search")
                            searchPage.startSearch(q)
                            }
                        }
                        SearchPage {
                            id: searchPage
                            Layout.fillWidth: true
                            Layout.fillHeight: true
                            // A result is a single song: play that one and
                            // fill the queue with its radio, not with the
                            // rest of the search results.
                            onPlayRequested: (list, idx) => root.startSongRadio(list[idx])
                            onTrackContextRequested: (t, x, y) => root.showTrackMenu(t, x, y)
                            onEnqueueRequested: (t) => root.enqueueTrack(t)
                            // Artists mode: the page opens fullscreen.
                            onArtistRequested: (a) => root.openArtist(a)
                            // A playlist of the results opens as any other
                            // list: it is not saved to the library first.
                            onPlaylistRequested: (p) => {
                                const id = String(p.id || "")
                                if (id.length === 0)
                                    return
                                root.beginOpenList(false)
                                catalog.openUrl("https://music.youtube.com/playlist?list=" + id,
                                                String(p.title || ""))
                            }
                        }
                        LibraryPage {
                            id: libPage
                            Layout.fillWidth: true
                            Layout.fillHeight: true
                            compact: root.compactUi
                            // Discography batch being queued: the Downloads
                            // page groups it as one "artist" download.
                            discArtist: root.albumDlArtist
                            discTotal: root.albumDlTotal
                            discDone: root.albumDlDone
                            discTitles: root.albumDlTitles
                            onPlayRequested: (list, idx) => root.playTracks(list, idx)
                            onEnqueueRequested: (t) => root.enqueueTrack(t)
                            // Cover: open (false) or open and play (true).
                            onOpenListRequested: (play) => root.beginOpenList(play)
                            onTrackContextRequested: (t, x, y) => root.showTrackMenu(t, x, y)
                            onCoverContextRequested: (c, x, y) => root.showPlaylistMenu(c, x, y)
                            onShuffleListRequested: root.shuffleTracks(libPage.viewTracks())
                            onQueueListRequested: root.enqueueTracks(libPage.viewTracks())
                            onUninstallListRequested: (folder, name) => root.confirmRemoveDownload(folder, name)
                            onDownloadMenuRequested: (folder, name, x, y) => root.showDownloadMenu(folder, name, x, y)
                            onDownloadOpenRequested: (folder) => {
                                // Opens the downloaded list as a playlist
                                // keeping the back step (the Downloads list
                                // view).
                                root.pushPage("library", true)
                                libPage.openDownloadPlaylist(folder)
                            }
                            // Play everything downloaded: the order the files
                            // arrived in (or the newest first) or shuffled.
                            onOpenImportRequested: {
                                root.settingsOpen = true
                                settingsOverlay.openSettingsSection("cuentas")
                            }
                            onImportNotification: (msg) => { if (msg) root.toast(msg) }
                            onDownloadsPlayRequested: (random, newestFirst) => {
                                const list = (libPage.dlLocalAll || []).slice()
                                if (list.length === 0) {
                                    root.toast(qsTr("No hay descargas que reproducir"))
                                    return
                                }
                                if (newestFirst)
                                    list.reverse()
                                if (random)
                                    root.shuffleTracks(list)
                                else
                                    root.playTracks(list, 0)
                            }
                        }
                    }
                }
            }


        }

    }

        // Floating overlays live in their own non-layout item so anchors
        // are legal: the ColumnLayout manages only this wrapper.
    Item {
            anchors.fill: parent
            z: 64
                // Overlay panel: floats above the pages instead of taking a
                // column in the layout, so opening the queue never shrinks or
                // shifts the content behind it.
                RightPanel {
                    id: rightPanel
                    islandRadius: Theme.radiusCard(Sys.interfaceStyle)
                    bottomInset: Theme.playerBarH + Theme.s3
                    anchors.right: parent.right
                    anchors.rightMargin: Theme.panelMargin
                    anchors.top: parent.top
                    anchors.bottom: parent.bottom
                    // Stop above the floating pill so it never covers the
                    // last row of the queue.
                    anchors.bottomMargin: Theme.playerBarH + Theme.s5
                    anchors.topMargin: Theme.panelMargin
                    width: root.panelOpen ? Math.min(root.width * 0.55, 520) : 0
                    Behavior on width { NumberAnimation { duration: 240; easing.type: Easing.OutCubic } }
                    visible: root.panelOpen || width > 1
                    z: 65
                    opacity: root.panelOpen ? 1 : 0
                    Behavior on opacity { NumberAnimation { duration: 190 } }
                    enabled: root.panelOpen
                    clip: true
                    appActive: root.appActive
                    tab: root.panelTab
                    onTabRequested: (t) => {
                        root.panelTab = t
                        root.cfgSet("panelTab", String(t))
                    }
                    queueModel: queue
                    queueIndex: root.queueIndex
                    open: root.panelOpen
                    playing: player.playing
                    onCloseRequested: root.panelOpen = false
                    onTrackActivated: (i) => {
                        root.queueIndex = i
                        root.startCurrent()
                    }
                    onTrackContextRequested: (t, x, y) => root.showTrackMenu(t, x, y)
                    onFullscreenLyricsRequested: root.openFullscreenLyrics()
                    onReshuffleRequested: root.reshuffleQueueFromPanel()
                }
            // Dim the pages behind the floating panel: opening the queue makes
            // the rest of the interface recede instead of showing a half-empty
            // page next to the panel.
            Rectangle {
                // Leave the side menu and the outer border alone: only the
                // page area dims, and only slightly, so the menu stays legible.
                anchors.fill: parent
                // Only the side rail stays clear; the dim covers the whole
                // app, not a smaller square inside it.
                anchors.leftMargin: root.isPhone ? 0 : sidebar.railWidth
                color: "black"
                opacity: root.panelOpen ? 0.20 : 0
                visible: opacity > 0.01
                z: 64
                Behavior on opacity { NumberAnimation { duration: 190 } }
                MouseArea {
                    anchors.fill: parent
                    onClicked: root.panelOpen = false
                }
            }

        }

    // ---- dock: side rail ------------------------------------------------
    // Its own layer above the pages (and above the artist page), exactly
    // like the playback pill: the rail is always there. Only a page that
    // really covers the whole window on purpose (settings, the launcher)
    // goes over it.
    Item {
        id: sideDock
        z: 66
        visible: !root.isPhone
        anchors.left: parent.left
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        anchors.leftMargin: Theme.panelMargin
        anchors.topMargin: Theme.panelMargin
        // Air at the bottom too: the rail is a rounded island, it does not
        // run glued to the edge of the window.
        anchors.bottomMargin: Theme.panelMargin + Theme.safeBottom(Sys.safeBottom)
        width: sidebar.railWidth

        Sidebar {
            id: sidebar
            anchors.fill: parent
            // The rail is an island: it ends with air above the window
            // edge, like the playback pill.
            page: root.activeNavId()
            mainPageOrder: root.orderedPages()
            loggedIn: catalog.loginState === "ok"
            trackTitle: root.currentTitle
            trackArtist: root.currentArtist
            trackThumb: root.currentThumb
            playing: player.playing
            engineStatus: player.engineStatus
            onNavigate: (p) => {
                // "Library" leaves "Downloads" behind: it goes
                // back to the "Songs" tab so the click really
                // takes you to the Library.
                if (p === "library") {
                    if (libPage.libraryTab === 4)
                        libPage.libraryTab = 0
                }
                root.navTo(p)
            }
            onSettingsRequested: root.toggleSettings()
            onNowPlayingRequested: root.openFullscreenLyrics()
            // "Liked": opens YouTube Music's LM list without
            // playing it (instant if it is already loaded).
            onLikedRequested: root.openLiked()
            // "Downloads": the Library with the "Downloaded" tab
            // active (it is clear you are in Downloads).
            onDownloadsRequested: {
                libPage.libraryTab = 4
                root.navTo("library")
            }
            // Click on a list: it opens and, when it arrives, it
            // is shown directly (without jumping to the Library
            // nor playing it).
            onPlaylistRequested: (i) => {
                root.beginOpenList(false)
                catalog.openPlaylist(i)
            }
            onYtmlistRequested: (url, name) => {
                root.beginOpenList(false)
                catalog.openUrl(url, name)
            }
            onYtmlistContextRequested: (item, x, y) => {
                root.showContextMenu(root.playlistMenuItems({
                    id: item.id || root.listIdOf(item.url),
                    name: item.name || "",
                    url: item.url || "",
                    owned: item.owned === true
                }), x, y)
            }
            onPlaylistContextRequested: (item, x, y) => {
                root.showContextMenu(root.savedPlaylistMenuItems(item, item.index), x, y)
            }
        }
    }

    // ---- dock: playback bar (+ phone tab bar) ---------------------------
    // Its own layer above the pages AND above the artist page: the dark
    // pill floats over whatever is underneath (the artist page scrolls
    // behind it). Modals that must win over the bar hide it.
    ColumnLayout {
        id: bottomDock
        z: 66
        // Always on: the playback pill (and the phone tab bar) never
        // disappear, whatever is open on top of it.
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        anchors.leftMargin: Theme.panelMargin
        anchors.rightMargin: Theme.panelMargin
        anchors.bottomMargin: Theme.panelMargin + Theme.safeBottom(Sys.safeBottom)
        spacing: Theme.spacing(root.compactUi, Theme.panelGap)

    PlayerBar {
        id: playBar
        // Floating on the phone: it only appears when there is
        // really something playing or resolving; the desktop keeps
        // the always-standing dock.
        // In the desktop cinema the lyrics own the whole window: the dock
        // would be painted over (and the last lines ran across it).
        visible: (!root.isPhone && !root.fsLyricsOpen)
                 || (root.isPhone && (player.playing || player.loading
                                      || root.currentVideoId !== ""))
        Layout.fillWidth: true
        // Lotus gives the dock more air: the layout reserves a taller slot.
        // Classic keeps the existing token height.
        implicitHeight: Theme.lotusBarHeight(Sys.interfaceStyle, Theme.playerBarH)
        Layout.preferredHeight: implicitHeight
        // The pill floats above the tab bar with a bit of air between the
        // two (phone only: on the desktop there is no tab bar under it).
        Layout.bottomMargin: root.isPhone ? Theme.s3 : 0
        playing: player.playing
        loading: player.loading
        position: player.position
        duration: player.duration
        audioInfo: player.audioInfo
        title: root.displayTitle(root.currentTitle, root.currentArtist)
        artist: root.displayArtist(root.currentTitle, root.currentArtist)
        currentThumb: root.currentThumb
        coverSizeMode: Sys.interfaceStyle === "lotus" ? 2 : root.coverSizeMode
        volume: player.volume
        shuffle: root.shuffle
        repeatMode: root.repeatMode
        sleepRemaining: root.sleepRemaining
        onToggle: root.togglePlay()
        onNextRequested: root.next()
        onPrevRequested: root.prev()
        onShuffleToggled: root.toggleShuffle()
        onRepeatToggled: root.toggleRepeat()
        onLyricsRequested: root.openFullscreenLyrics()
        onQueueRequested: root.togglePanel(0)
        onLyricsPanelRequested: root.togglePanel(1)
        // Swipe up on the progress line: the cinema mode (the same
        // full screen the "L"/"F" keys and the side panel open).
        onCinemaRequested: root.openFullscreenLyrics()
        onSeekRequested: (secs) => player.seek(secs)
        onVolumeWanted: (v) => player.setVolume(v)
        onMuteRequested: root.toggleMute()
        onVolumeWheel: (d) => root.nudgeVolume(d)
        videoId: root.currentVideoId
        liked: root.currentLiked
        // Highlight of the queue button while the panel shows the queue.
        queueOpen: root.panelOpen && root.panelTab === 0
        canInteract: catalog.loginState === "ok"
        onLikeRequested: root.toggleLike()
        onLikeDoubleClicked: root.toggleLike()
        onAddToPlaylistRequested: root.openPlaylistPicker(root.currentVideoId)
        onTrackMenuRequested: (x, y) => root.showTrackMenu(root.nowPlayingTrack(), x, y)
        onArtistRequested: (name) => root.openArtistByName(name)
    }

    // ---- phone-only bottom navigation --------------------------------
    // The desktop rail moves to a bottom tab bar for thumb reach; the
    // playback bar stays above it (mini-player over tab bar, like any
    // mobile music app). Downloads is a LibraryPage tab, not a bar entry:
    // map the rail's "downloads" state to "library" so a tab stays lit.
    BottomNav {
        id: bottomNav
        visible: root.isPhone
        Layout.fillWidth: true
        page: root.activeNavId()
        mainPageOrder: root.orderedPages()
        loggedIn: catalog.loginState === "ok"
        onNavigate: (p) => {
            if (p === "downloads") {
                libPage.libraryTab = 4
                root.navTo("library")
                return
            }
            if (p === "library") {
                if (libPage.libraryTab === 4)
                    libPage.libraryTab = 0
            }
            root.navTo(p)
        }
        onLikedRequested: root.openLiked()
    }
    }

    Connections {
        target: player
        function onWidgetAction(action) {
            if (action === "TOGGLE")
                root.togglePlay()
            else if (action === "PLAY") {
                if (!player.playing)
                    root.togglePlay()
            } else if (action === "PAUSE") {
                if (player.playing)
                    root.togglePlay()
            } else if (action === "NEXT")
                root.next()
            else if (action === "PREV")
                root.prev()
            else if (action === "SHUFFLE")
                root.toggleShuffle()
            else if (action === "REPEAT")
                root.toggleRepeat()
            else if (action === "FAV")
                root.toggleLike()
        }
        // The failure already comes translated from C++ ("403 del operador",
        // "sin conexion"...): it is shown as is instead of a code.
        function onLastErrorChanged() {
            if (player.lastError.length)
                root.toast(player.lastError)
        }
    }

    // ---- fullscreen lyrics (cinema mode) ----------------------------
    FullscreenLyrics {
        id: fsLyrics
        open: root.fsLyricsOpen
        fontDelta: Math.round(root.lyricsFontSize)
        appActive: root.appActive
        title: root.displayTitle(root.currentTitle, root.currentArtist)
        artist: root.displayArtist(root.currentTitle, root.currentArtist)
        thumb: root.currentThumb
        videoId: root.currentVideoId
        playing: player.playing
        loading: player.loading
        position: player.position
        duration: player.duration
        shuffleOn: root.shuffle
        repeatVal: root.repeatMode
        liked: root.currentLiked
        volume: player.volume
        onVolumeWanted: (v) => player.setVolume(v)
        onCloseRequested: root.closeFullscreenLyrics()
        onToggleRequested: root.togglePlay()
        onNextRequested: root.next()
        onPrevRequested: root.prev()
        onSeekRequested: (secs) => player.seek(secs)
        onShuffleRequested: root.toggleShuffle()
        onRepeatRequested: root.toggleRepeat()
        onLikeRequested: root.toggleLike()
        // The queue no longer closes the cinema: it opens INSIDE it, as a
        // sheet (see `cinemaQueue`), with no tabs and the cinema colours.
        onQueueRequested: root.fsQueueOpen = !root.fsQueueOpen
        onTrackMenuRequested: (x, y) => root.showTrackMenu(root.nowPlayingTrack(), x, y)
        onLyricsMenuRequested: (x, y) => root.showLyricsMenu(x, y)
        onArtistRequested: (name) => {
            root.closeFullscreenLyrics()
            root.openArtistByName(name)
        }
        // The cinema sits INSIDE the window (no Window.FullScreen): it just
        // stops above the playback bar, which remains visible and caught
        // below the lyrics (task: floating controls without "fullscreen"
        // chrome). Phone: the bar floats over the tab bar, so the tab bar,
        // the air and the outer margin join the inset.
        // Real fullscreen (Metrolist style): the transport lives INSIDE
        // the cinema, so the floating bar and the navigation bar stop
        // reserving room and stay below the layer.
        bottomInset: 0
    }

    // ---- queue INSIDE the cinema -------------------------------------
    // Pressing the queue in the cinema no longer closes the cinema or
    // opens the side panel (the one with the Queue/Lyrics tabs): this
    // sheet unfolds on top, with the same visual language (warm veil,
    // accent aura, no tabs) and only the queue.
    Item {
        id: cinemaQueue
        z: 78                                  // above the cinema (72)
        // FLOATING panel: it does not touch the edges (air around it),
        // rounded corners and an edge shadow, so it reads as a standalone
        // tab that floats over the cinema and not as a sheet glued to the
        // side.
        width: Math.min(372, Math.round(parent.width * 0.84))
        height: Math.min(520, Math.max(240, parent.height - 2 * Theme.s5))
        // 0 = out (to the right and a bit lower), 1 = in.
        property real slide: (root.fsLyricsOpen && root.fsQueueOpen) ? 1 : 0
        x: parent.width - width - Theme.s4 + (1 - slide) * Math.round(width * 0.22)
        y: Math.round((parent.height - height) / 2) + (1 - slide) * Theme.s4
        visible: slide > 0.001
        opacity: slide
        Behavior on slide {
            NumberAnimation { duration: 220; easing.type: Easing.OutCubic }
        }

        // Veil: it darkens the cinema behind and closes on an outside tap.
        MouseArea {
            // Careful: the veil is NOT a child of the sheet's Item (it
            // would move with it); it is placed by hand over the whole
            // window.
            x: -cinemaQueue.x
            y: -cinemaQueue.y
            width: cinemaQueue.parent.width
            height: cinemaQueue.parent.height
            // Without fsLyricsOpen the slide is 0 and this MouseArea is
            // invisible but still grabs every tap: closing cinema with the
            // queue open left the whole UI dead.
            visible: root.fsLyricsOpen && root.fsQueueOpen
            onClicked: root.fsQueueOpen = false
            Rectangle {
                anchors.fill: parent
                color: Theme.alpha(Sys.bg, 0.28 * cinemaQueue.slide)
            }
        }

        // Panel surface: same tone as the cinema veil, with a hairline
        // border and rounded corners (all the way around).
        Rectangle {
            id: cqSurface
            anchors.fill: parent
            radius: 24
            antialiasing: true
            color: Theme.alpha(Theme.sAccent(Sys.bg, Sys.accent, 0.13), 0.98)
            border.width: 1
            border.color: Theme.alpha(Sys.text, 0.10)
        }

        ColumnLayout {
            anchors.fill: parent
            anchors.leftMargin: Theme.s4
            anchors.rightMargin: Theme.s4
            anchors.topMargin: Theme.s4
            anchors.bottomMargin: Theme.s3
            spacing: Theme.spacing(root.compactUi, Theme.s3)

            RowLayout {
                Layout.fillWidth: true
                spacing: Theme.spacing(root.compactUi, Theme.s2)

                Text {
                    Layout.fillWidth: true
                    text: qsTr("COLA")
                    color: Theme.tDim(Sys.bg, Sys.text)
                    font.pixelSize: Theme.font(root.compactUi, Theme.tXs)
                    font.letterSpacing: 1.4
                    font.weight: Font.DemiBold
                }
                Text {
                    id: cqSummary
                    text: cqView.queueSummary
                    color: Theme.tFaint(Sys.bg, Sys.text)
                    font.pixelSize: Theme.font(root.compactUi, Theme.tXs)
                }
                // Close the sheet (the cinema stays behind).
                Rectangle {
                    Layout.preferredWidth: 26
                    Layout.preferredHeight: 26
                    radius: Theme.rMd
                    antialiasing: true
                    color: cqCloseMa.containsMouse
                           ? Theme.sAccent(Sys.bg, Sys.accent, 0.22)
                           : "transparent"
                    Behavior on color { ColorAnimation { duration: Theme.fastMs } }
                    Glyph {
                        anchors.centerIn: parent
                        width: 12
                        height: 12
                        kind: "x"
                        color: Theme.tDim(Sys.bg, Sys.text)
                    }
                    MouseArea {
                        id: cqCloseMa
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: {
                            if (typeof sfx !== "undefined")
                                sfx.play("tap")
                            root.fsQueueOpen = false
                        }
                    }
                }
            }

            QueueView {
                id: cqView
                Layout.fillWidth: true
                Layout.fillHeight: true
                tracks: queue
                compact: root.compactUi
                currentIndex: root.queueIndex
                barsAnimate: root.fsQueueOpen && player.playing
                onTrackActivated: (i) => {
                    root.queueIndex = i
                    root.startCurrent()
                }
                onTrackContextRequested: (t, x, y) => root.showTrackMenu(t, x, y)
                onArtistRequested: (name) => root.openArtistByName(name)
                onTrackMoved: (from, to) => root.moveQueueItem(from, to)
                onReshuffleRequested: root.reshuffleQueueFromPanel()
            }
        }
    }

    // ---- list picker (add to playlist) ---------------------------
    Item {
        id: playlistPicker
        anchors.fill: parent
        z: 68
        visible: root.playlistPickerOpen
        opacity: root.playlistPickerOpen ? 1 : 0
        Behavior on opacity {
            NumberAnimation { duration: Theme.fastMs; easing.type: Easing.OutCubic }
        }

        Rectangle {
            anchors.fill: parent
            color: Qt.rgba(0, 0, 0, 0.45)
            MouseArea {
                anchors.fill: parent
                onClicked: root.playlistPickerOpen = false
            }
        }

        Rectangle {
            anchors.centerIn: parent
            width: Math.min(380, root.width - 60)
            height: Math.min(pickerCol.implicitHeight + 32, root.height - 120)
            radius: Theme.rLg
            antialiasing: true
            color: Sys.surface
            border.width: 0
            scale: Theme.touch ? 1 : (root.playlistPickerOpen ? 1 : 0.96)
            Behavior on scale {
                NumberAnimation { duration: Theme.fastMs; easing.type: Easing.OutCubic }
            }

            ColumnLayout {
                id: pickerCol
                anchors.fill: parent
                anchors.margins: Theme.s4
                spacing: Theme.spacing(root.compactUi, Theme.s3)

                Text {
                    text: root.pickerMode === "merge" ? qsTr("Fusionar en…")
                          : (root.pickerMode === "many" ? qsTr("Añadir %1 pistas a…").arg(root.pickerVideoIds.length)
                                                       : qsTr("Añadir a lista"))
                    color: Sys.text
                    font.pixelSize: Theme.font(root.compactUi, Theme.tLg)
                    font.bold: true
                }

                // Creates a new list and adds the target track there.
                Rectangle {
                    Layout.fillWidth: true
                    height: Theme.rowThin
                    radius: Theme.rMd
                    antialiasing: true
                    color: newPick.hovered ? Theme.hover(Sys.bg) : "transparent"
                    HoverHandler { id: newPick; cursorShape: Qt.PointingHandCursor }
                    TapHandler {
                        onTapped: {
                            if (typeof sfx !== "undefined") sfx.play("tap")
                            if (root.pickerMode === "clone" || root.pickerMode === "merge") {
                                const src = root.pickerSourceId
                                root.playlistPickerOpen = false
                                root.pickerMode = ""
                                root.openCreatePlaylist("", src, root.pickerLimit)
                            } else {
                                root.openCreatePlaylist(root.pickerVideoId)
                            }
                        }
                    }
                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: Theme.s3
                        anchors.rightMargin: Theme.s3
                        spacing: Theme.spacing(root.compactUi, Theme.s2)
                        Glyph {
                            width: 15; height: 15; kind: "plus"
                            color: Theme.accentOn(Sys.accent, Sys.bg)
                        }
                        Text {
                            Layout.fillWidth: true
                            text: qsTr("Nueva lista")
                            color: newPick.hovered ? Theme.accentOn(Sys.accent, Sys.bg) : Sys.text
                            font.pixelSize: Theme.font(root.compactUi, Theme.tBase)
                            font.bold: true
                        }
                    }
                }

                Flickable {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    Layout.preferredHeight: 300
                    contentHeight: Math.max(300, pickerRepeater.count * 56)
                    clip: true
                    boundsBehavior: Flickable.StopAtBounds

                    ColumnLayout {
                        width: parent.width
                        height: pickerRepeater.count * 56
                        spacing: Theme.spacing(root.compactUi, Theme.s1)

                        Repeater {
                            id: pickerRepeater
                            // Prefer the user's own YouTube Music lists. If
                            // they are not loaded (no session yet), fall back
                            // to the lists saved in the local library so the
                            // picker is never empty.
                            // In bulk mode always show the saved lists from
                            // the library: they are the ones the user sees
                            // on the Biblioteca tab. ytmLibrary can hold
                            // stale/incomplete data with no session.
                            // Use the same combined list the Biblioteca tab
                            // paints (ytmLibrary + saved playlists, deduped).
                            // Each cover carries url/name/id/owned.
                            model: root.pickerMode !== ""
                                   ? libPage.covers.filter(function (c) { return c.owned === true })
                                   : ((catalog.ytmLibrary && catalog.ytmLibrary.length > 0)
                                      ? catalog.ytmLibrary : catalog.playlists)
                            delegate: Rectangle {
                                required property var modelData
                                Layout.fillWidth: true
                                height: Theme.rowThin
                                radius: Theme.rMd
                                antialiasing: true
                                color: pickHover.hovered ? Theme.hover(Sys.bg) : "transparent"
                                HoverHandler { id: pickHover; cursorShape: Qt.PointingHandCursor }
                                TapHandler {
                                    onTapped: { if (typeof sfx !== "undefined") sfx.play("tap"); root.bulkPick(modelData.url) }
                                }
                                RowLayout {
                                    anchors.fill: parent
                                    anchors.leftMargin: Theme.s3
                                    anchors.rightMargin: Theme.s3
                                    spacing: Theme.spacing(root.compactUi, Theme.s2)
                                    Glyph {
                                        width: 15; height: 15; kind: "list"
                                        color: pickHover.hovered ? Theme.accentOn(Sys.accent, Sys.bg) : Theme.tDim(Sys.bg, Sys.text)
                                    }
                                    Text {
                                        Layout.fillWidth: true
                                        text: modelData.name || qsTr("Sin nombre")
                                        color: pickHover.hovered ? Sys.text : Theme.tDim(Sys.bg, Sys.text)
                                        font.pixelSize: Theme.font(root.compactUi, Theme.tBase)
                                        elide: Text.ElideRight
                                        maximumLineCount: 1
                                    }
                                }
                            }
                        }
                        Text {
                            visible: pickerRepeater.count === 0
                            text: root.pickerMode !== ""
                                  ? qsTr("Solo puedes fusionar en listas tuyas de YouTube Music. Crea una nueva o inicia sesión.")
                                  : qsTr("No hay listas en tu cuenta de YouTube Music")
                            color: Theme.tDim(Sys.bg, Sys.text)
                            font.pixelSize: Theme.font(root.compactUi, Theme.tMd)
                        }
                    }
                }

                // Removes the current track from the list it was opened
                // with. It only applies if the track came from a YouTube
                // Music playlist through the fast path (it carries its
                // setVideoId).
                Rectangle {
                    visible: catalog.openPlaylistId.length > 0
                             && root.currentSetId.length > 0
                             && (root.pickerVideoId === root.currentVideoId
                                 || root.pickerVideoId === "")
                    Layout.fillWidth: true
                    height: Theme.rowThin
                    radius: Theme.rMd
                    antialiasing: true
                    color: pickHover2.hovered ? Theme.hover(Sys.bg) : "transparent"
                    HoverHandler { id: pickHover2; cursorShape: Qt.PointingHandCursor }
                    TapHandler {
                        onTapped: { if (typeof sfx !== "undefined") sfx.play("tap"); root.removeCurrentFromPlaylist(catalog.openPlaylistId) }
                    }
                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: Theme.s3
                        anchors.rightMargin: Theme.s3
                        spacing: Theme.spacing(root.compactUi, Theme.s2)
                        Glyph {
                            width: 15; height: 15; kind: "x"
                            color: pickHover2.hovered ? Theme.accentOn(Sys.accent, Sys.bg) : Theme.tDim(Sys.bg, Sys.text)
                        }
                        Text {
                            Layout.fillWidth: true
                            text: qsTr("Quitar de la lista actual")
                            color: pickHover2.hovered ? Sys.text : Theme.tDim(Sys.bg, Sys.text)
                            font.pixelSize: Theme.font(root.compactUi, Theme.tBase)
                        }
                    }
                }

                Rectangle {
                    Layout.alignment: Qt.AlignRight
                    width: 32; height: 32; radius: Theme.rMd
                    color: closePick.hovered ? Theme.hover(Sys.bg) : "transparent"
                    HoverHandler { id: closePick; cursorShape: Qt.PointingHandCursor }
                    Glyph {
                        anchors.centerIn: parent
                        width: 14; height: 14
                        kind: "x"
                        color: (closePick.hovered || Theme.touch) ? Sys.text : Theme.tDim(Sys.bg, Sys.text)
                    }
                    TapHandler { onTapped: { if (typeof sfx !== "undefined") sfx.play("tap"); root.playlistPickerOpen = false } }
                }
            }
        }
    }

    // ---- whats new (first start after an update) ----------------------
    // A card, not a notification: it appears once, over whatever page the
    // app opened on, and goes away with "Entendido" or the back gesture.
    Item {
        id: whatsNew
        anchors.fill: parent
        z: 72
        visible: root.whatsNewOpen
        opacity: root.whatsNewOpen ? 1 : 0
        Behavior on opacity { NumberAnimation { duration: Theme.fastMs } }

        Rectangle {
            anchors.fill: parent
            color: Qt.rgba(0, 0, 0, 0.55)
            TapHandler { onTapped: root.closeWhatsNew() }
        }

        Rectangle {
            id: whatsNewCard
            anchors.centerIn: parent
            width: Math.min(420, root.width - 2 * (Theme.panelMargin + Theme.s3))
            // Fixed height with a real scroll: sizing the card from the
            // text created a circle (text width -> card width -> height)
            // and the release notes were cut off after two bullets.
            height: root.height * 0.8
            radius: Theme.rLg
            antialiasing: true
            color: Theme.sAlt(Sys.bg, Sys.text)
            border.width: 1
            border.color: Theme.line(Sys.bg, Sys.text)
            scale: root.whatsNewOpen ? 1 : 0.96
            Behavior on scale {
                NumberAnimation { duration: Theme.fastMs; easing.type: Easing.OutCubic }
            }

            ColumnLayout {
                id: whatsNewCol
                anchors.fill: parent
                anchors.margins: Theme.s4
                spacing: Theme.spacing(root.compactUi, Theme.s3)

                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: Theme.spacing(root.compactUi, Theme.s1)

                    Text {
                        Layout.fillWidth: true
                        text: qsTr("Novedades de la %1").arg(root.whatsNewVersion)
                        color: Sys.text
                        font.pixelSize: Theme.font(root.compactUi, Theme.tLg)
                        font.bold: true
                        wrapMode: Text.WrapAtWordBoundaryOrAnywhere
                    }
                    Text {
                        Layout.fillWidth: true
                        text: qsTr("Esto es lo que cambia al actualizar")
                        color: Theme.tDim(Sys.bg, Sys.text)
                        font.pixelSize: Theme.font(root.compactUi, Theme.tSm)
                        wrapMode: Text.WrapAtWordBoundaryOrAnywhere
                    }
                }

                Flickable {
                    id: whatsNewScroll
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    contentHeight: whatsNewBody.implicitHeight
                    clip: true
                    boundsBehavior: Flickable.StopAtBounds

                    Column {
                        id: whatsNewBody
                        width: whatsNewScroll.width
                        spacing: Theme.spacing(root.compactUi, Theme.s3)

                        Repeater {
                            model: root.whatsNewSections

                            Column {
                                width: parent.width
                                spacing: Theme.spacing(root.compactUi, Theme.s1)

                                Text {
                                    visible: text.length > 0
                                    width: parent.width
                                    text: modelData.title
                                    color: Sys.accent
                                    font.pixelSize: Theme.font(root.compactUi, Theme.tBase)
                                    font.bold: true
                                    wrapMode: Text.WrapAtWordBoundaryOrAnywhere
                                }

                                Repeater {
                                    model: modelData.items

                                    Row {
                                        width: parent.width
                                        spacing: Theme.s2

                                        Text {
                                            text: "•"
                                            color: Sys.accent
                                            font.pixelSize: Theme.font(root.compactUi, Theme.tBase)
                                        }
                                        Text {
                                            width: parent.width - parent.spacing - 10
                                            text: modelData
                                            color: Sys.text
                                            font.pixelSize: Theme.font(root.compactUi, Theme.tBase)
                                            lineHeight: 1.3
                                            wrapMode: Text.WrapAtWordBoundaryOrAnywhere
                                        }
                                    }
                                }
                            }
                        }
                    }
                }

                Rectangle {
                    Layout.fillWidth: true
                    height: Theme.pillH + 4
                    radius: Theme.rPill
                    antialiasing: true
                    color: okHover.hovered ? Qt.lighter(Sys.accent, 1.12) : Sys.accent
                    HoverHandler { id: okHover; cursorShape: Qt.PointingHandCursor }
                    TapHandler {
                        onTapped: {
                            if (typeof sfx !== "undefined")
                                sfx.play("tap")
                            root.closeWhatsNew()
                        }
                    }
                    Text {
                        anchors.centerIn: parent
                        text: qsTr("Entendido")
                        color: Theme.onAccent(Sys.accent)
                        font.pixelSize: Theme.font(root.compactUi, Theme.tBase)
                        font.bold: true
                    }
                }
            }
        }
    }

    // ---- context menu (right click) ----------------------------------
    ContextMenu {
        id: ctxMenu
        anchors.fill: parent
        items: root.ctxItems
        at: Qt.point(root.ctxX, root.ctxY)
        open: root.ctxOpen
        onClosed: root.ctxOpen = false
        // Entrada/salida suave del menu. El island already anima su
        // propia opacidad; aqui se anima el conjunto con la misma curva
        // y se desactiva la escala en touch (como el resto de la app).
        opacity: root.ctxOpen ? 1 : 0
        Behavior on opacity {
            NumberAnimation { duration: Theme.fastMs; easing.type: Easing.OutCubic }
        }
        scale: (root.ctxOpen || Theme.touch) ? 1 : 0.96
        Behavior on scale {
            enabled: !Theme.touch
            NumberAnimation { duration: Theme.fastMs; easing.type: Easing.OutCubic }
        }
    }

    // ---- list editor (create / edit) -------------------------------
    PlaylistEditor {
        id: playlistEditor
        anchors.fill: parent
        z: 97
        open: root.editorOpen
        createMode: root.editorCreate
        playlistId: root.editorId
        initialTitle: root.editorTitle
        initialPrivate: root.editorPrivate
        pendingVideoId: root.editorVideoId
        onSubmitted: (data) => root.submitPlaylistEditor(data)
        onDeleteRequested: (id, title) => root.confirmDeletePlaylist(id, title)
        onCanceled: root.editorOpen = false
    }

    // ---- confirmation ----------------------------------------------------
    Rectangle {
        id: confirmOverlay
        anchors.fill: parent
        z: 98
        visible: root.confirmOpen
        color: Qt.rgba(0, 0, 0, 0.45)

        MouseArea {
            anchors.fill: parent
            onClicked: root.confirmOpen = false
        }

        Rectangle {
            anchors.centerIn: parent
            width: Math.min(400, root.width - 60)
            height: confirmCol.implicitHeight + 40
            radius: Theme.rLg
            antialiasing: true
            color: Sys.surface
            border.width: 0

            ColumnLayout {
                id: confirmCol
                anchors.fill: parent
                anchors.margins: Theme.s5
                spacing: Theme.spacing(root.compactUi, Theme.s4)

                Text {
                    Layout.fillWidth: true
                    text: root.confirmText
                    color: Sys.text
                    font.pixelSize: Theme.font(root.compactUi, Theme.tBase)
                    wrapMode: Text.WordWrap
                }

                RowLayout {
                    Layout.fillWidth: true
                    spacing: Theme.spacing(root.compactUi, Theme.s2)
                    Item { Layout.fillWidth: true }

                    Rectangle {
                        Layout.preferredHeight: Theme.rowThin
                        implicitWidth: cCancel.implicitWidth + 32
                        radius: Theme.rMd
                        antialiasing: true
                        color: cCancelHov.hovered ? Theme.hover(Theme.sAlt(Sys.bg, Sys.text)) : Theme.sAlt(Sys.bg, Sys.text)
                        border.width: 0
                        Behavior on color { ColorAnimation { duration: Theme.fastMs } }
                        Text {
                            id: cCancel
                            anchors.centerIn: parent
                            text: qsTr("Cancelar")
                            color: Sys.text
                            font.pixelSize: Theme.font(root.compactUi, Theme.tMd)
                        }
                        HoverHandler { id: cCancelHov; cursorShape: Qt.PointingHandCursor }
                        TapHandler { onTapped: { if (typeof sfx !== "undefined") sfx.play("tap"); root.confirmOpen = false } }
                    }

                    Rectangle {
                        Layout.preferredHeight: Theme.rowThin
                        implicitWidth: cOk.implicitWidth + 36
                        radius: Theme.rMd
                        antialiasing: true
                        color: root.confirmDanger
                               ? (cOkHov.hovered ? Qt.lighter(Sys.danger, 1.12) : Sys.danger)
                               : (cOkHov.hovered ? Qt.lighter(Sys.accent, 1.12) : Sys.accent)
                        Behavior on color { ColorAnimation { duration: Theme.fastMs } }
                        Text {
                            id: cOk
                            anchors.centerIn: parent
                            text: root.confirmLabel
                            color: root.confirmDanger ? Theme.onAccent(Sys.accent)
                                                     : Theme.onAccent(Sys.accent)
                            font.pixelSize: Theme.font(root.compactUi, Theme.tMd)
                            font.bold: true
                        }
                        HoverHandler { id: cOkHov; cursorShape: Qt.PointingHandCursor }
                        TapHandler { onTapped: { if (typeof sfx !== "undefined") sfx.play("tap"); root.runConfirm() } }
                    }
                }
            }
        }
    }

    // ---- toast overlay ---------------------------------------------------
    Rectangle {
        id: toastBubble
        visible: root.toastText.length > 0
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.bottom: parent.bottom
        anchors.bottomMargin: 84
        z: 70
        width: Math.min(toastLabel.implicitWidth + 30, root.width - 60)
        height: toastLabel.implicitHeight + 18
        radius: Theme.rMd
        antialiasing: true
        color: Theme.sAlt(Sys.bg, Sys.text)
        border.width: 0
        opacity: visible ? 1 : 0
        Behavior on opacity { NumberAnimation { duration: Theme.medMs } }
        scale: visible ? 1 : 0.94
        Behavior on scale { NumberAnimation { duration: Theme.medMs; easing.type: Easing.OutBack } }

        // The notice of a new version is tappable: the download opens from
        // it. The other notices have no action and ignore the tap.
        HoverHandler { cursorShape: root.toastAction ? Qt.PointingHandCursor : Qt.ArrowCursor }
        TapHandler {
            enabled: root.toastAction !== null
            onTapped: {
                const fn = root.toastAction
                root.toastText = ""
                root.toastAction = null
                toastTimer.stop()
                if (typeof sfx !== "undefined") sfx.play("tap")
                if (typeof fn === "function") fn()
            }
        }

        Text {
            id: toastLabel
            anchors.centerIn: parent
            width: Math.min(root.width - 90, 560)
            text: root.toastText
            color: Sys.text
            font.pixelSize: Theme.font(root.compactUi, Theme.tMd)
            wrapMode: Text.WrapAtWordBoundaryOrAnywhere
            horizontalAlignment: Text.AlignHCenter
            maximumLineCount: 3
            elide: Text.ElideMiddle
        }
    }

    // The Discord OAuth callback is written to a file by the Android
    // activity; this picks it up while Settings is open.
    Timer {
        running: root.settingsOpen && Qt.platform.os === "android"
        interval: 1500
        repeat: true
        onTriggered: {
            if (typeof discord.takeAuthRedirect === "function")
                discord.takeAuthRedirect()
        }
    }

    // ---- Android back: exit prompt -------------------------------------
    // Small centered popup ("Pulsa otra vez para salir"): same surface
    // language as the toast above (Theme.sAlt(Sys.bg, Sys.text) island, mid-size text)
    // but in the middle of the screen so the thumb that just went back
    // can see it. Sized with safe-area margins on both sides so it
    // cannot touch the gesture edges on any phone.
    Rectangle {
        id: backPromptBubble
        visible: root.exitPrompt
        anchors.centerIn: parent
        z: 70
        width: Math.min(backPromptLabel.implicitWidth + 36, root.width - 2 * (Theme.panelMargin + Theme.s5))
        height: backPromptLabel.implicitHeight + 20
        radius: Theme.rMd
        antialiasing: true
        color: Theme.sAlt(Sys.bg, Sys.text)
        border.width: 0
        opacity: visible ? 1 : 0
        Behavior on opacity { NumberAnimation { duration: Theme.fastMs } }
        scale: visible ? 1.0 : 0.94
        Behavior on scale { NumberAnimation { duration: Theme.fastMs } }

        Text {
            id: backPromptLabel
            anchors.centerIn: parent
            text: qsTr("Pulsa otra vez para salir")
            color: Sys.text
            font.pixelSize: Theme.font(root.compactUi, Theme.tMd)
            font.weight: Font.Medium
        }
    }

    // ---- settings panel (full window modal) ------------------------------
    // Settings panel: sections in flat cards, one way of doing each
    // thing. Everything leans on the `Theme` tokens and the `Sys`
    // palette.
    Rectangle {
        id: settingsOverlay
        anchors.fill: parent
        // Above the docks (z 66): on the phone the tab bar and the mini
        // player were drawn OVER the modal, covering its last rows.
        z: 67
        visible: root.settingsOpen
        // Dimmed background (like the rest of the modals): Settings is
        // also ONE more floating island over the shell.
        color: Qt.rgba(0, 0, 0, 0.5)
        opacity: root.settingsOpen ? 1 : 0
        Behavior on opacity { NumberAnimation { duration: Theme.medMs } }

        // Active section sub-view. "" means the index with every section.
        property string activeSection: ""
        // Clave de config del atajo que espera una tecla, o "" si ninguno.
        property string capturing: ""
        readonly property var allSectionModels: [
            { id: "personalizar", t: qsTr("Personalizar ajustes") },
            { id: "cuentas", t: qsTr("Cuentas") },
            { id: "idioma", t: qsTr("Idioma") },
            { id: "apariencia", t: qsTr("Apariencia") },
            { id: "reproduccion", t: qsTr("Reproducción") },
            { id: "atajos", t: qsTr("Atajos") },
            { id: "letras", t: qsTr("Letras") },
            { id: "discord", t: qsTr("Discord") },
            { id: "descargas", t: qsTr("Descargas") }
        ]
        // hiddenSections is filled in Component.onCompleted, so guard it:
        // this binding is evaluated before that on first construction.
        property var hiddenSnapshot: (root.hiddenSections || [])
        property var sectionModels: {
            const hidden = hiddenSnapshot || []
            return allSectionModels.filter(function(s) {
                if (hidden.indexOf(s.id) >= 0)
                    return false
                // Keyboard shortcuts do not exist on a phone.
                if (root.isPhone && s.id === "atajos")
                    return false
                return true
            })
        }
        function sectionShown(id) {
            if (root.isSectionHidden(id))
                return false
            return activeSection === "" || activeSection === id
        }
        function sectionTitle(id) {
            for (var i = 0; i < sectionModels.length; ++i)
                if (sectionModels[i].id === id)
                    return sectionModels[i].t
            return ""
        }
        // Leave every entry through the index; the next open starts clean.
        onVisibleChanged: {
            if (!visible) {
                activeSection = ""
                // Closing mid-capture must release the shortcut grab.
                capturing = ""
                if (settingsScroll) settingsScroll.contentY = 0
            } else {
                root.refreshCachedCount()
            }
        }

        // Blocks the click towards the shell while Settings is open.
        MouseArea { anchors.fill: parent }

        // Captures the next key press while a shortcut button waits.
        Item {
            id: keyCapture
            objectName: "shortcutKeyCapture"
            focus: settingsOverlay.capturing !== ""
            Keys.onPressed: {
                if (settingsOverlay.capturing === "")
                    return
                event.accepted = true
                if (event.key === Qt.Key_Escape) {
                    settingsOverlay.capturing = ""
                    return
                }
                const seq = root.sequenceFromKeyEvent(event)
                if (seq !== "") {
                    root.setShortcut(settingsOverlay.capturing, seq)
                    settingsOverlay.capturing = ""
                }
            }
        }
        onCapturingChanged: {
            if (settingsOverlay.capturing !== "")
                keyCapture.forceActiveFocus()
        }
        // Closing the overlay mid-capture used to leave capturing set: L,
        // Q and F11 stayed disabled and the next keystroke was stored as a
        // shortcut without the user asking for it.

        // ---- reusable panel components -------------------------
        // Section card: discreet title + surface with a 1 px border.
        component SettingSection: ColumnLayout {
            id: sec
            property string title: ""
            property string sectionId: ""
            default property alias content: body.data
            Layout.fillWidth: true
            spacing: Theme.spacing(root.compactUi, Theme.s3)

            Text {
                Layout.fillWidth: true
                text: sec.title.toUpperCase()
                color: Theme.tSub(Sys.bg, Sys.text)
                font.pixelSize: Theme.font(root.compactUi, Theme.tMd)
                font.weight: Font.DemiBold
                font.letterSpacing: 1.0
            }
            Rectangle {
                Layout.fillWidth: true
                implicitHeight: body.implicitHeight + Theme.s4 * 2
                radius: Theme.radiusCard(Sys.interfaceStyle)
                antialiasing: true
                // A shade lighter than the island, so the card reads as a
                // card on top of it (like the rest of the app). The Lotus
                // violet tint on this card was removed: it made the whole
                // settings panel read as purple.
                color: Theme.sAlt(Sys.bg, Sys.text)
                // The same faint edge as the islands: the hierarchy is
                // marked by the air, not by a hard line.
                border.width: 1
                border.color: Theme.alpha(Sys.text, Theme.panelBorderAlpha)

                ColumnLayout {
                    id: body
                    anchors.fill: parent
                    anchors.margins: Theme.s4
                    spacing: Theme.spacing(root.compactUi, Theme.s4)
                }
            }
        }

        // Row: label + description on the left, control on the right.
        component SettingRow: RowLayout {
            id: row
            property string label: ""
            property string desc: ""
            default property alias control: slot.data
            Layout.fillWidth: true
            // Rows grow with their description: on a phone a fixed height
            // cut the second line and the whole panel looked misaligned.
            Layout.minimumHeight: Theme.rowH
            spacing: Theme.spacing(root.compactUi, Theme.s4)

            ColumnLayout {
                Layout.fillWidth: true
                Layout.alignment: Qt.AlignVCenter
                spacing: Theme.spacing(root.compactUi, Theme.s1)
                Text {
                    Layout.fillWidth: true
                    text: row.label
                    color: Sys.text
                    font.pixelSize: Theme.font(root.compactUi, Theme.tMd)
                    font.weight: Font.DemiBold
                    elide: Text.ElideRight
                }
                Text {
                    Layout.fillWidth: true
                    visible: row.desc !== ""
                    text: row.desc
                    color: Theme.tDim(Sys.bg, Sys.text)
                    font.pixelSize: Theme.font(root.compactUi, Theme.tSm)
                    wrapMode: Text.WordWrap
                    maximumLineCount: 2
                }
            }
            RowLayout {
                id: slot
                Layout.alignment: Qt.AlignRight | Qt.AlignVCenter
                spacing: Theme.spacing(root.compactUi, Theme.s2)
            }
        }

        // Block: label + description on top and the control full width
        // below.
        component SettingBlock: ColumnLayout {
            id: blk
            property string label: ""
            property string desc: ""
            default property alias content: inner.data
            Layout.fillWidth: true
            spacing: Theme.spacing(root.compactUi, Theme.s3)

            ColumnLayout {
                Layout.fillWidth: true
                spacing: Theme.spacing(root.compactUi, Theme.s1)
                Text {
                    Layout.fillWidth: true
                    text: blk.label
                    color: Sys.text
                    font.pixelSize: Theme.font(root.compactUi, Theme.tMd)
                    font.weight: Font.DemiBold
                    elide: Text.ElideRight
                }
                Text {
                    Layout.fillWidth: true
                    visible: blk.desc !== ""
                    text: blk.desc
                    color: Theme.tDim(Sys.bg, Sys.text)
                    font.pixelSize: Theme.font(root.compactUi, Theme.tSm)
                    wrapMode: Text.WordWrap
                    maximumLineCount: 2
                }
            }
            RowLayout {
                id: inner
                Layout.fillWidth: true
                spacing: Theme.spacing(root.compactUi, Theme.s2)
            }
        }

        // Fila de atajo: botón que espera una tecla y botón de restaurar.
        component ShortcutRow: SettingRow {
            id: srow
            property string configKey: ""
            desc: qsTr("Por defecto: %1").arg(root.shortcutDefault(srow.configKey))
            GhostButton {
                text: settingsOverlay.capturing === srow.configKey
                      ? qsTr("Pulsa una tecla…")
                      : root.shortcutValue(srow.configKey)
                onClicked: {
                    settingsOverlay.capturing = settingsOverlay.capturing === srow.configKey
                                                ? "" : srow.configKey
                }
            }
            GhostButton {
                text: qsTr("Restaurar")
                enabled: root.shortcutValue(srow.configKey) !== root.shortcutDefault(srow.configKey)
                onClicked: root.setShortcut(srow.configKey, root.shortcutDefault(srow.configKey))
            }
        }

        // Switch style: track + knob, accent when it is on.
        component Toggle: Rectangle {
            id: tg
            property bool checked: false
            signal toggled()
            width: 40
            height: 22
            radius: Theme.rPill
            antialiasing: true
            color: tg.checked ? Theme.accentOn(Sys.accent, Sys.bg) : Theme.mix(Sys.surface, Sys.text, 0.16)
            Behavior on color { ColorAnimation { duration: Theme.fastMs } }

            Rectangle {
                width: 18
                height: 18
                radius: Theme.rPill
                antialiasing: true
                color: Theme.onAccent(Sys.accent)
                anchors.verticalCenter: parent.verticalCenter
                x: tg.checked ? parent.width - width - 3 : 3
                Behavior on x { NumberAnimation { duration: Theme.fastMs } }
            }
            MouseArea {
                anchors.fill: parent
                hoverEnabled: true
                cursorShape: Qt.PointingHandCursor
                onClicked: {
                    root.tapPop(tg, 1.14)
                    if (typeof sfx !== "undefined") sfx.play("toggle")
                    tg.toggled()
                }
            }
        }

        // Single choice chip.
        component Chip: Rectangle {
            id: ch
            property string text: ""
            property bool selected: false
            signal picked()
            implicitWidth: chLabel.implicitWidth + Theme.pillHPad * 2
            height: Theme.pillH
            radius: Theme.rPill
            antialiasing: true
            scale: 1.0
            color: ch.selected ? Sys.accentDim
                               : (chHover.containsMouse ? Theme.hover(Sys.surface) : "transparent")
            Behavior on scale { NumberAnimation { duration: Theme.animMs(Theme.touch ? 0 : Theme.fastMs); easing.type: Easing.OutCubic } }
            Behavior on color { ColorAnimation { duration: Theme.fastMs } }

            Text {
                id: chLabel
                anchors.centerIn: parent
                text: ch.text
                color: ch.selected ? Sys.accent
                                   : (chHover.containsMouse ? Sys.text : Theme.tDim(Sys.bg, Sys.text))
                font.pixelSize: Theme.font(root.compactUi, Theme.tSm)
                font.weight: ch.selected ? Font.DemiBold : Font.Normal
                elide: Text.ElideRight
            }
            MouseArea {
                id: chHover
                anchors.fill: parent
                hoverEnabled: true
                cursorShape: Qt.PointingHandCursor
                onEntered: if (!Theme.touch) ch.scale = 1.05
                onExited: ch.scale = 1.0
                onPressed: ch.scale = 0.96
                onReleased: ch.scale = chHover.containsMouse && !Theme.touch ? 1.05 : 1.0
                onClicked: {
                    root.tapPop(ch, 1.14)
                    if (typeof sfx !== "undefined") sfx.play("toggle")
                    ch.picked()
                }
            }
        }

        // Text field with label and placeholder.
        component Field: ColumnLayout {
            id: fld
            property string label: ""
            property string placeholder: ""
            property bool password: false
            property alias text: input.text
            spacing: Theme.spacing(root.compactUi, Theme.s1)

            Text {
                visible: fld.label !== ""
                text: fld.label
                color: Theme.tDim(Sys.bg, Sys.text)
                font.pixelSize: Theme.font(root.compactUi, Theme.tXs)
            }
            Rectangle {
                Layout.fillWidth: true
                height: 34
                radius: Theme.rMd
                antialiasing: true
                color: Sys.bg
                border.width: 1
                border.color: input.activeFocus ? Theme.accentOn(Sys.accent, Sys.bg) : Theme.line(Sys.bg, Sys.text)
                Behavior on border.color { ColorAnimation { duration: Theme.fastMs } }

                TextInput {
                    id: input
                    anchors.fill: parent
                    anchors.leftMargin: Theme.s3
                    anchors.rightMargin: Theme.s3
                    verticalAlignment: Text.AlignVCenter
                    color: Sys.text
                    font.pixelSize: Theme.font(root.compactUi, Theme.tMd)
                    clip: true
                    echoMode: fld.password ? TextInput.Password : TextInput.Normal
                }
                Text {
                    visible: input.text.length === 0
                    anchors.fill: parent
                    anchors.leftMargin: Theme.s3
                    verticalAlignment: Text.AlignVCenter
                    text: fld.placeholder
                    color: Theme.tDim(Sys.bg, Sys.text)
                    font.pixelSize: Theme.font(root.compactUi, Theme.tSm)
                }
            }
        }

        // Primary button (accent).
        component PrimaryButton: Rectangle {
            id: pb
            property string text: ""
            signal clicked()
            implicitWidth: pbLabel.implicitWidth + Theme.s5
            height: 36
            radius: Theme.rPill
            antialiasing: true
            color: pbHover.containsMouse ? Theme.active(Sys.accent) : Sys.accent
            scale: 1.0
            Behavior on scale { NumberAnimation { duration: Theme.animMs(Theme.touch ? 0 : Theme.fastMs); easing.type: Easing.OutCubic } }
            Behavior on color { ColorAnimation { duration: Theme.fastMs } }

            Text {
                id: pbLabel
                anchors.centerIn: parent
                text: pb.text
                color: Theme.onAccent(Sys.accent)
                font.pixelSize: Theme.font(root.compactUi, Theme.tMd)
                font.weight: Font.DemiBold
            }
            MouseArea {
                id: pbHover
                anchors.fill: parent
                hoverEnabled: true
                cursorShape: Qt.PointingHandCursor
                onEntered: if (!Theme.touch) pb.scale = 1.05
                onExited: pb.scale = 1.0
                onPressed: pb.scale = 0.96
                onReleased: pb.scale = pbHover.containsMouse && !Theme.touch ? 1.05 : 1.0
                onClicked: {
                    root.tapPop(pb, 1.12)
                    if (typeof sfx !== "undefined") sfx.play("tap")
                    pb.clicked()
                }
            }
        }

        // Secondary button; `danger` tints it red for destructive
        // actions.
        component GhostButton: Rectangle {
            id: gb
            property string text: ""
            property bool danger: false
            signal clicked()
            implicitWidth: gbLabel.implicitWidth + Theme.s4
            height: 34
            radius: Theme.rPill
            antialiasing: true
            scale: 1.0
            color: gbHover.containsMouse
                   ? (gb.danger ? Theme.alpha(Sys.danger, 0.12) : Theme.hover(Theme.sAlt(Sys.bg, Sys.text)))
                   : (gb.danger ? Theme.alpha(Sys.danger, 0.12) : Theme.sAlt(Sys.bg, Sys.text))
            Behavior on scale { NumberAnimation { duration: Theme.animMs(Theme.touch ? 0 : Theme.fastMs); easing.type: Easing.OutCubic } }
            Behavior on color { ColorAnimation { duration: Theme.fastMs } }

            Text {
                id: gbLabel
                anchors.centerIn: parent
                text: gb.text
                color: gb.danger
                       ? Sys.danger
                       : (gbHover.containsMouse ? Theme.accentOn(Sys.accent, Sys.bg) : Sys.text)
                font.pixelSize: Theme.font(root.compactUi, Theme.tMd)
                font.weight: Font.DemiBold
            }
            MouseArea {
                id: gbHover
                anchors.fill: parent
                hoverEnabled: true
                cursorShape: Qt.PointingHandCursor
                onEntered: if (!Theme.touch) gb.scale = 1.05
                onExited: gb.scale = 1.0
                onPressed: gb.scale = 0.96
                onReleased: gb.scale = gbHover.containsMouse && !Theme.touch ? 1.05 : 1.0
                onClicked: {
                    root.tapPop(gb, 1.12)
                    if (typeof sfx !== "undefined") sfx.play("tap")
                    gb.clicked()
                }
            }
        }

        // Status badge (list / pending, or session signed in).
        component StatusBadge: Rectangle {
            id: sb
            property bool ok: false
            property string okText: qsTr("Lista")
            property string offText: "Pendiente"
            implicitWidth: sbLabel.implicitWidth + Theme.s3
            height: 20
            radius: 10
            antialiasing: true
            color: sb.ok ? Sys.accentDim : Theme.alpha(Sys.danger, 0.14)

            Text {
                id: sbLabel
                anchors.centerIn: parent
                text: sb.ok ? sb.okText : sb.offText
                color: sb.ok ? Theme.accentOn(Sys.accent, Sys.bg) : Sys.danger
                font.pixelSize: Theme.font(root.compactUi, Theme.tXs)
                font.weight: Font.DemiBold
            }
        }

        // The Settings island: the same rounded surface and the same faint
        // edge as the rest of the shell (the rail, the bar, the panels), but
        // nearly opaque because it is a modal. The content goes on top with
        // its own padding, exactly like the other islands.
        // The rail floats on top (z 66) and is always visible. So that it
        // does not eat the first letters of every label ("Ajustes" came out
        // as "tes"), the island starts to its right, like the artist page.
        readonly property real railInset: root.isPhone ? 0
                                            : sidebar.railWidth + Theme.panelGap

        // Open a dedicated sub-view for one section. An empty id returns to
        // the index, where every section is shown again.
        function openSettingsSection(id) {
            // Un enlace externo (p. ej. importar desde Biblioteca) debe poder
            // abrir una sección oculta: la mostramos de nuevo.
            if (root.isSectionHidden(id))
                root.toggleSectionHidden(id)
            activeSection = id
            settingsScroll.contentY = 0
        }

        Panel {
            id: settingsIsland
            anchors.fill: parent
            anchors.margins: Theme.panelMargin
            anchors.leftMargin: Theme.panelMargin + settingsOverlay.railInset
            radius: Theme.rPanel
            antialiasing: true
            // Opaque: at 0.97 the white title of the page behind bled
            // through and looked like a ghost behind "Ajustes".
            color: Sys.surface
            clipContent: true
            scale: Theme.touch ? 1 : (settingsOverlay.opacity < 1 ? 0.96 : 1)
            Behavior on scale {
                NumberAnimation { duration: Theme.animMs(Theme.fastMs); easing.type: Easing.OutCubic }
            }
            // Leve subida del contenido al abrir Ajustes (opacity ya anima
            // el overlay). En touch se salta el desplazamiento.
            transform: Translate {
                y: settingsOverlay.opacity < 1 && !Theme.touch
                   ? (1 - settingsOverlay.opacity) * Theme.s4 : 0
                Behavior on y {
                    NumberAnimation { duration: Theme.animMs(Theme.medMs); easing.type: Easing.OutCubic }
                }
            }
        }

        ColumnLayout {
            id: settingsLayout
            anchors.fill: parent
            anchors.leftMargin: Theme.panelMargin + Theme.s4
                                 + settingsOverlay.railInset
            anchors.rightMargin: Theme.panelMargin + Theme.s4
            anchors.topMargin: Theme.panelMargin + Theme.s3
            anchors.bottomMargin: Theme.panelMargin + Theme.s3
            spacing: Theme.spacing(root.compactUi, Theme.s3)

            // ---- header -----------------------------------------------
            RowLayout {
                Layout.fillWidth: true
                spacing: Theme.spacing(root.compactUi, Theme.s3)

                Rectangle { // back to the settings index
                    visible: settingsOverlay.activeSection !== ""
                    width: Theme.touch ? 36 : 32
                    height: Theme.touch ? 36 : 32
                    radius: Theme.rMd
                    antialiasing: true
                    color: backMa.containsMouse ? Theme.sAlt(Sys.bg, Sys.text) : "transparent"
                    Behavior on color { ColorAnimation { duration: Theme.fastMs } }
                    Glyph {
                        anchors.centerIn: parent
                        width: Theme.touch ? 18 : 16
                        height: Theme.touch ? 18 : 16
                        kind: "back"
                        color: (backMa.containsMouse || Theme.touch) ? Sys.text : Theme.tDim(Sys.bg, Sys.text)
                    }
                    MouseArea {
                        id: backMa
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: {
                            if (typeof sfx !== "undefined") sfx.play("tap")
                            settingsOverlay.activeSection = ""
                            settingsScroll.contentY = 0
                        }
                    }
                }

                Text {
                    text: settingsOverlay.activeSection === ""
                          ? qsTr("Ajustes")
                          : settingsOverlay.sectionTitle(settingsOverlay.activeSection)
                    color: Sys.text
                    font.pixelSize: Theme.font(root.compactUi, Theme.tXl)
                    font.weight: Font.DemiBold
                    elide: Text.ElideRight
                }
                Item { Layout.fillWidth: true }

                Rectangle { // close
                    width: Theme.touch ? 36 : 32
                    height: Theme.touch ? 36 : 32
                    radius: Theme.rMd
                    antialiasing: true
                    color: closeMa.containsMouse ? Theme.sAlt(Sys.bg, Sys.text) : "transparent"
                    Behavior on color { ColorAnimation { duration: Theme.fastMs } }
                    Glyph {
                        anchors.centerIn: parent
                        width: Theme.touch ? 18 : 16
                        height: Theme.touch ? 18 : 16
                        kind: "x"
                        // Touch has no hover: idle stays bright (the dim
                        // one was unreadable on the phone).
                        color: (closeMa.containsMouse || Theme.touch) ? Sys.text : Theme.tDim(Sys.bg, Sys.text)
                    }
                    MouseArea {
                        id: closeMa
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: {
                            if (typeof sfx !== "undefined") sfx.play("tap")
                            root.settingsOpen = false
                        }
                    }
                }
            }

            // Quick jump: one row of chips, scrolls sideways on a phone.
            Flickable {
                id: settingsQuick
                // Kept on every subview: jump straight to another section.
                Layout.fillWidth: true
                implicitHeight: Theme.pillH + Theme.s1
                Layout.preferredHeight: Theme.pillH + Theme.s1
                contentWidth: settingsQuickRow.implicitWidth
                contentHeight: Theme.pillH
                clip: true
                boundsBehavior: Flickable.StopAtBounds

                Row {
                    id: settingsQuickRow
                    spacing: Theme.spacing(root.compactUi, Theme.s2)
                    Repeater {
                        model: settingsOverlay.sectionModels
                        Chip {
                            width: implicitWidth
                            text: modelData.t
                            selected: settingsOverlay.activeSection === modelData.id
                            onPicked: settingsOverlay.openSettingsSection(modelData.id)
                        }
                    }
                }
            }

            Flickable {
                id: settingsScroll
                Layout.fillWidth: true
                Layout.fillHeight: true
                contentWidth: width
                contentHeight: settingsCol.implicitHeight
                clip: true
                boundsBehavior: Flickable.StopAtBounds

                ColumnLayout {
                    id: settingsCol
                    // An explicit width is required: inside a Flickable a
                    // ColumnLayout has no automatic width and collapsed to
                    // the width of its first child (a 200 px column). Set it
                    // from the viewport; the polish loop was caused by the
                    // OLD Flickable.contentWidth: settingsCol.width binding,
                    // not by this one (contentWidth is back to `width`).
                    width: settingsScroll.width
                    spacing: Theme.spacing(root.compactUi, Theme.s5)

                    // ======================================================
                    // PERSONALIZAR AJUSTES (nunca ocultable)
                    // ======================================================
                    SettingSection {
                        sectionId: "personalizar"
                        visible: settingsOverlay.sectionShown("personalizar")
                        title: qsTr("Personalizar ajustes")

                        SettingBlock {
                            label: qsTr("Secciones visibles")
                            desc: qsTr("Activa solo las secciones que quieras ver en Ajustes")
                            ColumnLayout {
                                Layout.fillWidth: true
                                Repeater {
                                    model: settingsOverlay.allSectionModels.filter(function(s) {
                                        return s.id !== "personalizar"
                                    })
                                    SettingRow {
                                        label: modelData.t
                                        Toggle {
                                            checked: !root.isSectionHidden(modelData.id)
                                            onToggled: root.toggleSectionHidden(modelData.id)
                                        }
                                    }
                                }
                            }
                        }

                        SettingBlock {
                            label: qsTr("Novedades")
                            desc: qsTr("Volver a ver los cambios de esta versión")
                            GhostButton {
                                text: qsTr("Ver novedades de la %1").arg(root.whatsNewVersion)
                                onClicked: {
                                    root.settingsOpen = false
                                    root.whatsNewOpen = true
                                }
                            }
                        }
                    }

                    // ======================================================
                    // ATAJOS
                    // ======================================================
                    SettingSection {
                        sectionId: "atajos"
                        visible: !root.isPhone && settingsOverlay.sectionShown("atajos")
                        title: qsTr("Atajos")

                        ShortcutRow {
                            configKey: "shortcutLyrics"
                            label: qsTr("Alternar letra")
                        }
                        ShortcutRow {
                            configKey: "shortcutQueue"
                            label: qsTr("Cola")
                        }
                        ShortcutRow {
                            configKey: "shortcutFullscreen"
                            label: qsTr("Pantalla completa")
                        }
                        Text {
                            Layout.fillWidth: true
                            text: qsTr("Pulsa el botón y luego una tecla. Escape cancela.")
                            color: Theme.tDim(Sys.bg, Sys.text)
                            font.pixelSize: Theme.font(root.compactUi, Theme.tSm)
                            wrapMode: Text.WordWrap
                        }
                    }

                    // ======================================================
                    // ACCOUNTS
                    // ======================================================
                    SettingSection {
                        sectionId: "cuentas"
                        visible: settingsOverlay.sectionShown("cuentas")
                        title: qsTr("Cuentas")

                        SettingRow {
                            label: qsTr("Estado de las cuentas")
                            Text {
                                Layout.alignment: Qt.AlignRight | Qt.AlignVCenter
                                text: qsTr("YouTube Music: %1 · SoundCloud: %2")
                                      .arg(root.ytmState() === "ok" ? qsTr("conectada") : qsTr("sin sesión"))
                                      .arg(root.sourceState("soundcloud") === "ok" ? qsTr("conectada") : qsTr("sin sesión"))
                                color: Theme.tDim(Sys.bg, Sys.text)
                                font.pixelSize: Theme.font(root.compactUi, Theme.tSm)
                                elide: Text.ElideRight
                            }
                        }

                        Repeater {
                            model: sources.list
                            delegate: ColumnLayout {
                                required property var modelData
                                required property int index
                                Layout.fillWidth: true
                                // Air between the accounts instead of a
                                // dividing line.
                                Layout.topMargin: index > 0 ? Theme.s5 : 0
                                spacing: Theme.spacing(root.compactUi, Theme.s3)

                                RowLayout {
                                    Layout.fillWidth: true
                                    spacing: Theme.spacing(root.compactUi, Theme.s2)
                                    Text {
                                        text: modelData.name
                                        color: Sys.text
                                        font.pixelSize: Theme.font(root.compactUi, Theme.tMd)
                                        font.weight: Font.DemiBold
                                    }
                                    StatusBadge {
                                        ok: modelData.status === "ready"
                                    }
                                    Item { Layout.fillWidth: true }
                                }

                                // ---- YouTube Music (Google sign in) ------
                                Text {
                                    Layout.fillWidth: true
                                    visible: modelData.id === "ytm"
                                    text: qsTr("Inicia sesión con Google y sincroniza tus «Me gusta».")
                                    color: Theme.tDim(Sys.bg, Sys.text)
                                    font.pixelSize: Theme.font(root.compactUi, Theme.tSm)
                                    elide: Text.ElideRight
                                }

                                RowLayout { // session signed in
                                    Layout.fillWidth: true
                                    spacing: Theme.spacing(root.compactUi, Theme.s2)
                                    visible: modelData.id === "ytm" && root.ytmState() === "ok"
                                    StatusBadge { ok: true; okText: qsTr("Sesión iniciada") }
                                    GhostButton {
                                        text: qsTr("Sincronizar Me gusta")
                                        onClicked: {
                                            if (typeof sfx !== "undefined") sfx.play("tap")
                                            catalog.syncLiked()
                                        }
                                    }
                                    GhostButton {
                                        text: qsTr("Cerrar sesión")
                                        danger: true
                                        onClicked: {
                                            if (typeof sfx !== "undefined") sfx.play("tap")
                                            catalog.logoutYTM()
                                        }
                                    }
                                    Item { Layout.fillWidth: true }
                                }

                                PrimaryButton { // sign in
                                    visible: modelData.id === "ytm"
                                             && (root.ytmState() === "" || root.ytmState() === "nologin")
                                    text: qsTr("Iniciar sesión con Google")
                                    onClicked: {
                                        if (typeof sfx !== "undefined") sfx.play("tap")
                                        root.ytmLogin()
                                    }
                                }

                                ColumnLayout { // waiting for the sign in
                                    Layout.fillWidth: true
                                    spacing: Theme.spacing(root.compactUi, Theme.s2)
                                    visible: modelData.id === "ytm" && root.ytmState() === "waiting"

                                    RowLayout {
                                        Layout.fillWidth: true
                                        spacing: Theme.spacing(root.compactUi, Theme.s3)
                                        Item { // spinning indicator (only with the panel open)
                                            width: 18
                                            height: 18
                                            Rectangle {
                                                width: 2
                                                height: 8
                                                radius: 1
                                                antialiasing: true
                                                color: Sys.accent
                                                anchors.top: parent.top
                                                anchors.topMargin: 1
                                                anchors.horizontalCenter: parent.horizontalCenter
                                            }
                                            RotationAnimator on rotation {
                                                from: 0
                                                to: 360
                                                duration: 900
                                                loops: Animation.Infinite
                                                running: root.settingsOpen
                                                         && root.ytmState() === "waiting"
                                            }
                                        }
                                        Text {
                                            Layout.fillWidth: true
                                            text: qsTr("Esperando a que inicies sesión en la ventana de Google…")
                                            color: Sys.text
                                            font.pixelSize: Theme.font(root.compactUi, Theme.tMd)
                                            elide: Text.ElideRight
                                        }
                                        GhostButton {
                                            text: qsTr("Cancelar")
                                            danger: true
                                            onClicked: {
                                                if (typeof sfx !== "undefined") sfx.play("tap")
                                                catalog.logoutYTM()
                                            }
                                        }
                                    }
                                }

                                ColumnLayout { // error
                                    Layout.fillWidth: true
                                    spacing: Theme.spacing(root.compactUi, Theme.s2)
                                    visible: modelData.id === "ytm" && root.ytmState() === "error"

                                    Text {
                                        Layout.fillWidth: true
                                        text: root.ytmError()
                                        color: Sys.danger
                                        font.pixelSize: Theme.font(root.compactUi, Theme.tSm)
                                        wrapMode: Text.WordWrap
                                    }
                                    PrimaryButton {
                                        text: qsTr("Reintentar")
                                        onClicked: {
                                            if (typeof sfx !== "undefined") sfx.play("tap")
                                            root.ytmLogin()
                                        }
                                    }
                                }

                                // ---- SoundCloud (public access) -----------
                                Text {
                                    Layout.fillWidth: true
                                    visible: modelData.id === "soundcloud"
                                    text: qsTr("Acceso público, sin necesidad de cuenta.")
                                    color: Theme.tDim(Sys.bg, Sys.text)
                                    font.pixelSize: Theme.font(root.compactUi, Theme.tSm)
                                    elide: Text.ElideRight
                                }

                            }
                        }
                    }

                    // LAST.FM SCROBBLING
                    // ======================================================
                    SettingSection {
                        sectionId: "cuentas"
                        title: qsTr("Last.fm")
                        visible: settingsOverlay.sectionShown("cuentas")

                        ColumnLayout {
                            id: lastfmPane
                            Layout.fillWidth: true
                            spacing: Theme.spacing(root.compactUi, Theme.s3)
                            property string status: ""

                            Text {
                                Layout.fillWidth: true
                                text: qsTr("Las canciones se envían a Last.fm cuando terminen o se cambie de pista.")
                                color: Theme.tDim(Sys.bg, Sys.text)
                                font.pixelSize: Theme.font(root.compactUi, Theme.tSm)
                                wrapMode: Text.WordWrap
                            }

                            Field {
                                id: lfmUser
                                Layout.fillWidth: true
                                label: qsTr("Usuario")
                                placeholder: "username"
                                Component.onCompleted: text = lastfm.username
                            }
                            Field {
                                id: lfmKey
                                Layout.fillWidth: true
                                label: qsTr("API key")
                                Component.onCompleted: text = lastfm.apiKey
                            }
                            Field {
                                id: lfmSecret
                                Layout.fillWidth: true
                                label: qsTr("Secret")
                                password: true
                                Component.onCompleted: text = lastfm.secret
                            }
                            Field {
                                id: lfmPass
                                Layout.fillWidth: true
                                label: qsTr("Contraseña")
                                password: true
                            }

                            RowLayout {
                                Layout.fillWidth: true
                                spacing: Theme.spacing(root.compactUi, Theme.s2)
                                PrimaryButton {
                                    text: qsTr("Conectar")
                                    enabled: lfmUser.text.length > 0 && lfmKey.text.length > 0
                                             && lfmSecret.text.length > 0 && lfmPass.text.length > 0
                                    onClicked: {
                                        if (typeof sfx !== "undefined") sfx.play("tap")
                                        lastfm.authenticate(lfmUser.text, lfmPass.text,
                                                            lfmKey.text, lfmSecret.text)
                                        lfmPass.text = ""
                                    }
                                }
                                Item { Layout.fillWidth: true }
                                Text {
                                    text: lastfm.authenticated ? qsTr("Conectado") : qsTr("Sin conectar")
                                    color: lastfm.authenticated ? Sys.accent : Theme.tDim(Sys.bg, Sys.text)
                                    font.pixelSize: Theme.font(root.compactUi, Theme.tSm)
                                }
                            }

                            SettingRow {
                                label: qsTr("Scrobble activado")
                                desc: qsTr("Envía las pistas reproducidas a Last.fm")
                                Toggle {
                                    checked: lastfm.enabled
                                    onToggled: {
                                        if (typeof sfx !== "undefined") sfx.play("toggle")
                                        lastfm.enabled = !lastfm.enabled
                                        root.toast(qsTr("Guardado en la configuración"))
                                    }
                                }
                            }

                            Text {
                                Layout.fillWidth: true
                                visible: lastfmPane.status.length > 0
                                text: lastfmPane.status
                                color: Sys.text
                                font.pixelSize: Theme.font(root.compactUi, Theme.tSm)
                                wrapMode: Text.WordWrap
                            }
                            Connections {
                                target: lastfm
                                function onStatus(msg) { lastfmPane.status = msg }
                            }
                        }
                    }

                   // SPOTIFY PLAYLIST IMPORT
                    // ======================================================
                    SettingSection {
                        sectionId: "cuentas"
                        title: qsTr("Importar playlist de Spotify")
                        visible: settingsOverlay.sectionShown("cuentas")

                        ColumnLayout {
                            id: spotifyImportPane
                            Layout.fillWidth: true
                            spacing: Theme.spacing(root.compactUi, Theme.s3)
                            property string importStatus: ""
                            property bool importBusy: false

                            Text {
                                Layout.fillWidth: true
                                text: qsTr("Pega un enlace público de playlist de Spotify y se creará la lista equivalente en YouTube Music.")
                                color: Theme.tDim(Sys.bg, Sys.text)
                                font.pixelSize: Theme.font(root.compactUi, Theme.tSm)
                                wrapMode: Text.WordWrap
                            }
                            RowLayout {
                                Layout.fillWidth: true
                                spacing: Theme.spacing(root.compactUi, Theme.s2)
                                Field {
                                    id: spotifyImportUrl
                                    Layout.fillWidth: true
                                    label: qsTr("Enlace de la playlist")
                                    placeholder: "https://open.spotify.com/playlist/…"
                                }
                                PrimaryButton {
                                    text: qsTr("Importar")
                                    enabled: !spotifyImportPane.importBusy
                                    onClicked: {
                                        if (typeof sfx !== "undefined") sfx.play("tap")
                                        const u = spotifyImportUrl.text.trim()
                                        if (u === "") {
                                            root.toast(qsTr("Pega un enlace de playlist de Spotify"))
                                            return
                                        }
                                        spotifyImportPane.importBusy = true
                                        spotifyImportPane.importStatus = qsTr("Importando…")
                                        catalog.importSpotifyPlaylist(u)
                                    }
                                }
                            }
                            Text {
                                Layout.fillWidth: true
                                visible: spotifyImportPane.importStatus !== ""
                                text: spotifyImportPane.importStatus
                                color: Sys.text
                                font.pixelSize: Theme.font(root.compactUi, Theme.tSm)
                                wrapMode: Text.WordWrap
                            }
                            Connections {
                                target: catalog
                                function onSpotifyImportDone(ok, message, count) {
                                    spotifyImportPane.importBusy = false
                                    spotifyImportPane.importStatus = message || ""
                                    root.toast(message)
                                    if (ok) spotifyImportUrl.text = ""
                                }
                            }
                        }
                    }

                    // SPOTIFY LIKED SONGS IMPORT
                    // ======================================================
                    SettingSection {
                        sectionId: "cuentas"
                        title: qsTr("Importar «Me gusta» de Spotify")
                        visible: settingsOverlay.sectionShown("cuentas")

                        ColumnLayout {
                            id: spotifyLikedPane
                            Layout.fillWidth: true
                            spacing: Theme.spacing(root.compactUi, Theme.s3)
                            property string importStatus: ""
                            property bool importBusy: false
                            property int importDone: 0
                            property int importTotal: 0

                            Text {
                                Layout.fillWidth: true
                                text: qsTr("1) En Spotify: Ajustes > Privacidad > Exportar datos.")
                                      + "\n" + qsTr("2) Del ZIP de «Datos de la cuenta», extrae YourLibrary.json (no sirve el de historial de escuchas).")
                                      + "\n" + qsTr("3) Copia ese JSON al teléfono y elígelo aquí: tus canciones guardadas se marcarán en YouTube Music.")
                                color: Theme.tDim(Sys.bg, Sys.text)
                                font.pixelSize: Theme.font(root.compactUi, Theme.tSm)
                                wrapMode: Text.WordWrap
                            }
                            PrimaryButton {
                                text: qsTr("Elegir archivo")
                                enabled: !spotifyLikedPane.importBusy
                                onClicked: {
                                    if (typeof sfx !== "undefined") sfx.play("tap")
                                    spotifyLikedDialog.open()
                                }
                            }
                            Text {
                                Layout.fillWidth: true
                                visible: spotifyLikedPane.importStatus !== ""
                                text: spotifyLikedPane.importStatus
                                      + (spotifyLikedPane.importTotal > 0
                                         ? "  " + spotifyLikedPane.importDone
                                           + "/" + spotifyLikedPane.importTotal
                                         : "")
                                color: Sys.text
                                font.pixelSize: Theme.font(root.compactUi, Theme.tSm)
                                wrapMode: Text.WordWrap
                            }
                            Rectangle {
                                Layout.fillWidth: true
                                Layout.preferredHeight: 6
                                radius: 3
                                visible: spotifyLikedPane.importBusy
                                         && spotifyLikedPane.importTotal > 0
                                color: Theme.alpha(Sys.text, 0.12)
                                Rectangle {
                                    width: parent.width * (spotifyLikedPane.importDone
                                        / Math.max(1, spotifyLikedPane.importTotal))
                                    height: parent.height
                                    radius: parent.radius
                                    color: Sys.accent
                                    Behavior on width {
                                        NumberAnimation { duration: Theme.fastMs }
                                    }
                                }
                            }
                            FileDialog {
                                id: spotifyLikedDialog
                                title: qsTr("Elegir YourLibrary.json de Spotify")
                                nameFilters: [qsTr("JSON de Spotify (*.json)")]
                                onAccepted: {
                                    // Keep content:// URIs intact: C++ stages
                                    // them into the app cache. Only file://
                                    // needs stripping on desktop.
                                    let path = selectedFile.toString()
                                    if (path.startsWith("file://"))
                                        path = path.replace("file://", "")
                                    spotifyLikedPane.importBusy = true
                                    spotifyLikedPane.importDone = 0
                                    spotifyLikedPane.importTotal = 0
                                    spotifyLikedPane.importStatus = qsTr("Importando Me gusta…")
                                    catalog.importLikedFromSpotify(path)
                                }
                            }
                            Connections {
                                target: catalog
                                function onSpotifyLikedProgress(done, total) {
                                    spotifyLikedPane.importDone = done
                                    spotifyLikedPane.importTotal = total
                                }
                                function onSpotifyLikedDone(ok, message, count) {
                                    spotifyLikedPane.importBusy = false
                                    spotifyLikedPane.importDone = count
                                    spotifyLikedPane.importStatus = message || ""
                                    root.toast(message)
                                }
                            }
                        }
                    }

                    // ======================================================
                    // LANGUAGE
                    // ======================================================
                    SettingSection {
                        title: qsTr("Idioma")
                        sectionId: "idioma"
                        visible: settingsOverlay.sectionShown("idioma")

                        SettingBlock {
                            label: qsTr("Idioma de la app")
                            desc: qsTr("Se aplica al momento, sin reiniciar. «Sistema» sigue el idioma del móvil o del ordenador.")
                            // Dropdown trigger: current choice on the left,
                            // a chevron on the right. Tap opens the app's
                            // context menu with one checkmarked entry per
                            // language (the same menu every other picker uses).
                            Rectangle {
                                id: langCombo
                                Layout.fillWidth: true
                                height: Theme.pillH
                                radius: Theme.rMd
                                antialiasing: true
                                color: langHover.containsMouse
                                       ? Theme.hover(Theme.sAlt(Sys.bg, Sys.text))
                                       : Theme.sAlt(Sys.bg, Sys.text)
                                border.width: 1
                                border.color: Theme.alpha(Sys.text, 0.10)
                                Behavior on color { ColorAnimation { duration: Theme.fastMs } }

                                Text {
                                    anchors.left: parent.left
                                    anchors.leftMargin: Theme.s3
                                    anchors.right: langChevron.left
                                    anchors.rightMargin: Theme.s2
                                    anchors.verticalCenter: parent.verticalCenter
                                    text: root.languageLabel(lang.language)
                                    color: Sys.text
                                    font.pixelSize: Theme.font(root.compactUi, Theme.tMd)
                                    font.weight: Font.DemiBold
                                    elide: Text.ElideRight
                                }
                                Glyph {
                                    id: langChevron
                                    anchors.right: parent.right
                                    anchors.rightMargin: Theme.s3
                                    anchors.verticalCenter: parent.verticalCenter
                                    width: 14
                                    height: 14
                                    kind: "chevron-down"
                                    color: Theme.tDim(Sys.bg, Sys.text)
                                }
                                MouseArea {
                                    id: langHover
                                    anchors.fill: parent
                                    hoverEnabled: true
                                    cursorShape: Qt.PointingHandCursor
                                    onClicked: {
                                        if (typeof sfx !== "undefined") sfx.play("tap")
                                        const codes = root.languageCodes()
                                        const items = []
                                        for (let i = 0; i < codes.length; ++i) {
                                            const code = codes[i]
                                            items.push({
                                                label: root.languageLabel(code),
                                                checked: lang.language === code,
                                                action: function() { lang.language = code }
                                            })
                                        }
                                        const p = langCombo.mapToItem(
                                            settingsOverlay, 0,
                                            langCombo.height + Theme.s1)
                                        root.showContextMenu(items, p.x, p.y)
                                    }
                                }
                            }
                        }
                    }

                    // ======================================================
                    // APPEARANCE
                    // ======================================================
                    SettingSection {
                        title: qsTr("Apariencia")
                        sectionId: "apariencia"
                        visible: settingsOverlay.sectionShown("apariencia")

                        SettingBlock {
                            label: qsTr("Interfaz")
                            desc: qsTr("«Lotus» usa el loto como motivo, tarjetas más redondeadas y acentos violetas")
                            Repeater {
                                model: [
                                    { style: "classic", label: qsTr("Clásica") },
                                    { style: "lotus", label: qsTr("Lotus") }
                                ]
                                delegate: Chip {
                                    required property var modelData
                                    Layout.fillWidth: true
                                    text: modelData.label
                                    selected: Sys.interfaceStyle === modelData.style
                                    onPicked: {
                                        Sys.setInterfaceStyle(modelData.style)
                                        root.cfgSet("interfaceStyle", modelData.style)
                                        root.toast(qsTr("Guardado en la configuración"))
                                    }
                                }
                            }
                        }

                        SettingBlock {
                            label: qsTr("Orden de las paginas")
                            desc: qsTr("Pon primero tu pagina favorita en la barra de navegacion")
                            Repeater {
                                model: root.orderedPages()
                                delegate: RowLayout {
                                    required property var modelData
                                    required property int index
                                    Layout.fillWidth: true
                                    spacing: Theme.spacing(root.compactUi, Theme.s2)

                                    Text {
                                        Layout.fillWidth: true
                                        text: modelData === "home" ? qsTr("Inicio")
                                            : (modelData === "search" ? qsTr("Buscar") : qsTr("Biblioteca"))
                                        color: Sys.text
                                        font.pixelSize: Theme.font(root.compactUi, Theme.tMd)
                                        elide: Text.ElideRight
                                    }
                                    GhostButton {
                                        enabled: index > 0
                                        width: 34
                                        onClicked: root.movePage(modelData, -1)
                                        Glyph {
                                            anchors.centerIn: parent
                                            width: 16; height: 16
                                            kind: "arrow-up"
                                            color: Sys.text
                                            opacity: parent.enabled ? 1 : 0.3
                                        }
                                    }
                                    GhostButton {
                                        enabled: index < root.orderedPages().length - 1
                                        width: 34
                                        onClicked: root.movePage(modelData, 1)
                                        Glyph {
                                            anchors.centerIn: parent
                                            width: 16; height: 16
                                            kind: "arrow-down"
                                            color: Sys.text
                                            opacity: parent.enabled ? 1 : 0.3
                                        }
                                    }
                                }
                            }
                        }

                        SettingBlock {
                            label: qsTr("Tema Lotus")
                            desc: qsTr("Color de acento del estilo Lotus")
                            visible: Sys.interfaceStyle === "lotus"
                            Repeater {
                                model: [
                                    { key: "violet", label: qsTr("Violeta") },
                                    { key: "rose", label: qsTr("Rosa") },
                                    { key: "gold", label: qsTr("Dorado") },
                                    { key: "blue", label: qsTr("Azul") }
                                ]
                                delegate: Chip {
                                    required property var modelData
                                    Layout.fillWidth: true
                                    text: modelData.label
                                    selected: Sys.lotusAccent === modelData.key
                                    onPicked: {
                                        Sys.setLotusAccent(modelData.key)
                                        root.cfgSet("lotusAccent", modelData.key)
                                        root.toast(qsTr("Guardado en la configuración"))
                                    }
                                }
                            }
                        }

                        SettingRow {
                            label: qsTr("Seguir el tema del sistema")
                            desc: qsTr("Usa la paleta del escritorio (iNiR/matugen)")
                            Toggle {
                                checked: root.followSys
                                onToggled: {
                                    root.followSys = !root.followSys
                                    root.cfgSet("followSystem", root.followSys ? "true" : "false")
                                    root.toast(qsTr("Guardado en la configuración"))
                                }
                            }
                        }

                        SettingRow {
                            label: qsTr("Interfaz compacta")
                            desc: qsTr("Reduce espaciados y tamaño de fuente un 10% para mostrar más contenido")
                            Toggle {
                                checked: root.compactUi
                                onToggled: {
                                    root.compactUi = !root.compactUi
                                    root.cfgSet("compactUi", root.compactUi ? "true" : "false")
                                    root.toast(qsTr("Guardado en la configuración"))
                                }
                            }
                        }

                        // Wash of the current artwork as background
                        // (Liner style): pseudo blur with no GPU +
                        // frosted islands.
                        SettingRow {
                            // > CINEMA MODE: The wash background is enabled by default.
                            //   If you see a static background in cinema mode, make
                            //   sure this toggle is ON (see below).
                            label: qsTr("Fondo dinámico")
                            desc: qsTr("La portada de la pista tiñe el fondo y esmerila los paneles")
                            Toggle {
                                checked: Sys.dynamicBg
                                onToggled: {
                                    Sys.dynamicBg = !Sys.dynamicBg
                                    root.cfgSet("dynamicBg", Sys.dynamicBg)
                                    if (Sys.dynamicBg && root.currentThumb)
                                        wash.setSource(root.currentThumb)
                                    root.toast(qsTr("Guardado en la configuración"))
                                }
                            }
                        }

                        SettingRow {
                            label: qsTr("Sonidos de interfaz")
                            desc: qsTr("Chasquido al pulsar botones, corazones y ajustes")
                            Toggle {
                                checked: sfx.enabled
                                onToggled: {
                                    sfx.enabled = !sfx.enabled
                                    if (sfx.enabled)
                                        sfx.play("toggle")
                                    root.toast(sfx.enabled ? qsTr("Sonidos activados")
                                                           : qsTr("Sonidos desactivados"))
                                }
                            }
                        }

                        SettingRow {
                            label: qsTr("Color de acento")
                            desc: qsTr("Hexadecimal, por ejemplo #e3bae5")
                            RowLayout {
                                spacing: Theme.spacing(root.compactUi, Theme.s2)
                                Field {
                                    id: accentField
                                    Layout.preferredWidth: 150
                                    placeholder: qsTr("#e3bae5")
                                    text: root.cfgGet("accent")
                                }
                                PrimaryButton {
                                    text: qsTr("Aplicar")
                                    onClicked: {
                                        if (typeof sfx !== "undefined") sfx.play("tap")
                                        const v = accentField.text.trim()
                                        if (!root.hexOk(v)) {
                                            root.toast(qsTr("Color inválido: usa #rrggbb"))
                                            return
                                        }
                                        root.cfgSet("accent", v.charAt(0) === "#" ? v : "#" + v)
                                        Sys.reload()
                                        root.toast(qsTr("Color aplicado"))
                                    }
                                }
                            }
                        }

                        SettingBlock {
                            label: qsTr("Tamaño de la portada")
                            desc: qsTr("Tamaño de la carátula en la barra del reproductor")
                            Repeater {
                                model: [
                                    { mode: 0, label: qsTr("Pequeña") },
                                    { mode: 1, label: qsTr("Normal") },
                                    { mode: 2, label: qsTr("Grande") }
                                ]
                                delegate: Chip {
                                    required property var modelData
                                    Layout.fillWidth: true
                                    text: modelData.label
                                    selected: root.coverSizeMode === modelData.mode
                                    onPicked: {
                                        root.coverSizeMode = modelData.mode
                                        root.cfgSet("coverSizeMode", modelData.mode)
                                        root.toast(qsTr("Guardado en la configuración"))
                                    }
                                }
                            }
                        }

                        SettingBlock {
                            label: qsTr("Vista de Inicio")
                            desc: qsTr("Forma de mostrar las listas en la página de Inicio")
                            Repeater {
                                model: [
                                    { mode: 0, label: qsTr("Cuadrícula") },
                                    { mode: 1, label: qsTr("Lista") }
                                ]
                                delegate: Chip {
                                    required property var modelData
                                    Layout.fillWidth: true
                                    text: modelData.label
                                    selected: root.homeViewMode === modelData.mode
                                    onPicked: {
                                        root.homeViewMode = modelData.mode
                                        root.cfgSet("homeViewMode", modelData.mode)
                                        root.toast(qsTr("Guardado en la configuración"))
                                    }
                                }
                            }
                        }

                        SettingBlock {
                            label: qsTr("Copia de los ajustes")
                            desc: qsTr("Guarda todas tus preferencias en un archivo y restáuralas en otro equipo")
                            GhostButton {
                                text: qsTr("Exportar ajustes")
                                onClicked: {
                                    if (typeof sfx !== "undefined") sfx.play("tap")
                                    const p = (downloads.folder || "")
                                              + "/lotus-tune-ajustes.json"
                                    root.toast(appcfg.exportSettingsFile(p)
                                               ? qsTr("Ajustes exportados a %1").arg(p)
                                               : qsTr("No se pudo exportar los ajustes"))
                                }
                            }
                            GhostButton {
                                text: qsTr("Importar ajustes")
                                onClicked: {
                                    if (typeof sfx !== "undefined") sfx.play("tap")
                                    settingsDialog.open()
                                }
                            }
                        }
                    }

                    // ======================================================
                    // PLAYBACK
                    // ======================================================
                    SettingSection {
                        title: qsTr("Reproducción")
                        sectionId: "reproduccion"
                        visible: settingsOverlay.sectionShown("reproduccion")

                        SettingBlock {
                            label: qsTr("Fuente por defecto")
                            desc: qsTr("Con qué servicio empieza la app")
                            Repeater {
                                model: sources.list
                                delegate: Chip {
                                    required property var modelData
                                    Layout.fillWidth: true
                                    text: modelData.name
                                    selected: sources.activeId === modelData.id
                                    onPicked: {
                                        root.pickSource(modelData.id)
                                        root.cfgSet("defaultSource", modelData.id)
                                        root.toast(qsTr("Guardado en la configuración"))
                                    }
                                }
                            }
                        }

                        SettingBlock {
                            label: qsTr("Calidad de audio")
                            desc: qsTr("Máxima sin recodificar; bájala para ahorrar datos")
                            Repeater {
                                model: [
                                    { id: "max", label: qsTr("Máxima") },
                                    { id: "alta", label: qsTr("Alta") },
                                    { id: "media", label: qsTr("Media") },
                                    { id: "baja", label: qsTr("Baja") }
                                ]
                                delegate: Chip {
                                    required property var modelData
                                    Layout.fillWidth: true
                                    text: modelData.label
                                    selected: player.quality === modelData.id
                                    onPicked: {
                                        player.setQuality(modelData.id)
                                        root.cfgSet("audioQuality", modelData.id)
                                        root.toast(qsTr("Calidad: %1").arg(modelData.label))
                                    }
                                }
                            }
                        }

                        SettingBlock {
                            label: qsTr("Precarga de canciones")
                            desc: qsTr("Cuántas pistas siguientes se preparan. El cambio se aplica al instante: al subir cargarás las nuevas, al bajar conservarás las que ya están listas.")
                            RowLayout {
                                spacing: Theme.spacing(root.compactUi, Theme.s2)
                                Chip {
                                    text: "-"
                                    implicitWidth: height
                                    onPicked: {
                                        root.prefetchCount = Math.max(1, root.prefetchCount - 1)
                                        root.queuePrefetchSave()
                                        root.applyPrefetchCount()
                                    }
                                }
                                Text {
                                    text: root.prefetchCount
                                    color: Sys.text
                                    font.pixelSize: Theme.font(root.compactUi, Theme.tLg)
                                    font.weight: Font.DemiBold
                                    Layout.minimumWidth: 28
                                    horizontalAlignment: Text.AlignHCenter
                                }
                                Chip {
                                    text: "+"
                                    implicitWidth: height
                                    onPicked: {
                                        root.prefetchCount = Math.min(root.isPhone ? 4 : 10, root.prefetchCount + 1)
                                        root.queuePrefetchSave()
                                        root.applyPrefetchCount()
                                    }
                                }
                            }
                        }

                        SettingBlock {
                            label: qsTr("Perfil de reproducción")
                            desc: qsTr("Ecualización: normal, graves, voces o rock. En móvil solo ajusta el volumen")
                            Repeater {
                                model: [
                                    { id: "normal", label: qsTr("Normal") },
                                    { id: "bass", label: qsTr("Graves") },
                                    { id: "vocal", label: qsTr("Voces") },
                                    { id: "rock", label: qsTr("Rock") }
                                ]
                                delegate: Chip {
                                    required property var modelData
                                    Layout.fillWidth: true
                                    text: modelData.label
                                    selected: player.audioProfile === modelData.id
                                    onPicked: {
                                        player.setAudioProfile(modelData.id)
                                        root.cfgSet("audioProfile", modelData.id)
                                        root.toast(qsTr("Perfil: %1").arg(modelData.label))
                                    }
                                }
                            }
                        }

                        // When the queue runs out, YouTube Music plays
                        // the "next song" (a radio seeded with the last
                        // one).
                        SettingRow {
                            label: qsTr("Reproducción automática")
                            desc: qsTr("Al terminar la cola, sigue con canciones parecidas")
                            Toggle {
                                checked: root.autoplayEnabled
                                onToggled: {
                                    root.autoplayEnabled = !root.autoplayEnabled
                                    root.cfgSet("autoplay", root.autoplayEnabled)
                                    if (!root.autoplayEnabled) {
                                        root.autoplayRadioPending = false
                                        root.autoplayRadioSeed = ""
                                        radioWaitTimer.stop()
                                    }
                                }
                            }
                        }

                        SettingBlock {
                            label: qsTr("Al terminar la cola")
                            desc: qsTr("Qué hacer cuando se acaba la última canción")
                            Repeater {
                                model: [
                                    { mode: 0, label: qsTr("Parar") },
                                    { mode: 1, label: qsTr("Repetir cola") },
                                    { mode: 2, label: qsTr("Seguir con radio") }
                                ]
                                delegate: Chip {
                                    required property var modelData
                                    Layout.fillWidth: true
                                    text: modelData.label
                                    selected: root.queueEndMode === modelData.mode
                                    onPicked: {
                                        root.queueEndMode = modelData.mode
                                        root.cfgSet("queueEndMode",
                                                    String(modelData.mode))
                                        root.toast(qsTr("Guardado en la configuración"))
                                    }
                                }
                            }
                        }

                        // Startup: restore the last queue and track (paused)
                        // or always start on Inicio with nothing loaded.
                        SettingRow {
                            label: qsTr("Continuar al abrir")
                            desc: qsTr("Recupera la última cola y la canción en la que estabas")
                            Toggle {
                                checked: root.resumeOnOpen
                                onToggled: {
                                    root.resumeOnOpen = !root.resumeOnOpen
                                    root.cfgSet("resumeOnOpen",
                                                root.resumeOnOpen)
                                }
                            }
                        }

                        SettingBlock {
                            label: qsTr("Apagar la música automáticamente")
                            desc: qsTr("Pausa la reproducción al terminar el tiempo")
                            Repeater {
                                model: [
                                    { min: 0, label: qsTr("Desactivado") },
                                    { min: 15, label: qsTr("15 min") },
                                    { min: 30, label: qsTr("30 min") },
                                    { min: 45, label: qsTr("45 min") },
                                    { min: 60, label: qsTr("60 min") }
                                ]
                                delegate: Chip {
                                    required property var modelData
                                    Layout.fillWidth: true
                                    text: modelData.label
                                    selected: root.sleepTimerMinutes === modelData.min
                                    onPicked: root.setSleepTimer(modelData.min)
                                }
                            }
                        }
                    }

                    // ======================================================
                    // LYRICS
                    // ======================================================
                    SettingSection {
                        title: qsTr("Letras")
                        sectionId: "letras"
                        visible: settingsOverlay.sectionShown("letras")

                        SettingRow {
                            label: qsTr("Letras sincronizadas")
                            desc: qsTr("Busca la letra de cada canción")
                            Toggle {
                                checked: root.lyricsEnabled
                                onToggled: {
                                    root.lyricsEnabled = !root.lyricsEnabled
                                    root.cfgSet("lyricsEnabled", root.lyricsEnabled)
                                    if (!root.lyricsEnabled)
                                        lyrics.clear()
                                    else {
                                        root.lyricsKey = ""
                                        root.fetchLyrics()
                                    }
                                }
                            }
                        }
                        SettingRow {
                            label: qsTr("Letras guardadas: %1").arg(root.cachedCount)
                            desc: qsTr("Letras en la caché del dispositivo")
                            GhostButton {
                                text: qsTr("Borrar todas")
                                onClicked: {
                                    if (typeof sfx !== "undefined") sfx.play("tap")
                                    const n = typeof lyrics.clearAllCachedLyrics === "function"
                                              ? lyrics.clearAllCachedLyrics() : 0
                                    root.refreshCachedCount()
                                    root.toast(n > 0
                                        ? qsTr("Letras borradas (%1)").arg(n)
                                        : qsTr("No hay letras guardadas"))
                                }
                            }
                        }
                        SettingRow {
                            label: qsTr("Saltar canciones sin letra")
                            desc: qsTr("Al terminar, pasa a la siguiente que tenga letra")
                            Toggle {
                                checked: root.skipNoLyrics
                                onToggled: {
                                    root.skipNoLyrics = !root.skipNoLyrics
                                    root.cfgSet("skipNoLyrics", root.skipNoLyrics)
                                }
                            }
                        }
                        SettingRow {
                            label: qsTr("Solo letras guardadas (sin red)")
                            desc: qsTr("Usa solo la letra guardada; no consulta ningún servicio en línea")
                            Toggle {
                                checked: root.offlineOnly
                                onToggled: {
                                    root.offlineOnly = !root.offlineOnly
                                    root.cfgSet("offlineOnly", root.offlineOnly)
                                    lyrics.setOfflineOnly(root.offlineOnly)
                                    root.lyricsKey = ""
                                    root.fetchLyrics()
                                }
                            }
                        }
                        SettingBlock {
                            label: qsTr("Tamaño de letra")
                            desc: qsTr("Tamaño de las líneas en el modo cine; " + root.lyricsSizeText())
                            RowLayout {
                                spacing: Theme.spacing(root.compactUi, Theme.s2)
                                Repeater {
                                    model: [ { d: -2, t: qsTr("−2") },
                                             { d: -1, t: qsTr("−1") },
                                             { d: 0, t: qsTr("Automático") },
                                             { d: 1, t: qsTr("+1") },
                                             { d: 2, t: qsTr("+2") } ]
                                    Chip {
                                        text: modelData.t
                                        selected: Math.round(root.lyricsFontSize) === modelData.d
                                        onPicked: {
                                            root.lyricsFontSize = modelData.d
                                            root.cfgSet("lyricsFontSize", modelData.d)
                                        }
                                    }
                                }
                            }
                        }
                        SettingRow {
                            label: qsTr("Archivo de letra")
                            desc: qsTr("Guarda la letra actual en LRC o carga una desde un archivo")
                            RowLayout {
                                spacing: Theme.spacing(root.compactUi, Theme.s2)
                                GhostButton {
                                    text: qsTr("Importar LRC")
                                    onClicked: {
                                        if (typeof sfx !== "undefined") sfx.play("tap")
                                        lyricsDialog.open()
                                    }
                                }
                                GhostButton {
                                    text: qsTr("Exportar LRC")
                                    onClicked: {
                                        if (typeof sfx !== "undefined") sfx.play("tap")
                                        const name = String(root.currentArtist || "") + " - "
                                                   + String(root.currentTitle || "") + ".lrc"
                                        const p = (downloads.folder || "") + "/" + name.replace(/[\\/:*?"<>|]/g, "_")
                                        root.toast(lyrics.exportLyrics(p)
                                                   ? qsTr("Letra guardada")
                                                   : qsTr("No se pudo guardar la letra"))
                                    }
                                }
                            }
                        }
                        SettingRow {
                            label: qsTr("Karaoke palabra a palabra")
                            desc: qsTr("Enciende cada palabra al cantarla; si no hay tiempos, frase entera")
                            Toggle {
                                checked: root.karaokeWords
                                onToggled: {
                                    root.karaokeWords = !root.karaokeWords
                                    root.cfgSet("karaokeWords", root.karaokeWords)
                                    lyrics.karaoke = root.karaokeWords
                                }
                            }
                        }
                        SettingRow {
                            label: qsTr("Más fuentes de letra")
                            desc: qsTr("Busca también letras con tiempos por palabra en un catálogo adicional")
                            Toggle {
                                checked: root.lyricsLiriqo
                                onToggled: {
                                    root.lyricsLiriqo = !root.lyricsLiriqo
                                    root.cfgSet("lyricsLiriqo", root.lyricsLiriqo)
                                    lyrics.setLiriqoEnabled(root.lyricsLiriqo)
                                    root.lyricsKey = ""
                                    root.fetchLyrics()
                                }
                            }
                        }
                        SettingRow {
                            label: qsTr("Traducir la letra")
                            desc: qsTr("Muestra una traducción debajo de cada frase")
                            Toggle {
                                checked: root.lyricsTranslate
                                onToggled: {
                                    root.lyricsTranslate = !root.lyricsTranslate
                                    root.cfgSet("lyricsTranslate", root.lyricsTranslate)
                                    lyrics.setTranslateTo(root.lyricsTranslate
                                        ? (lang.current === "en" ? "en" : "es") : "")
                                    root.lyricsKey = ""
                                    root.fetchLyrics()
                                }
                            }
                        }
                        SettingRow {
                            label: qsTr("Compensación de tiempo")
                            desc: qsTr("Adelanta (+) o retrasa (−) la letra respecto al audio")
                            RowLayout {
                                spacing: Theme.spacing(root.compactUi, Theme.s2)
                                Text {
                                    text: (root.lyricsOffset > 0 ? "+" : "")
                                          + root.lyricsOffset.toFixed(1) + " s"
                                    color: Math.abs(root.lyricsOffset) > 0.001
                                           ? Theme.accentOn(Sys.accent, Sys.bg) : Theme.tDim(Sys.bg, Sys.text)
                                    font.pixelSize: Theme.font(root.compactUi, Theme.tSm)
                                    font.weight: Font.DemiBold
                                }
                                GhostButton {
                                    text: qsTr("−")
                                    onClicked: {
                                        if (typeof sfx !== "undefined") sfx.play("tap")
                                        root.setLyricsOffset(root.lyricsOffset - 0.1)
                                    }
                                }
                                GhostButton {
                                    text: qsTr("+")
                                    onClicked: {
                                        if (typeof sfx !== "undefined") sfx.play("tap")
                                        root.setLyricsOffset(root.lyricsOffset + 0.1)
                                    }
                                }
                            }
                        }
                        SettingRow {
                            label: qsTr("Letra a pantalla completa")
                            desc: root.isPhone
                                  ? qsTr("Letra a pantalla completa con controles táctiles")
                                  : qsTr("Modo cine de dos columnas; también con L, F o Ctrl+L")
                            GhostButton {
                                text: qsTr("Abrir")
                                onClicked: {
                                    if (typeof sfx !== "undefined") sfx.play("tap")
                                    root.openFullscreenLyrics()
                                }
                            }
                        }
                    }

                    // ======================================================
                    // STORAGE
                    // ======================================================
                    SettingSection {
                        visible: settingsOverlay.sectionShown("")
                        title: qsTr("Almacenamiento")

                        // Breakdown of what the app takes on disk. Downloads
                        // is the folder itself (counted file by file while
                        // the library scans) and the audio cache is the
                        // streaming buffer; the total is the sum of both.
                        SettingRow {
                            label: qsTr("Descargas")
                            desc: downloads.storageSummary
                                  + " · " + downloads.folder
                            RowLayout {
                                spacing: Theme.spacing(root.compactUi, Theme.s2)
                                GhostButton {
                                    text: qsTr("Abrir")
                                    onClicked: {
                                        if (typeof sfx !== "undefined")
                                            sfx.play("tap")
                                        downloads.openFolder()
                                    }
                                }
                                GhostButton {
                                    text: qsTr("Borrar")
                                    onClicked: {
                                        if (typeof sfx !== "undefined")
                                            sfx.play("tap")
                                        root.askConfirm(qsTr("¿Borrar TODAS las descargas? Se eliminan los archivos descargados; no se puede deshacer."),
                                                        qsTr("Borrar todo"), function() {
                                            downloads.removeAll()
                                            root.toast(qsTr("Descargas borradas"))
                                        })
                                    }
                                }
                            }
                        }
                        SettingRow {
                            label: qsTr("Caché de audio")
                            desc: audiocache.summary
                                  + qsTr(" · se borran primero las más antiguas")
                            GhostButton {
                                text: qsTr("Borrar")
                                onClicked: {
                                    const n = audiocache.clear()
                                    if (typeof sfx !== "undefined")
                                        sfx.play("tap")
                                    root.toast(n > 0
                                        ? qsTr("Caché borrada (%1 pistas)").arg(n)
                                        : qsTr("El caché ya estaba vacío"))
                                }
                            }
                        }
                        SettingBlock {
                            label: qsTr("Límite del caché")
                            desc: qsTr("Al pasarse, se eliminan las pistas que hace más tiempo que no suenan")
                            RowLayout {
                                spacing: Theme.spacing(root.compactUi, Theme.s2)
                                Repeater {
                                    model: [ { mb: 512, t: qsTr("512 MB") },
                                             { mb: 1024, t: qsTr("1 GB") },
                                             { mb: 2048, t: qsTr("2 GB") },
                                             { mb: 0, t: qsTr("Sin límite") } ]
                                    Chip {
                                        text: modelData.t
                                        selected: audiocache.limitMB === modelData.mb
                                        onPicked: audiocache.limitMB = modelData.mb
                                    }
                                }
                            }
                        }
                        SettingRow {
                            label: qsTr("Total en disco")
                            desc: qsTr("Descargas + caché de audio")
                            Text {
                                text: Theme.size(audiocache.bytes + downloads.bytes)
                                color: Sys.text
                                font.pixelSize: Theme.font(root.compactUi, Theme.tMd)
                                font.weight: Font.DemiBold
                            }
                        }
                    }

                    // ======================================================
                    // DISCORD
                    // ======================================================
                    SettingSection {
                        title: qsTr("Discord")
                        sectionId: "discord"
                        visible: settingsOverlay.sectionShown("discord")

                        SettingRow {
                            visible: Qt.platform.os !== "android"
                            label: qsTr("Discord Rich Presence")
                            desc: qsTr("Muestra lo que suena en tu perfil")
                            RowLayout {
                                spacing: Theme.spacing(root.compactUi, Theme.s2)
                                Text {
                                    text: discord.connected ? qsTr("Conectado")
                                          : (root.discordEnabled ? qsTr("Sin conexión") : qsTr("Desactivado"))
                                    color: discord.connected ? Theme.accentOn(Sys.accent, Sys.bg) : Theme.tDim(Sys.bg, Sys.text)
                                    font.pixelSize: Theme.font(root.compactUi, Theme.tXs)
                                    font.weight: Font.DemiBold
                                }
                                Toggle {
                                    checked: root.discordEnabled
                                    onToggled: {
                                        root.discordEnabled = !root.discordEnabled
                                        root.cfgSet("discordRpc", root.discordEnabled)
                                        discord.configure(root.discordEnabled, "")
                                    }
                                }
                            }
                        }
                        SettingRow {
                            visible: Qt.platform.os === "android"
                            label: qsTr("Discord Rich Presence")
                            desc: qsTr("Próximamente en Android")
                        }
                    }

                    // ======================================================
                    // DOWNLOADS
                    // ======================================================
                    SettingSection {
                        title: qsTr("Descargas")
                        sectionId: "descargas"
                        visible: settingsOverlay.sectionShown("descargas")

                        SettingBlock {
                            label: qsTr("Calidad de las descargas")
                            desc: qsTr("Compacta es la misma grabación en la mitad de espacio; las demás guardan más bitrate")
                            RowLayout {
                                spacing: Theme.spacing(root.compactUi, Theme.s2)
                                Repeater {
                                    model: [ { id: "max", t: qsTr("Máxima") },
                                             { id: "alta", t: qsTr("Alta") },
                                             { id: "media", t: qsTr("Compacta") },
                                             { id: "baja", t: qsTr("Baja") } ]
                                    Chip {
                                        text: modelData.t
                                        selected: downloads.quality === modelData.id
                                        onPicked: {
                                            if (typeof sfx !== "undefined")
                                                sfx.play("tap")
                                            downloads.quality = modelData.id
                                        }
                                    }
                                }
                            }
                        }

                        SettingBlock {
                            label: qsTr("Velocidad máxima")
                            desc: qsTr("Límite para las descargas; 0 las deja ir a máxima velocidad")
                            RowLayout {
                                spacing: Theme.spacing(root.compactUi, Theme.s2)
                                Repeater {
                                    model: [ { v: 0, t: qsTr("Sin límite") },
                                             { v: 500, t: "500 KB/s" },
                                             { v: 1000, t: "1 MB/s" },
                                             { v: 2000, t: "2 MB/s" } ]
                                    Chip {
                                        text: modelData.t
                                        selected: downloads.speedLimit === modelData.v
                                        onPicked: {
                                            if (typeof sfx !== "undefined")
                                                sfx.play("tap")
                                            downloads.speedLimit = modelData.v
                                        }
                                    }
                                }
                            }
                        }

                        SettingBlock {
                            label: qsTr("Carpeta de descargas")
                            desc: qsTr("Dónde se guardan las canciones descargadas")
                            Rectangle {
                                Layout.fillWidth: true
                                height: 34
                                radius: Theme.rMd
                                antialiasing: true
                                color: Sys.bg
                                border.width: 1
                                border.color: Theme.line(Sys.bg, Sys.text)
                                Text {
                                    anchors.fill: parent
                                    anchors.leftMargin: Theme.s3
                                    anchors.rightMargin: Theme.s3
                                    verticalAlignment: Text.AlignVCenter
                                    text: downloads.folder
                                    color: Theme.tDim(Sys.bg, Sys.text)
                                    font.pixelSize: Theme.font(root.compactUi, Theme.tSm)
                                    elide: Text.ElideMiddle
                                }
                            }
                            GhostButton {
                                text: qsTr("Abrir carpeta")
                                onClicked: {
                                    if (typeof sfx !== "undefined") sfx.play("tap")
                                    downloads.openFolder()
                                }
                            }
                        }

                        SettingBlock {
                            label: qsTr("Actualizaciones")
                            desc: qsTr("Se busca la última versión publicada en el repositorio")
                            // The version goes on its own line: sharing the row
                            // with the two buttons leaves it in zero width on a
                            // phone and it came out unreadable.
                            ColumnLayout {
                                Layout.fillWidth: true
                                spacing: Theme.spacing(root.compactUi, Theme.s2)
                                Text {
                                    Layout.fillWidth: true
                                    text: updates.available
                                          ? qsTr("Hay una versión nueva: %1").arg(updates.latestVersion)
                                          : qsTr("Versión actual: %1").arg(updates.currentVersion)
                                    color: updates.available ? Theme.accentOn(Sys.accent, Sys.bg) : Theme.tDim(Sys.bg, Sys.text)
                                    font.pixelSize: Theme.font(root.compactUi, Theme.tSm)
                                    wrapMode: Text.WordWrap
                                }
                                RowLayout {
                                    spacing: Theme.spacing(root.compactUi, Theme.s2)
                                    GhostButton {
                                        text: qsTr("Buscar actualizaciones")
                                        onClicked: {
                                            if (typeof sfx !== "undefined") sfx.play("tap")
                                            updates.check()
                                        }
                                    }
                                    GhostButton {
                                        // On the desktop the button runs the
                                        // installer (it builds and installs the
                                        // new version); on the phone it opens
                                        // the .apk of the release.
                                        text: Theme.touch ? qsTr("Descargar la versión nueva")
                                                          : qsTr("Actualizar ahora")
                                        visible: updates.available
                                        onClicked: {
                                            if (typeof sfx !== "undefined") sfx.play("tap")
                                            updates.openDownload()
                                        }
                                    }
                                }
                                // Its own line: three buttons in one row do
                                // not fit the width of a phone.
                                RowLayout {
                                    spacing: Theme.spacing(root.compactUi, Theme.s2)
                                    GhostButton {
                                        // For a phone that cannot be looked at
                                        // by hand: the person copies this and
                                        // sends it, and the report says what
                                        // failed (session, helper, lists).
                                        text: qsTr("Copiar diagnóstico")
                                        onClicked: {
                                            if (typeof sfx !== "undefined") sfx.play("tap")
                                            root.copyToClipboard(catalog.diagnostics(),
                                                                 qsTr("Diagnóstico copiado"))
                                        }
                                    }
                                }
                            }
                        }

                        SettingBlock {
                            label: qsTr("Sesión de YouTube Music")
                            desc: qsTr("Cookies de la cuenta: listas privadas y audio en Android. Se pueden exportar e importar.")
                            GhostButton {
                                text: qsTr("Exportar la sesión")
                                onClicked: {
                                    if (typeof sfx !== "undefined") sfx.play("tap")
                                    root.sessionExported = catalog.exportSession(root.sessionPath)
                                    root.toast(root.sessionExported
                                               ? qsTr("Sesión exportada a %1").arg(root.sessionPath)
                                               : qsTr("No se pudo exportar la sesión"))
                                }
                            }
                            GhostButton {
                                text: qsTr("Importar la sesión")
                                onClicked: {
                                    if (typeof sfx !== "undefined") sfx.play("tap")
                                    sessionDialog.open()
                                }
                            }
                        }

                        SettingBlock {
                            label: qsTr("Biblioteca")
                            desc: qsTr("Tus listas e historial. Guárdalos antes de cambiar de equipo o de reinstalar la app.")
                            GhostButton {
                                text: qsTr("Exportar la biblioteca")
                                onClicked: {
                                    if (typeof sfx !== "undefined") sfx.play("tap")
                                    const p = (downloads.folder || "")
                                              + "/lotus-tune-biblioteca.json"
                                    root.toast(catalog.exportLibrary(p)
                                               ? qsTr("Biblioteca exportada a %1").arg(p)
                                               : qsTr("No se pudo exportar la biblioteca"))
                                }
                            }
                            GhostButton {
                                text: qsTr("Importar la biblioteca")
                                onClicked: {
                                    if (typeof sfx !== "undefined") sfx.play("tap")
                                    libraryDialog.open()
                                }
                            }
                            GhostButton {
                                text: qsTr("Exportar historial (CSV)")
                                onClicked: {
                                    if (typeof sfx !== "undefined") sfx.play("tap")
                                    const p = (downloads.folder || "")
                                              + "/lotus-tune-historial.csv"
                                    root.toast(catalog.exportRecentCsv(p)
                                               ? qsTr("Historial exportado a %1").arg(p)
                                               : qsTr("No se pudo exportar el historial"))
                                }
                            }
                        }

                        SettingBlock {
                            label: qsTr("Cola de reproducción")
                            desc: qsTr("Guarda el orden actual de la cola y recupéralo en otro equipo.")
                            GhostButton {
                                text: qsTr("Exportar cola")
                                onClicked: {
                                    if (typeof sfx !== "undefined") sfx.play("tap")
                                    const list = root.toTrackList(queue).map(t => ({
                                        title: t.title, artist: t.artist, url: t.url,
                                        duration: t.duration
                                    }))
                                    const obj = {
                                        app: "lotus-tune",
                                        savedAt: new Date().toISOString(),
                                        index: root.queueIndex,
                                        tracks: list
                                    }
                                    const p = (downloads.folder || "")
                                              + "/lotus-tune-cola.json"
                                    root.toast(appcfg.exportQueueFile(p, JSON.stringify(obj))
                                               ? qsTr("Cola exportada a %1").arg(p)
                                               : qsTr("No se pudo exportar la cola"))
                                }
                            }
                            GhostButton {
                                text: qsTr("Importar cola")
                                onClicked: {
                                    if (typeof sfx !== "undefined") sfx.play("tap")
                                    queueDialog.open()
                                }
                            }
                        }
                    }
                }
            }
        }

        // ---- own scroll indicator -------------------------------
        Rectangle {
            id: settingsBar
            visible: settingsScroll.contentHeight > settingsScroll.height + 1
            width: 3
            radius: 1.5
            antialiasing: true
            color: Sys.accent
            opacity: 0.4
            x: settingsLayout.x + settingsScroll.x + settingsScroll.width - 8
            y: settingsLayout.y + settingsScroll.y
               + Math.max(0, settingsScroll.height - height)
                 * (settingsScroll.contentHeight > settingsScroll.height
                    ? settingsScroll.contentY
                      / (settingsScroll.contentHeight - settingsScroll.height)
                    : 0)
            height: Math.max(24, settingsScroll.height
                             * settingsScroll.height
                             / Math.max(1, settingsScroll.contentHeight))
            Behavior on y { NumberAnimation { duration: Theme.fastMs } }
        }
    }

    // ---- launcher (command palette) ---------------------------------------
    Rectangle {
        id: launcherOverlay
        anchors.fill: parent
        // Like Settings: over the docks, so the results are not hidden
        // behind the playback bar on the phone.
        z: 67
        visible: root.launcherOpen
        color: Qt.rgba(0, 0, 0, 0.45)
        opacity: root.launcherOpen ? 1 : 0
        Behavior on opacity {
            NumberAnimation { duration: Theme.animMs(Theme.fastMs); easing.type: Easing.OutCubic }
        }

        MouseArea { // click outside closes
            anchors.fill: parent
            onClicked: {
                if (typeof sfx !== "undefined") sfx.play("tap")
                root.closeLauncher()
            }
        }

        Rectangle {
            id: launcherPanel
            anchors.centerIn: parent
            width: Math.min(520, root.width - 70)
            height: Math.min(launcherCol.implicitHeight + 18, root.height - 90)
            radius: Theme.rLg
            antialiasing: true
            color: Sys.surface
            border.width: 0
            scale: Theme.touch ? 1 : (root.launcherOpen ? 1 : 0.96)
            Behavior on scale { NumberAnimation { duration: Theme.animMs(Theme.fastMs); easing.type: Easing.OutCubic } }

            // The wheel that is left over (over the field) stays in the
            // panel: it does not drag the list below or the window.
            WheelHandler { onWheel: (event) => { event.accepted = true } }

            ColumnLayout {
                id: launcherCol
                anchors.fill: parent
                anchors.margins: Theme.s2
                spacing: Theme.spacing(root.compactUi, Theme.s2)

                Rectangle { // search bar
                    Layout.fillWidth: true
                    Layout.preferredHeight: 40
                    radius: Theme.rMd
                    antialiasing: true
                    color: Sys.bg
                    border.width: 1
                    border.color: launchInput.activeFocus ? Theme.accentOn(Sys.accent, Sys.bg) : Theme.line(Sys.bg, Sys.text)
                    Behavior on border.color { ColorAnimation { duration: Theme.fastMs } }

                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: Theme.s3
                        anchors.rightMargin: Theme.s3
                        spacing: Theme.spacing(root.compactUi, Theme.s2)
                        Glyph {
                            width: 16
                            height: 16
                            kind: "search"
                            color: Theme.tDim(Sys.bg, Sys.text)
                        }
                        TextInput {
                            id: launchInput
                            Layout.fillWidth: true
                            verticalAlignment: Text.AlignVCenter
                            color: Sys.text
                            font.pixelSize: Theme.font(root.compactUi, Theme.tBase)
                            clip: true
                            text: ""
                            onTextChanged: {
                                // Results of the previous query are not
                                // kept on screen: they made the launcher
                                // look like it only found what had already
                                // been played.
                                if (String(catalog.resultsQuery || "")
                                        !== String(text).trim()) {
                                    root.launcherMusic = []
                                    root.launcherSearching =
                                        String(text).trim().length >= 3
                                }
                                root.buildLauncher(text)
                                launcherSearch.restart()
                            }
                            Keys.onEscapePressed: root.closeLauncher()
                            // Enter: the full search (Search page).
                            Keys.onReturnPressed: root.launcherSubmit()
                            Keys.onEnterPressed: root.launcherSubmit()
                        }
                        Text {
                            visible: !root.isPhone
                            text: qsTr("Intro busca · Esc")
                            color: Theme.tDim(Sys.bg, Sys.text)
                            font.pixelSize: Theme.font(root.compactUi, Theme.tXs)
                            font.bold: true
                            opacity: 0.6
                        }
                    }
                }

                Flickable {
                    id: launcherFlick
                    Layout.fillWidth: true
                    Layout.preferredHeight: Math.min(400, Math.max(120, rowsCol.implicitHeight + 10))
                    contentHeight: rowsCol.implicitHeight
                    clip: true
                    boundsBehavior: Flickable.StopAtBounds

                    ColumnLayout {
                        id: rowsCol
                        width: launcherFlick.width
                        spacing: Theme.spacing(root.compactUi, Theme.s1)

                        Text {
                            Layout.fillWidth: true
                            Layout.topMargin: Theme.s2
                            visible: root.launcherRows.length === 0
                                     && !root.launcherSearching
                            text: qsTr("Sin resultados")
                            color: Theme.tDim(Sys.bg, Sys.text)
                            font.pixelSize: Theme.font(root.compactUi, Theme.tMd)
                            horizontalAlignment: Text.AlignHCenter
                        }

                        Repeater {
                            model: root.launcherRows

                            delegate: Item {
                                required property var modelData
                                id: lrow
                                Layout.fillWidth: true
                                height: modelData.h ? 22 : 36

                                Text { // group header
                                    visible: modelData.h
                                    anchors.verticalCenter: parent.verticalCenter
                                    anchors.left: parent.left
                                    anchors.leftMargin: Theme.s2
                                    text: modelData.t
                                    color: Theme.tDim(Sys.bg, Sys.text)
                                    font.pixelSize: Theme.font(root.compactUi, Theme.tXs)
                                    font.letterSpacing: 1.4
                                }

                                Rectangle { // item row
                                    visible: !modelData.h
                                    anchors.fill: parent
                                    radius: Theme.rSm
                                    antialiasing: true
                                    color: rowHover.containsMouse ? Sys.bg : "transparent"
                                    Behavior on color { ColorAnimation { duration: Theme.fastMs } }

                                    RowLayout {
                                        anchors.fill: parent
                                        anchors.leftMargin: Theme.s2
                                        anchors.rightMargin: Theme.s2
                                        spacing: Theme.spacing(root.compactUi, Theme.s2)

                                        Glyph {
                                            width: 15
                                            height: 15
                                            kind: lrow.modelData.kind === "source"
                                                  ? (lrow.modelData.locked ? "lock" : "search")
                                                  : (lrow.modelData.kind === "playlist" ? "library" : "play")
                                            color: rowHover.containsMouse ? Theme.accentOn(Sys.accent, Sys.bg) : Theme.tDim(Sys.bg, Sys.text)
                                        }
                                        ColumnLayout {
                                            Layout.fillWidth: true
                                            spacing: 0
                                            Text {
                                                Layout.fillWidth: true
                                                text: lrow.modelData.t
                                                color: Sys.text
                                                font.pixelSize: Theme.font(root.compactUi, Theme.tMd)
                                                font.bold: lrow.modelData.kind === "source" && !lrow.modelData.locked
                                                elide: Text.ElideRight
                                            }
                                            Text {
                                                Layout.fillWidth: true
                                                visible: (lrow.modelData.s || "").length > 0
                                                text: lrow.modelData.h ? "" : (lrow.modelData.s || "")
                                                color: Theme.tDim(Sys.bg, Sys.text)
                                                font.pixelSize: Theme.font(root.compactUi, Theme.tXs)
                                                elide: Text.ElideRight
                                            }
                                        }
                                    }

                                    MouseArea {
                                        id: rowHover
                                        anchors.fill: parent
                                        hoverEnabled: true
                                        cursorShape: Qt.PointingHandCursor
                                        onClicked: {
                                            if (typeof sfx !== "undefined") sfx.play("tap")
                                            root.launcherActivate(lrow.modelData)
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
    }

    // ---- artist page (full screen layer) ----------------------
    // Discography of the artist opened from the artist search. Below
    // the popups and the toasts (z 97/98) so the "N tracks in the
    // queue" notice stays readable with the page open.
    ArtistPage {
        id: artistOverlay
        anchors.fill: parent
        // The rail is a dock on top (z 66) and is always visible: the page
        // starts to its right instead of sliding under it.
        anchors.leftMargin: root.isPhone ? 0
                            : sidebar.railWidth + Theme.panelGap
        // It fills the whole window (the washed background goes edge to
        // edge); the playback pill floats on top and the last section is
        // given room to scroll clear of it.
        bottomInset: root.artistBottomInset()
        washSource: washImg.source
        z: 64
        visible: root.artistOpen
        artist: root.artistCur
        pageData: root.artistPageData
        busy: root.artistBusy
        onBackRequested: root.closeArtist()
        onPlayAllRequested: (random, oldestFirst) =>
            root.artistPlayAll(root.artistAlbums, random, oldestFirst)
        onAlbumPlayRequested: (album) => root.artistPlayAlbum(album)
        // Cover of a record: it opens its track list, it does not play.
        onAlbumOpenRequested: (album) => root.artistOpenAlbum(album)
        // Download the record (hover button of the card) or the whole
        // discography (its button in the header).
        onAlbumDownloadRequested: (album) => root.downloadAlbums([album])
        onDiscographyDownloadRequested: () => root.downloadAlbums(root.artistAlbums)
        // Top songs: that one plays and the rest of the section follows.
        onSongPlayRequested: (list, index) => root.playTracks(list, index)
        // "Radio de <artist>": the existing artist radio (top track + radio).
        onRadioRequested: root.startArtistRadio({ artist: root.artistCur
                                                  ? String(root.artistCur.name || "")
                                                  : "" })
        // A playlist/radio of their page: it opens as a list, no autoplay.
        onListRequested: (id, name) => {
            if (String(id) === "")
                return
            root.beginOpenList(false)
            catalog.openUrl("https://music.youtube.com/playlist?list=" + id, name)
        }
        // Similar artist: another artist page, replacing this one.
        onSimilarRequested: (a) => {
            root.artistOpen = false
            root.openArtist(a)
        }
    }

    // ---- startup splash ------------------------------------------------
    // The lotus fades in with a slight growth, holds, and fades out. An
    // Item inside the window (no second window: zero RAM cost) that also
    // swallows the clicks while it lasts (~1.3 s).
    Item {
        id: splashOverlay
        anchors.fill: parent
        z: 200
        property bool done: false
        visible: !done
        transformOrigin: Item.Center

        Rectangle {
            anchors.fill: parent
            color: Sys.bg
        }

        MouseArea {
            anchors.fill: parent
        }

        Column {
            id: splashContent
            anchors.centerIn: parent
            transformOrigin: Item.Center
            spacing: Theme.spacing(root.compactUi, Theme.s4)

            LotusMark {
                anchors.horizontalCenter: parent.horizontalCenter
                width: 132
                height: 120
                petalColor: Sys.accent
            }

            Text {
                anchors.horizontalCenter: parent.horizontalCenter
                text: qsTr("Lotus Tune")
                color: Sys.text
                font.pixelSize: Theme.font(root.compactUi, Theme.tXl)
                font.weight: Font.DemiBold
                font.letterSpacing: 2.5
            }
        }

        // Only the small logo column animates. Fading or scaling the
        // full-screen overlay re-rasterised the whole window on every
        // frame, which is what made the start look laggy on the phone and
        // on Linux. The opaque cover stays still; the mark breathes.
        SequentialAnimation {
            id: splashAnim
            NumberAnimation {
                target: splashContent
                property: "opacity"
                from: 0
                to: 1
                duration: 140
                easing.type: Easing.OutCubic
            }
            PauseAnimation { duration: 120 }
            NumberAnimation {
                target: splashContent
                property: "opacity"
                from: 1
                to: 0
                duration: 140
                easing.type: Easing.InQuad
            }
            PropertyAction { target: splashOverlay; property: "done"; value: true }
        }

        // On the phone any animated property on this overlay competes
        // with QML creation and drops frames. Show the mark still for a
        // moment, then uncover the app: no animation, so no jank.
        Timer {
            id: splashHold
            interval: 320
            onTriggered: splashOverlay.done = true
        }
        Component.onCompleted: {
            if (Qt.platform.os === "android")
                splashHold.start()
            else
                Qt.callLater(splashAnim.start)
        }
    }

}
