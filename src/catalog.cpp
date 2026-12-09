#include "catalog.h"
#include "paths.h"
#include "sources.h"

#include <algorithm>
#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkInformation>
#include <QProcess>
#include <QRegularExpression>
#include <QSet>
#include <QSettings>
#include <QStandardPaths>
#include <QSysInfo>
#include <QTimer>
#include <QUrl>
#include <QUrlQuery>

#ifdef Q_OS_ANDROID
#include <QJniObject>
#endif

#include <algorithm>

#include <QDebug>

static QString videoIdOfUrl(const QString &url);
static bool ytmHelperReady();

// The "liked" set syncs by itself on startup and on login
// (refreshLikedSet); there is no longer a 24 h TTL gate, because the
// query to the internal API is asynchronous and cheap. syncLiked()
// reinforces it on demand.

// On-disk list cache (playlists.json): validity TTL and a cap of 300
// entries (the oldest ones are pruned) so the file does not grow
static constexpr qint64 kPlaylistTtlSecs = 24 * 60 * 60;
static constexpr int kPlaylistCacheMax = 300;

Catalog::Catalog(SourceManager *sources, QObject *parent)
    : QObject(parent)
    , m_sources(sources)
{
    loadLibrary();

    // Tracks the person never wants to hear again (persisted).
    {
        QSettings settings;
        const QStringList list = settings.value(QStringLiteral("blockedTracks"))
                                     .toStringList();
        for (const QString &s : list)
            if (!s.isEmpty())
                m_blocked.insert(s);
    }

    // Mobile data or not: the QML asks before pre-downloading audio. On the
    // phone every prefetch is a whole file, so a covered connection means
    // no prefetch at all.
    if (QNetworkInformation::loadDefaultBackend()) {
        auto *ni = QNetworkInformation::instance();
        if (ni && ni->supports(QNetworkInformation::Feature::Metered)) {
            m_metered = ni->isMetered();
            const auto reread = [this, ni]() {
                const bool was = m_metered;
                m_metered = ni->isMetered();
                if (was != m_metered)
                    emit changed();
            };
            connect(ni, &QNetworkInformation::reachabilityChanged, this,
                    [reread](QNetworkInformation::Reachability) { reread(); });
            connect(ni, &QNetworkInformation::transportMediumChanged, this,
                    [reread](QNetworkInformation::TransportMedium) { reread(); });
        }
    }

    // On-disk list cache: it is dumped in a deferred way (like the player's
    // streams.json) so it does not write on every load, and it is read at
    // startup so that reopening a list (or a pre-fetched radio) is instant
    // even after restarting the app.
    m_cacheSaveTimer.setSingleShot(true);
    m_cacheSaveTimer.setInterval(2500);
    connect(&m_cacheSaveTimer, &QTimer::timeout, this, &Catalog::savePlaylistCache);
    loadPlaylistCache();

    // Artist photos for the radio cards: read from disk and fetched one at
    // a time in the background (only the first time each artist).
    {
        QFile f(facesFile());
        if (f.open(QIODevice::ReadOnly)) {
            const QJsonObject o = QJsonDocument::fromJson(f.readAll()).object();
            for (auto it = o.begin(); it != o.end(); ++it)
                m_artistFaces.insert(it.key(), it.value().toString());
        }
    }
    m_faceProc.setProcessChannelMode(QProcess::SeparateChannels);
    connect(&m_faceProc,
            QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
            this, [this](int code, QProcess::ExitStatus) {
        const QString name = m_faceName;
        m_faceName.clear();
        QString thumb;
        if (code == 0) {
            const QByteArray out = m_faceProc.readAllStandardOutput();
            const QJsonArray artists = QJsonDocument::fromJson(out).object()
                                           .value(QStringLiteral("artists")).toArray();
            const QString key = faceKey(name);
            for (const QJsonValue &v : artists) {
                const QJsonObject a = v.toObject();
                const QString an = a.value(QStringLiteral("name")).toString();
                const QString th = a.value(QStringLiteral("thumb")).toString();
                if (th.isEmpty())
                    continue;
                if (faceKey(an) == key) {
                    thumb = th;
                    break;
                }
                if (thumb.isEmpty())
                    thumb = th;   // first result: the best match
            }
            if (!thumb.isEmpty()) {
                // The helper returns 120 px: the cards are bigger.
                thumb.replace(QLatin1String("=w120-h120"), QLatin1String("=w544-h544"));
                thumb.replace(QLatin1String("=s120"), QLatin1String("=s544"));
            }
        }
        if (!name.isEmpty()) {
            // Only a real answer is cached (a failure - offline, for
            // example - is retried the next time).
            if (code == 0) {
                m_artistFaces.insert(faceKey(name), thumb);
                saveFaces();
                if (!thumb.isEmpty())
                    emit artistThumbReady(name, thumb);
            }
        }
        startNextFace();
    });

    // Real in-app YT Music login state: the Netscape cookies.txt written by the
    // embedded WebKit login window (tools/ytm_login.py) is the source of truth.
    if (ytmLoggedIn())
        m_loginState = QStringLiteral("ok");

    // Dedicated process for the embedded login window: never touches m_proc.
    m_loginProc.setProcessChannelMode(QProcess::MergedChannels);
    connect(&m_loginProc, &QProcess::readyRead, this, &Catalog::handleLoginOutput);
    connect(&m_loginProc, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
            this, [this](int code, QProcess::ExitStatus) { finishLogin(code); });

    // Confirm (async) that a stored session is still usable without blocking UI.
    // A SAPISID in cookies.txt is not enough: YouTube can reject those cookies
    // and then "Me gusta" is empty with no explanation.
    m_statusProc.setProcessChannelMode(QProcess::MergedChannels);
    connect(&m_statusProc, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
            this, [this](int code, QProcess::ExitStatus) {
                const QString why = QString::fromUtf8(m_statusProc.readAll());
                m_sessionRejected = (code != 0);
                setLoginState(code == 0 ? QStringLiteral("ok") : QString());
                // Only a session YouTube rejected deserves a notice: no
                // cookies at all is not an error.
                if (code != 0 && why.contains(QLatin1String("sesion-caducada")))
                    emit sessionExpired();
            });
    startStatusCheck();

    // "My lists": one-off query to the YT Music API with ytm_api.py. It uses
    // its own QProcess so it does not interfere with m_proc nor with the login.
    m_libraryProc.setProcessChannelMode(QProcess::SeparateChannels);
    connect(&m_libraryProc, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
            this, [this](int code, QProcess::ExitStatus) {
                const QByteArray out = m_libraryProc.readAllStandardOutput();
                const QByteArray err = m_libraryProc.readAllStandardError();
                QVariantList items;
                m_libraryError.clear();
                if (code != 0) {
                    // Nothing is said by the API itself, so at least the
                    // reason ytmcli gave. Without this the library stayed
                    // empty with no way to tell a missing session from a
                    // network error.
                    const QString tail = QString::fromUtf8(err).trimmed();
                    m_libraryError = tail.isEmpty()
                        ? tr("No se pudieron cargar tus listas.")
                        : tail.section(QLatin1Char('\n'), -1);
                    qWarning().noquote() << "[catalog] listas:" << m_libraryError;
                }
                if (code == 0) {
                    const QJsonDocument doc = QJsonDocument::fromJson(out);
                    for (const QJsonValue &v : doc.array()) {
                        const QJsonObject o = v.toObject();
                        const QString id = o.value(QStringLiteral("id")).toString();
                        if (id.isEmpty())
                            continue;
                        QVariantMap it;
                        it.insert(QStringLiteral("id"), id);
                        it.insert(QStringLiteral("name"),
                                  o.value(QStringLiteral("name")).toString());
                        it.insert(QStringLiteral("url"),
                                  QStringLiteral("https://music.youtube.com/playlist?list=")
                                      + id);
                        it.insert(QStringLiteral("count"),
                                  o.value(QStringLiteral("count")).toInt());
                        it.insert(QStringLiteral("thumb"),
                                  o.value(QStringLiteral("thumb")).toString());
                        // An OWN list (it can be renamed/deleted) brings the
                        // EDIT/DELETE actions in its menu; someone else's
                        // saved list does not.
                        it.insert(QStringLiteral("owned"),
                                  o.value(QStringLiteral("owned")).toBool());
                        items.append(it);
                    }
                }
                m_ytmLibrary = items;
                m_libraryBusy = false;
                emit libraryChanged();
                if (m_libraryPendingAfterBusy) {
                    m_libraryPendingAfterBusy = false;
                    QTimer::singleShot(0, this, &Catalog::refreshYtmLibrary);
                }
            });

    // Artists: search, discography and album tracks (ytm_api.py, anonymously
    // when there is no session). Its own process so it does not step on
    // the song searches or the list opening; its answer arrives through
    // dedicated signals.
    m_artistProc.setProcessChannelMode(QProcess::SeparateChannels);
    connect(&m_artistProc, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
            this, [this](int code, QProcess::ExitStatus) {
                const QByteArray out = m_artistProc.readAllStandardOutput();
                const QString mode = m_artistMode;
                const QString arg = m_artistArg;
                m_artistMode.clear();
                m_artistArg.clear();
                if (mode.isEmpty())
                    return;   // cancelled by a new request: it is ignored
                QVariantList list;
                QVariantMap page;
                if (code == 0) {
                    const QJsonDocument doc = QJsonDocument::fromJson(out);
                    const QJsonObject root = doc.object();
                    if (mode == QLatin1String("artists")) {
                        for (const QJsonValue &v :
                             root.value(QStringLiteral("artists")).toArray()) {
                            const QJsonObject o = v.toObject();
                            if (o.value(QStringLiteral("browseId"))
                                    .toString()
                                    .isEmpty())
                                continue;
                            QVariantMap a;
                            a.insert(QStringLiteral("name"),
                                     o.value(QStringLiteral("name")).toString());
                            a.insert(QStringLiteral("browseId"),
                                     o.value(QStringLiteral("browseId")).toString());
                            a.insert(QStringLiteral("thumb"),
                                     o.value(QStringLiteral("thumb")).toString());
                            a.insert(QStringLiteral("subtitle"),
                                     o.value(QStringLiteral("subtitle")).toString());
                            list.append(a);
                        }
                    } else if (mode == QLatin1String("artist")) {
                        for (const QJsonValue &v :
                             root.value(QStringLiteral("albums")).toArray()) {
                            const QJsonObject o = v.toObject();
                            QVariantMap a;
                            a.insert(QStringLiteral("title"),
                                     o.value(QStringLiteral("title")).toString());
                            a.insert(QStringLiteral("browseId"),
                                     o.value(QStringLiteral("browseId")).toString());
                            a.insert(QStringLiteral("thumb"),
                                     o.value(QStringLiteral("thumb")).toString());
                            a.insert(QStringLiteral("subtitle"),
                                     o.value(QStringLiteral("subtitle")).toString());
                            a.insert(QStringLiteral("year"),
                                     o.value(QStringLiteral("year")).toInt());
                            list.append(a);
                        }
                    } else if (mode == QLatin1String("artistpage")) {
                        page.insert(QStringLiteral("name"),
                                    root.value(QStringLiteral("name")).toString());
                        page.insert(QStringLiteral("thumb"),
                                    root.value(QStringLiteral("thumb")).toString());
                        page.insert(QStringLiteral("subtitle"),
                                    root.value(QStringLiteral("subtitle")).toString());
                        QVariantList songs;
                        for (const QJsonValue &v :
                             root.value(QStringLiteral("songs")).toArray())
                            songs.append(normalize(v.toObject().toVariantMap()));
                        page.insert(QStringLiteral("songs"), songs);
                        // Releases (albums / singles / the full discography)
                        // share the same shape as the artistReady() ones.
                        const auto releases = [](const QJsonArray &arr) {
                            QVariantList out;
                            for (const QJsonValue &v : arr) {
                                const QJsonObject o = v.toObject();
                                QVariantMap a;
                                a.insert(QStringLiteral("title"),
                                         o.value(QStringLiteral("title")).toString());
                                a.insert(QStringLiteral("browseId"),
                                         o.value(QStringLiteral("browseId")).toString());
                                a.insert(QStringLiteral("thumb"),
                                         o.value(QStringLiteral("thumb")).toString());
                                a.insert(QStringLiteral("subtitle"),
                                         o.value(QStringLiteral("subtitle")).toString());
                                a.insert(QStringLiteral("year"),
                                         o.value(QStringLiteral("year")).toInt());
                                out.append(a);
                            }
                            return out;
                        };
                        page.insert(QStringLiteral("albums"),
                                    releases(root.value(QStringLiteral("albums")).toArray()));
                        page.insert(QStringLiteral("singles"),
                                    releases(root.value(QStringLiteral("singles")).toArray()));
                        page.insert(QStringLiteral("discography"),
                                    releases(root.value(QStringLiteral("discography")).toArray()));
                        QVariantList radios;
                        for (const QJsonValue &v :
                             root.value(QStringLiteral("radios")).toArray()) {
                            const QJsonObject o = v.toObject();
                            QVariantMap r;
                            r.insert(QStringLiteral("title"),
                                     o.value(QStringLiteral("title")).toString());
                            r.insert(QStringLiteral("id"),
                                     o.value(QStringLiteral("id")).toString());
                            r.insert(QStringLiteral("thumb"),
                                     o.value(QStringLiteral("thumb")).toString());
                            r.insert(QStringLiteral("subtitle"),
                                     o.value(QStringLiteral("subtitle")).toString());
                            radios.append(r);
                        }
                        page.insert(QStringLiteral("radios"), radios);
                        QVariantList similar;
                        for (const QJsonValue &v :
                             root.value(QStringLiteral("similar")).toArray()) {
                            const QJsonObject o = v.toObject();
                            if (o.value(QStringLiteral("browseId")).toString().isEmpty())
                                continue;
                            QVariantMap a;
                            a.insert(QStringLiteral("name"),
                                     o.value(QStringLiteral("name")).toString());
                            a.insert(QStringLiteral("browseId"),
                                     o.value(QStringLiteral("browseId")).toString());
                            a.insert(QStringLiteral("thumb"),
                                     o.value(QStringLiteral("thumb")).toString());
                            a.insert(QStringLiteral("subtitle"),
                                     o.value(QStringLiteral("subtitle")).toString());
                            similar.append(a);
                        }
                        page.insert(QStringLiteral("similar"), similar);
                    } else if (mode == QLatin1String("album")) {
                        for (const QJsonValue &v :
                             root.value(QStringLiteral("entries")).toArray())
                            list.append(normalize(v.toObject().toVariantMap()));
                    } else if (mode == QLatin1String("toptrack")) {
                        m_topTrack = normalize(root.toVariantMap());
                    } else if (mode == QLatin1String("trackartist")) {
                        // The artist of one video: the search entry with the
                        // same video id.
                        const QString want = videoIdOfUrl(arg);
                        for (const QJsonValue &v :
                             root.value(QStringLiteral("entries")).toArray()) {
                            const QVariantMap e =
                                normalize(v.toObject().toVariantMap());
                            const QString id =
                                videoIdOfUrl(e.value(QStringLiteral("url"))
                                                 .toString());
                            if (id.isEmpty() || id != want)
                                continue;
                            m_trackArtist =
                                e.value(QStringLiteral("artist")).toString();
                            break;
                        }
                    }
                }
                if (mode == QLatin1String("artists"))
                    emit artistsReady(list);
                else if (mode == QLatin1String("artist"))
                    emit artistReady(arg, list);
                else if (mode == QLatin1String("artistpage"))
                    emit artistPageReady(arg, page);
                else if (mode == QLatin1String("album"))
                    emit albumTracksReady(arg, list);
                else if (mode == QLatin1String("toptrack"))
                    emit artistTopTrackResolved(arg, m_topTrack);
                else if (mode == QLatin1String("trackartist"))
                    emit trackArtistReady(arg, m_trackArtist);
            });

    // Playlist search: its own process, so it does not cancel the artists
    // search (each QProcess takes one request at a time).
    m_plSearchProc.setProcessChannelMode(QProcess::SeparateChannels);
    connect(&m_plSearchProc, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
            this, [this](int code, QProcess::ExitStatus) {
                const QByteArray out = m_plSearchProc.readAllStandardOutput();
                QVariantList list;
                if (code == 0) {
                    const QJsonArray arr =
                        QJsonDocument::fromJson(out).object()
                            .value(QStringLiteral("playlists")).toArray();
                    for (const QJsonValue &v : arr) {
                        const QJsonObject o = v.toObject();
                        const QString id = o.value(QStringLiteral("id")).toString();
                        if (id.isEmpty())
                            continue;
                        QVariantMap p;
                        p.insert(QStringLiteral("title"),
                                 o.value(QStringLiteral("title")).toString());
                        p.insert(QStringLiteral("id"), id);
                        p.insert(QStringLiteral("thumb"),
                                 o.value(QStringLiteral("thumb")).toString());
                        p.insert(QStringLiteral("subtitle"),
                                 o.value(QStringLiteral("subtitle")).toString());
                        list.append(p);
                    }
                }
                emit playlistsReady(list);
            });

    // Album audio list (m_albumInfoProc): one request at a time, asked by
    // the download buttons. A failure (offline, restricted album) also
    // answers, so the UI queue can carry on with the next album.
    m_albumInfoProc.setProcessChannelMode(QProcess::SeparateChannels);
    connect(&m_albumInfoProc,
            QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
            this, [this](int code, QProcess::ExitStatus) {
        m_albumInfoTimer.stop();
        const QByteArray out = m_albumInfoProc.readAllStandardOutput();
        const QString id = m_albumInfoId;
        const QString name = m_albumInfoName;
        m_albumInfoId.clear();
        m_albumInfoName.clear();
        if (id.isEmpty())
            return;   // there was no request in flight
        QString pid;
        QStringList titles;
        if (code == 0) {
            const QJsonObject o = QJsonDocument::fromJson(out).object();
            pid = o.value(QStringLiteral("playlistId")).toString();
            const QJsonArray tr = o.value(QStringLiteral("tracks")).toArray();
            for (const QJsonValue &v : tr) {
                const QString t = v.toObject()
                                      .value(QStringLiteral("title")).toString();
                if (!t.trimmed().isEmpty())
                    titles << t.trimmed();
            }
        }
        if (pid.isEmpty())
            emit albumPlaylistFailed(id, name);
        else
            emit albumPlaylistReady(id, pid, name, titles);
    });
    m_albumInfoTimer.setSingleShot(true);
    m_albumInfoTimer.setInterval(25000);
    connect(&m_albumInfoTimer, &QTimer::timeout, this, [this] {
        if (m_albumInfoId.isEmpty())
            return;
        const QString id = m_albumInfoId;
        const QString name = m_albumInfoName;
        m_albumInfoId.clear();
        m_albumInfoName.clear();
        if (m_albumInfoProc.state() != QProcess::NotRunning) {
            m_albumInfoProc.kill();
            m_albumInfoProc.waitForFinished(200);
        }
        emit albumPlaylistFailed(id, name);
    });

    // Alternative video (m_altProc): the JSON that ytm_api.py returns is
    // already a whole track; it is normalised like a search track, but with
    // the source fixed to YouTube Music (which is what a YTM candidate
    // always is).
    m_altProc.setProcessChannelMode(QProcess::SeparateChannels);
    connect(&m_altProc, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
            this, [this](int code, QProcess::ExitStatus) {
                const QByteArray out = m_altProc.readAllStandardOutput();
                const QString key = m_altKey;
                m_altKey.clear();
                QVariantMap track;
                if (code == 0) {
                    const QJsonDocument doc = QJsonDocument::fromJson(out);
                    if (doc.isObject()) {
                        // normalize() tags it with m_currentSource; what
                         // plays is the YTM track, so the source is ytm.
                        track = normalize(doc.object().toVariantMap());
                        if (!track.isEmpty())
                            track.insert(QStringLiteral("source"),
                                         QStringLiteral("ytm"));
                    }
                }
                emit alternateResolved(key, track);
            });

    // One off actions on YouTube Music (vote, add/remove from list). They go
    // in their own QProcess so they do not block searches or "my lists".
    m_ytmProc.setProcessChannelMode(QProcess::SeparateChannels);
    connect(&m_ytmProc, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
            this, [this](int code, QProcess::ExitStatus) {
                const QByteArray out = m_ytmProc.readAllStandardOutput();
                const QByteArray err = m_ytmProc.readAllStandardError();
                QString message = m_ytmOkMessage;
                qInfo() << "[ux] ytmAction done code" << code
                        << "out" << QString::fromUtf8(out).trimmed().left(120)
                        << "err" << QString::fromUtf8(err).trimmed().left(160);
                if (code != 0) {
                    const QStringList lines =
                        QString::fromUtf8(err).split(QLatin1Char('\n'),
                                                     Qt::SkipEmptyParts);
                    if (!lines.isEmpty())
                        message = lines.constLast().trimmed();
                    else
                        message = tr("La acción falló");
                    emit interactionDone(false, message);
                    return;
                }
                emit interactionDone(true, message);
            });

    // Public Spotify playlist import: its own process, so the searches can
    // take as long as they need without stepping on any other request.
    m_spotifyProc.setProcessChannelMode(QProcess::SeparateChannels);
    connect(&m_spotifyProc, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
            this, [this](int code, QProcess::ExitStatus) {
                const QByteArray out = m_spotifyProc.readAllStandardOutput();
                const QByteArray err = m_spotifyProc.readAllStandardError();
                if (code != 0) {
                    const QStringList lines =
                        QString::fromUtf8(err).split(QLatin1Char('\n'),
                                                     Qt::SkipEmptyParts);
                    const QString msg = lines.isEmpty()
                        ? tr("No se pudo importar la playlist")
                        : lines.constLast().trimmed();
                    emit spotifyImportDone(false, msg, 0);
                    return;
                }
                const QJsonObject root =
                    QJsonDocument::fromJson(out).object();
                const int count = root.value(QStringLiteral("count")).toInt();
                const QString title =
                    root.value(QStringLiteral("title")).toString();
                emit spotifyImportDone(
                    true,
                    tr("Importadas %1 pistas a «%2»").arg(count).arg(title),
                    count);
            });

    // Spotify "Liked Songs" JSON import: its own process, same reason as the
    // playlist import (many internal searches per file).
    m_spotifyLikedProc.setProcessChannelMode(QProcess::SeparateChannels);
    connect(&m_spotifyLikedProc, &QProcess::readyReadStandardError,
            this, [this]() {
        const QByteArray err = m_spotifyLikedProc.readAllStandardError();
        for (const QByteArray &line : err.split('\n')) {
            if (!line.startsWith("PROGRESS "))
                continue;
            const QList<QByteArray> parts = line.split(' ');
            if (parts.size() >= 3) {
                const int done = parts.at(1).toInt();
                const int total = parts.at(2).toInt();
                if (total > 0)
                    emit spotifyLikedProgress(done, total);
            }
        }
    });
    connect(&m_spotifyLikedProc,
            QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
            this, [this](int code, QProcess::ExitStatus) {
                const QByteArray out = m_spotifyLikedProc.readAllStandardOutput();
                const QByteArray err = m_spotifyLikedProc.readAllStandardError();
                if (code != 0) {
                    const QStringList lines =
                        QString::fromUtf8(err).split(QLatin1Char('\n'),
                                                     Qt::SkipEmptyParts);
                    const QString msg = lines.isEmpty()
                        ? tr("No se pudieron importar los Me gusta")
                        : lines.constLast().trimmed();
                    emit spotifyLikedDone(false, msg, 0);
                    return;
                }
                const QJsonObject root =
                    QJsonDocument::fromJson(out).object();
                const int count = root.value(QStringLiteral("count")).toInt();
                const int skipped =
                    root.value(QStringLiteral("skipped")).toInt();
                emit spotifyLikedDone(
                    true,
                    tr("Marcadas %1 canciones como Me gusta (%2 omitidas)")
                        .arg(count).arg(skipped),
                    count);
            });

    // Own list management (create/rename/privacy/delete and reading its
    // info). Its own process so it does not clash with the vote/addpl/rmpl
    // actions.
    m_plProc.setProcessChannelMode(QProcess::SeparateChannels);
    connect(&m_plProc, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
            this, [this](int code, QProcess::ExitStatus) {
                const QByteArray out = m_plProc.readAllStandardOutput();
                const QByteArray err = m_plProc.readAllStandardError();
                const QString mode = m_plMode;
                m_plMode.clear();
                if (code != 0) {
                    QString msg = tr("La operación falló");
                    const QStringList lines =
                        QString::fromUtf8(err).split(QLatin1Char('\n'),
                                                     Qt::SkipEmptyParts);
                    if (!lines.isEmpty())
                        msg = lines.constLast().trimmed();
                    m_plAddVideo.clear();
                    m_plSetId.clear();
                    if (mode == QLatin1String("info")) {
                        emit playlistInfoReady({});
                    } else {
                        // A failed reorder leaves the row moved locally:
                        // the open list is reloaded to get back the real order.
                        if (mode == QLatin1String("move")
                            && !m_openPlaylistId.isEmpty())
                            run(QStringLiteral("https://music.youtube.com/"
                                               "playlist?list=")
                                    + m_openPlaylistId,
                                QStringLiteral("playlist"), m_tracksTitle);
                        emit interactionDone(false, msg);
                    }
                    return;
                }
                if (mode == QLatin1String("info")) {
                    const QJsonDocument doc = QJsonDocument::fromJson(out);
                    emit playlistInfoReady(doc.object().toVariantMap());
                    return;
                }
                if (mode == QLatin1String("create")) {
                    const QJsonDocument doc = QJsonDocument::fromJson(out);
                    const QString id =
                        doc.object().value(QStringLiteral("id")).toString();
                    if (!m_plAddVideo.isEmpty() && !id.isEmpty()) {
                        // Chained: it creates the list and adds the track in
                         // the same batch (same QProcess, already free).
                        m_plMode = QStringLiteral("createadd");
                        m_plProc.setProgram(AppPaths::pythonProgram());
                        m_plProc.setArguments({ytmApiPath(), QStringLiteral("addpl"),
                                               id, m_plAddVideo});
                        m_plAddVideo.clear();
                        m_plProc.start();
                        return;
                    }
                    m_plAddVideo.clear();
                    refreshYtmLibrary();
                    emit interactionDone(true, tr("Lista creada"));
                    return;
                }
                if (mode == QLatin1String("clone")) {
                    const QJsonDocument doc = QJsonDocument::fromJson(out);
                    const QString id =
                        doc.object().value(QStringLiteral("id")).toString();
                    if (!m_plAddVideo.isEmpty() && !id.isEmpty()) {
                        // Create the copy, then copy the tracks from the
                        // original into it (the original is untouched).
                        m_plMode = QStringLiteral("cloned");
                        m_plProc.setProgram(AppPaths::pythonProgram());
                        m_plProc.setArguments({
                            ytmApiPath(), QStringLiteral("mergepl"),
                            m_plAddVideo, id,
                            QString::number(m_plCloneLimit)});
                        m_plAddVideo.clear();
                        m_plProc.start();
                        return;
                    }
                    m_plAddVideo.clear();
                    refreshYtmLibrary();
                    emit interactionDone(false, tr("No se pudo copiar la lista"));
                    return;
                }
                m_plAddVideo.clear();
                if (mode == QLatin1String("createadd")) {
                    refreshYtmLibrary();
                    emit interactionDone(true,
                                         tr("Lista creada con la pista"));
                    return;
                }
                if (mode == QLatin1String("cloned")) {
                    refreshYtmLibrary();
                    emit interactionDone(true,
                                         tr("Lista copiada (original conservada)"));
                    return;
                }
                if (mode == QLatin1String("update")) {
                    refreshYtmLibrary();
                    emit interactionDone(true, tr("Lista actualizada"));
                    return;
                }
                if (mode == QLatin1String("delete")) {
                    refreshYtmLibrary();
                    emit interactionDone(true, tr("Lista eliminada"));
                    return;
                }
                if (mode == QLatin1String("move")) {
                    emit interactionDone(true, tr("Lista reordenada"));
                    return;
                }
                if (mode == QLatin1String("remove")) {
                    // Already confirmed by YouTube: it removes the row from the open list.
                    const QString sid = m_plSetId;
                    m_plSetId.clear();
                    if (!sid.isEmpty()) {
                        for (int k = 0; k < m_tracks.size(); k++) {
                            if (m_tracks.at(k).toMap()
                                    .value(QStringLiteral("setId")).toString()
                                == sid) {
                                m_tracks.removeAt(k);
                                break;
                            }
                        }
                    }
                    if (!m_openPlaylistId.isEmpty())
                        forgetCachedPlaylist(QStringLiteral("list:")
                                             + m_openPlaylistId);
                    emit changed();
                    refreshYtmLibrary();
                    emit interactionDone(true, tr("Quitado de la lista"));
                    return;
                }
            });

    // "Liked" (library): a one-off query to the LM playlist to
    // know the real state of every track, with its own QProcess.
    m_likedProc.setProcessChannelMode(QProcess::SeparateChannels);
    connect(&m_likedProc, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
            this, [this](int code, QProcess::ExitStatus) {
                const QByteArray out = m_likedProc.readAllStandardOutput();
                if (code != 0) {
                    qWarning() << "[catalog] no se pudo cargar \"me gusta\"";
                    m_likedPendingAfterBusy = false;
                    return;   // no session/network: the rows use the embedded likeStatus
                }
                const QJsonDocument doc = QJsonDocument::fromJson(out);
                const QJsonArray entries =
                    doc.object().value(QStringLiteral("entries")).toArray();
                QSet<QString> ids;
                QVariantList lmTracks;
                for (const QJsonValue &v : entries) {
                    const QJsonObject o = v.toObject();
                    const QString id = o.value(QStringLiteral("id")).toString();
                    if (!id.isEmpty())
                        ids.insert(id);
                    lmTracks.append(normalize(o.toVariantMap()));
                }
                m_likedIds = ids;
                // The same answer brings the metadata of the tracks, so the
                // home can seed its recommended radios with the artists the
                // user actually likes.
                m_likedTracks = lmTracks;
                m_likedReady = true;
                m_likedTs = QDateTime::currentSecsSinceEpoch();
                saveLikedToDisk();
                ++m_likedRevision;
                // The same answer brings the content of the "Liked" list
                // (LM): it is left in the cache so that pressing "Liked"
                // shows it at once and without going back to the network. If
                // the LM list is open right now, it is refreshed on screen
                // (so an unlike done elsewhere removes the row without
                // reloading).
                if (!lmTracks.isEmpty()) {
                    cachePlaylist(QStringLiteral("list:LM"), lmTracks,
                                  QStringLiteral("Me gusta"));
                    rememberPlaylistForDisk(QStringLiteral("list:LM"));
                    if (m_openPlaylistId == QLatin1String("LM")) {
                        m_tracks = lmTracks;
                        emit changed();
                    }
                }
                qInfo() << "[catalog] me gusta:" << m_likedIds.size() << "pistas";
                emit likedChanged();
                if (m_likedPendingAfterBusy) {
                    m_likedPendingAfterBusy = false;
                    QTimer::singleShot(0, this, &Catalog::launchLikedFetch);
                }
            });

    m_proc.setProcessChannelMode(QProcess::SeparateChannels);
    connect(&m_proc, &QProcess::finished, this,
            [this](int code, QProcess::ExitStatus) {
                // Process cancelled to give way to an explicit request
                // from the user: there is nothing to report.
                if (m_killed) {
                    m_killed = false;
                    return;
                }
                const QByteArray out = m_proc.readAllStandardOutput();
                if (code == 0 && handleOutput(out)) {
                    m_busy = false;
                    m_cookieRetryTarget.clear();   // the session worked
                    // Search across all the sources: what just arrived
                    // belongs to one source; it is stored in its group and
                    // it goes on with the next one.
                    if (m_multiActive && m_purpose == QLatin1String("search")) {
                        absorbMultiResults();
                        return;
                    }
                    emit changed();
                    return;   // success
                }

                // Fallback: if the fast path for playlists failed (internal
                // API not reachable, empty list...) it is retried with
                // yt-dlp.
                if (!m_fastFallback.isEmpty()) {
                    const QString target = m_fastFallback;
                    const QString title = m_fastFallbackTitle;
                    m_fastFallback.clear();
                    m_fastFallbackTitle.clear();
                    m_openPlaylistId.clear();
                    m_busy = false;
                    m_error.clear();
                    runYtdlp(target, m_purpose, title);
                    return;
                }

                // A failing source cannot sink the whole search: it moves
                // on to the next one.
                if (m_multiActive && m_purpose == QLatin1String("search")) {
                    m_busy = false;
                    m_error.clear();
                    nextMultiSource();
                    return;
                }

                if (code != 0) {
                    QString tail;
                    const QStringList lines =
                        QString::fromUtf8(m_proc.readAllStandardError())
                            .split(QLatin1Char('\n'), Qt::SkipEmptyParts);
                    for (int i = lines.size() - 1; i >= 0; --i) {
                        const QString l = lines.at(i).trimmed();
                        if (!l.isEmpty() && !l.startsWith(QLatin1Char('['))) {
                            tail = l;
                            break;
                        }
                    }
                    // A rejected session (an expired cookies.txt, or the
                    // same session used from another network, which YouTube
                    // answers with a CookieMismatch page) makes yt-dlp fail
                    // on the lists even though the anonymous extraction of
                    // the very same target works. Before telling the user
                    // that something broke, it is retried once without the
                    // cookies: the list opens and the session is left as it
                    // was (signing in again is what fixes it for good).
                    const QString low = tail.toLower();
                    const bool sessionProblem =
                        low.contains(QLatin1String("authcheck"))
                        || low.contains(QLatin1String("authenticat"))
                        || low.contains(QLatin1String("cookie"))
                        || low.contains(QLatin1String("sign in"))
                        || low.contains(QLatin1String("login"))
                        || low.contains(QLatin1String("unable to download webpage"))
                        || low.contains(QLatin1String("429"))
                        || low.contains(QLatin1String("403"));
                    if (!m_cookieRetryTarget.isEmpty() && sessionProblem) {
                        const QString target = m_cookieRetryTarget;
                        const QString title = m_cookieRetryTitle;
                        const QString purpose = m_cookieRetryPurpose;
                        m_cookieRetryTarget.clear();
                        m_cookieRetryTitle.clear();
                        m_noCookies = true;
                        m_busy = false;
                        m_error.clear();
                        qWarning() << "[catalog] sesión rechazada por YouTube,"
                                   << "reintento sin cookies:" << tail.left(160);
                        runYtdlp(target, purpose, title);
                        return;
                    }
                    fail(tail.isEmpty()
                             ? tr("%1 devolvió un error").arg(m_proc.program())
                             : tail);
                }
                m_busy = false;
                emit changed();
            });

    // A helper that fails to START never emits finished(): without this the
    // failure was silent and the UI just sat there with no explanation.
    // Only log here: every process already has its own finished() handler
    // that clears its state and reports the error to the user.
    for (QProcess *p : {&m_proc, &m_loginProc, &m_statusProc, &m_libraryProc,
                        &m_artistProc, &m_plSearchProc, &m_albumInfoProc,
                        &m_altProc, &m_ytmProc, &m_spotifyProc,
                        &m_spotifyLikedProc, &m_plProc, &m_likedProc,
                        &m_faceProc}) {
        connect(p, &QProcess::errorOccurred, this,
                [p](QProcess::ProcessError e) {
            if (e != QProcess::FailedToStart)
                return;   // the finished() handler covers the rest
            qWarning().noquote()
                << QStringLiteral("[catalog] no se pudo ejecutar %1: %2")
                       .arg(p->program(), p->errorString());
        });
    }

    // If there is a stored session, bring "my lists" on startup.
    if (ytmLoggedIn()) {
        refreshYtmLibrary();
        refreshLikedSet();
    }
}

Catalog::~Catalog()
{
    // QProcess::waitForFinished() emits `finished`. The status handler
    // touches Catalog members (login state, liked set, signals), so it
    // must be disconnected BEFORE the process is killed: running it while
    // this destructor is unwinding crashed the app on the render thread.
    m_statusProc.disconnect(this);
    // The session check the constructor starts must not be left loose: if
    // it is still running it is killed (like ~Player with mpv and its
    // resolvers) so no orphan processes or warnings are left on destroy.
    if (m_statusProc.state() != QProcess::NotRunning) {
        m_statusProc.kill();
        m_statusProc.waitForFinished(500);
    }
    // On exit, dump what is still pending: without this, a list loaded
    // just before closing would not persist (the dump is deferred).
    savePlaylistCache();
}

QString Catalog::stateFile()
{
    const QString dir = AppPaths::stateDir();
    QDir().mkpath(dir);
    return dir + QStringLiteral("/library.json");
}

// The ytm_login.py helper: installed next to the binary (CMake post-build) or
// found in the source tree via the ../tools fallback.
QString Catalog::helperPath()
{
    const QString beside =
        QCoreApplication::applicationDirPath() + QStringLiteral("/ytm_login.py");
    if (QFile::exists(beside))
        return beside;
    const QString tools =
        QCoreApplication::applicationDirPath() + QStringLiteral("/../tools/ytm_login.py");
    if (QFile::exists(tools))
        return tools;
    return beside;
}

// Netscape cookies.txt written by the embedded WebKit login window.
QString Catalog::cookieFile()
{
    return AppPaths::cookiesFile();
}

// The helper that makes the authenticated calls to YouTube Music.
//
// On desktop it is the tools/ytm_api.py script. On Android that .py is NOT
// packaged: the same code is compiled into libytmcli.so and the binary
// looks for the command inside argv. Here the .py was always checked, so
// on the phone EVERY action with a session (like, unlike, add to or remove
// from a list, create a list, refresh the library) was cancelled on the
// spot with the "ytm_api.py not found" error and the heart only changed
// colour locally.
static bool ytmHelperReady()
{
#ifdef Q_OS_ANDROID
    const QString cli = AppPaths::cliProgram();
    return !cli.isEmpty() && QFile::exists(cli);
#else
    return QFile::exists(Catalog::ytmApiPath());
#endif
}

// The "my lists" helper: next to the binary (post-build) or in the source
// tree through the ../tools fallback.
QString Catalog::ytmApiPath()
{
    const QString beside =
        QCoreApplication::applicationDirPath() + QStringLiteral("/ytm_api.py");
    if (QFile::exists(beside))
        return beside;
    const QString tools =
        QCoreApplication::applicationDirPath() + QStringLiteral("/../tools/ytm_api.py");
    if (QFile::exists(tools))
        return tools;
    return beside;
}

// Purposes that run in the background: they are best-effort, they must not
// block anybody nor report an error if something steps on them. There are
// two: the autoplay radio (it asks for more tracks) and the prefetch of
// the home radios (it asks for few, to be ready in ~1.4 s).
static bool isBackgroundPurpose(const QString &purpose)
{
    return purpose == QLatin1String("radio")
        || purpose == QLatin1String("prefetch");
}

// ---------------------------------------------------------------- fetch ----

bool Catalog::cancelBackgroundFetch()
{
    if (!m_busy || !isBackgroundPurpose(m_purpose))
        return false;
    if (m_proc.state() != QProcess::NotRunning) {
        // The mark makes the later finished() be ignored silently (it would
        // otherwise report a failure that nobody cares about).
        m_killed = true;
        m_proc.kill();
        m_proc.waitForFinished(300);
    }
    m_busy = false;
    return true;
}

void Catalog::startFetch(const QString &program, const QStringList &args,
                         const QString &purpose, const QString &title)
{
    // A background query (the autoplay radio or the home radio prefetch) is
    // always best-effort: an explicit user request steps on it without
    // more. Any other operation in flight keeps waiting as before.
    if (m_busy && !cancelBackgroundFetch()) {
        fail(tr("Espera a que termine la operación actual"));
        return;
    }

    m_busy = true;
    m_error.clear();
    m_purpose = purpose;
    m_pendingTitle = title;
    m_currentSource = m_sources->activeId();
    emit changed();

    m_proc.setProgram(program);
    m_proc.setArguments(args);
#ifdef Q_OS_ANDROID
    // The spawned helper cannot resolve DNS (unbound child: netd answers
    // NODATA): the parent resolves through Java and passes the numeric
    // addresses along. The helper still dials music.youtube.com with the
    // real SNI + hostname verification.
    if (program.endsWith(QStringLiteral("libytmcli.so"))) {
        const QJniObject ips = QJniObject::callStaticObjectMethod(
            QStringLiteral("com/lotustuneremote/app/MainActivity")
                .toUtf8().constData(),
            "lookupDns",
            "(Ljava/lang/String;)Ljava/lang/String;",
            QJniObject::fromString(QStringLiteral("music.youtube.com"))
                .object());
        if (ips.isValid())
            qputenv("LTM_DNS_IPS", ips.toString().toUtf8());
    }
#endif
    m_proc.start();
    if (!m_proc.waitForStarted(3000)) {
        fail(tr("No se pudo ejecutar %1").arg(program));
        m_busy = false;
        emit changed();
    }
}

// YouTube always serves a cover for a video id, even when the answer
// that brought the track leaves it out (YouTube Music radios arrive
// through playlistPanelVideoRenderer, which carries no thumbnail).
// Without this the header of a radio kept the music icon and the
// dynamic background stayed grey.
static QString coverFromUrl(const QString &id, const QString &url)
{
    const QUrl u(url);
    const QString host = u.host();
    if (!host.contains(QLatin1String("youtube.com"))
        && !host.contains(QLatin1String("youtu.be")))
        return QString();          // SoundCloud y demas no usan i.ytimg
    QString vid;
    if (host.contains(QLatin1String("youtu.be")))
        vid = u.path().mid(1).left(11);
    if (vid.size() != 11) {
        vid = QUrlQuery(u).queryItemValue(QStringLiteral("v"));
        if (vid.size() != 11)
            vid = id.trimmed();
    }
    if (vid.size() != 11)
        return QString();
    return QStringLiteral("https://i.ytimg.com/vi/") + vid
           + QStringLiteral("/hqdefault.jpg");
}

// Fills in the missing covers (old cached lists included).
static void fillMissingThumbs(QVariantList &list)
{
    for (QVariant &v : list) {
        QVariantMap t = v.toMap();
        if (!t.value(QStringLiteral("thumb")).toString().isEmpty())
            continue;
        const QString cover =
            coverFromUrl(t.value(QStringLiteral("id")).toString(),
                         t.value(QStringLiteral("url")).toString());
        if (cover.isEmpty())
            continue;
        t.insert(QStringLiteral("thumb"), cover);
        v = t;
    }
}

// A YouTube Music radio is not a normal list: the "RDAMVM<videoId>"
// identifier is only understood by yt-dlp (the internal API returns empty
// and triggers the fallback, which is what made it take ~20 s) and the
// track cap is the only thing that decides how long it takes (see
// runYtdlp()).
static bool isRadioTarget(const QString &target)
{
    return target.contains(QLatin1String("list=RDAMVM"))
        || target.contains(QLatin1String("start_radio=1"));
}

void Catalog::run(const QString &target, const QString &purpose, const QString &title)
{
    if (target.isEmpty())
        return;

    // It remembers the real URL of the open list (to download it).
    if (purpose == QLatin1String("playlist")) {
        m_openListUrl = target;
        m_openListThumb.clear();
    }

    // List cache: reopening an already loaded one does not start any
    // process and answers instantly. Memory is looked at first and, if
    // that fails, the file on disk (playlists.json), so it is instant
    // after a restart too. Only for lists; the search always goes to the
    // network. A background prefetch in flight must not stop it (it is
    // exactly what makes opening a "For you" radio instant): it is
    // cancelled and the cached one is served.
    const QString key = cacheKeyFor(target);
    const bool bgBusy = m_busy && isBackgroundPurpose(m_purpose);
    if (purpose == QLatin1String("playlist") && (!m_busy || bgBusy)) {
        QVariantList cached;
        QString cachedTitle;
        bool hit = m_playlistCache.contains(key);
        if (hit) {
            cached = m_playlistCache.value(key);
            cachedTitle = m_playlistTitles.value(key);
        } else {
            // Not in memory: it may still be in the on-disk cache from a
            // previous session. If so it is served just as fast (no network)
            // and promoted to memory for the next times.
            hit = cachedPlaylistFromDisk(key, &cached, &cachedTitle);
            if (hit)
                cachePlaylist(key, cached, cachedTitle);
        }
        if (hit) {
            if (bgBusy)
                cancelBackgroundFetch();
            // Lists saved before the radio covers were fixed come with no
            // thumbnail: it is filled in when the list is served.
            fillMissingThumbs(cached);
            m_fastFallback.clear();
            m_fastFallbackTitle.clear();
            m_openPlaylistId.clear();
            if (target.contains(QLatin1String("youtube.com"))
                && key.startsWith(QLatin1String("list:"))
                && !isRadioTarget(target))
                m_openPlaylistId = key.mid(QStringLiteral("list:").size());
            m_error.clear();
            // Deferred: it does not re-enter QML from inside the call itself.
            QTimer::singleShot(0, this, [this, cached, cachedTitle]() {
                m_tracks = cached;
                m_tracksTitle = cachedTitle;
                m_busy = false;   // serving as a cache never leaves the UI blocked
                qInfo() << "[catalog] Fast path: emitting tracksReady with " << cached.size() << " tracks, title: " << cachedTitle;
                emit tracksReady(cached, cachedTitle);
                qInfo() << "[catalog] Fast path: Emitted tracksReady signal";
                emit changed();
            });
            return;
        }
    }

    // This same list is already being fetched in the background (a radio
    // prefetch on mouse over). The process is not started again: the one
    // in flight is waited for and its result is served as the open list.
    if (m_busy && m_pendingKey == key) {
        if (purpose == QLatin1String("playlist"))
            m_promotePending = true;   // it is only set, never cleared
        return;
    }

    m_pendingKey = key;
    m_promotePending = false;

    m_fastFallback.clear();
    m_fastFallbackTitle.clear();
    m_openPlaylistId.clear();

    // Fast path for lists: for YouTube Music playlists the internal API
    // returns all the tracks in ~0.5 s (without starting yt-dlp, which
    // takes several seconds). It is used when there is a session;
    // without one it falls back to yt-dlp. The radios (RDAMVM/start_radio)
    // skip this shortcut: ytm_api.py does not know them and its empty
    // answer only served to delay the fallback.
    if (purpose == QLatin1String("playlist") && ytmLoggedIn()
        && !isRadioTarget(target)) {
        const QRegularExpression re(
            QStringLiteral("list=([A-Za-z0-9_-]+)"));
        const QRegularExpressionMatch m = re.match(target);
        if (target.contains(QLatin1String("youtube.com")) && m.hasMatch()) {
            // The target is stored in case the fast path fails (playlist not
            // reachable through the internal API): it is retried with
            // yt-dlp.
            m_fastFallback = target;
            m_fastFallbackTitle = title;
            m_openPlaylistId = m.captured(1);
            startFetch(AppPaths::pythonProgram(),
                       {ytmApiPath(), QStringLiteral("playlist"),
                        m.captured(1)},
                       purpose, title);
            return;
        }
    }

    runYtdlp(target, purpose, title);
}

void Catalog::runYtdlp(const QString &target, const QString &purpose,
                       const QString &title)
{
    // A radio does not need 500 tracks: the YouTube API brings them page
    // by page, so the cap decides the timeout. The radio opened as a list
    // (the "For you" ones) blocks the view, so it is asked short:
    // 25 tracks ~1.4 s and ~2 h of music. The autoplay one arrives in the
    // background without interrupting, so it is asked longer.
    const int radioEnd = purpose == QLatin1String("radio") ? 80 : 25;
    QStringList args{
        QStringLiteral("-J"),
        QStringLiteral("--no-warnings"),
        QStringLiteral("--ignore-errors"),
        QStringLiteral("--no-plugin-dirs"),
        (purpose == QLatin1String("radio") || isRadioTarget(target))
            ? QStringLiteral("--playlist-end=%1").arg(radioEnd)
            : QStringLiteral("--playlist-end=500"),
    };
    // Flat SoundCloud set entries are bare url_transparent stubs without
    // title/uploader/duration (yt-dlp SoundcloudSetIE._extract_set passes only
    // id + url + album), which normalize() cannot display: extract playlists
    // hosted on soundcloud.com fully (~0.5 s/track). Searches (scsearchN:...)
    // and every other target stay flat for speed.
    const bool soundcloudPlaylist =
        purpose == QLatin1String("playlist")
        && target.contains(QLatin1String("soundcloud.com/"));
    if (!soundcloudPlaylist)
        args << QStringLiteral("--flat-playlist");
    // A retry decided after a cookie rejection: the flag only covers this
    // one run, so the following loads go back to using the session.
    const bool noCookies = m_noCookies;
    m_noCookies = false;

    // YouTube Music session: use the cookies of the integrated login for the
    // YouTube targets (search, playlists, Liked Music). The other sources
    // go without cookies.
    if (!noCookies && ytmLoggedIn()
        && (target.contains(QLatin1String("youtube.com"))
            || target.startsWith(QLatin1String("ytsearch")))) {
        args << QStringLiteral("--cookies") << cookieFile();
        // Remembered: if YouTube rejects the session, the same target is
        // retried anonymously (see the failure handler).
        m_cookieRetryTarget = target;
        m_cookieRetryPurpose = purpose;
        m_cookieRetryTitle = title;
    } else {
        m_cookieRetryTarget.clear();
    }
    // YouTube answers a page request made with session cookies from another
    // network (or with an expired session) with a redirect to
    // accounts.google.com/CookieMismatch and no ytcfg. YoutubeTabIE then
    // ABORTS the whole extraction with "Playlists that require
    // authentication may not extract correctly..."; with skip=authcheck the
    // list is extracted anyway through the API.
    args << QStringLiteral("--extractor-args")
         << QStringLiteral("youtubetab:skip=authcheck");
    // A pasted URL that starts with '-' must not become a yt-dlp option.
    args << QStringLiteral("--") << target;

    // Android has no yt-dlp: the native helper answers the same flags
    // (src/ytmcli_main.cpp emulates "-J --flat-playlist ...").
#ifdef Q_OS_ANDROID
    startFetch(AppPaths::pythonProgram(), args, purpose, title);
#else
    startFetch(QStringLiteral("yt-dlp"), args, purpose, title);
#endif
}

void Catalog::search(const QString &query)
{
    const QString q = query.trimmed();
    if (q.isEmpty())
        return;
    const QString source = m_sources->activeId();
    if (!m_sources->isReady(source)) {
        // Locked sources (Spotify, Tidal) have no playback backend: no
        // auth flow and no librespot/tidal extractor. Report the registry's
        // own note so the user learns what is missing, not a generic error.
        const QVariantMap src = m_sources->entry(source);
        const QString note = src.value(QStringLiteral("note")).toString();
        const QString name = src.value(QStringLiteral("name")).toString();
        fail(note.isEmpty()
                 ? tr("La fuente activa no admite búsqueda todavía")
                 : (name.isEmpty() ? note : name + QStringLiteral(": ") + note));
        return;
    }
    m_resultsQuery = q;
    // The same search twice in a row (a typo, going back to Search) used
    // to start the helper again and leave the page empty for ~0.6 s.
    const QString key = source + QLatin1Char('|') + q.toLower();
    if (m_searchCache.contains(key)
        && QDateTime::currentSecsSinceEpoch() - m_searchCacheTs.value(key)
            < 300) {
        m_results = m_searchCache.value(key);
        qInfo() << "[catalog] busqueda desde cache:" << q;
        m_error.clear();
        m_busy = false;
        emit changed();
        return;
    }
    searchInSource(source, q);
}

// Search in a concrete source. The fast path (YouTube Music's internal
// API) only applies to YouTube Music with a signed in session; the rest goes
// through yt-dlp with the source's prefix (ytsearch15:, scsearch15:...).
void Catalog::searchInSource(const QString &source, const QString &query)
{
    // Fast path: YouTube Music's internal API finds in ~0.6 s what yt-dlp
    // takes ~2.4 s (it starts the full extraction on every search). Only
    // with a session and on YouTube Music; if the API fails or returns
    // nothing, the fallback (m_fastFallback) retries with yt-dlp
    // automatically.
    if (source == QLatin1String("ytm") && ytmLoggedIn()) {
        m_fastFallback = m_sources->searchPrefix(source) + query;
        m_fastFallbackTitle = query;
        startFetch(AppPaths::pythonProgram(),
                   {ytmApiPath(), QStringLiteral("search"), query},
                   QStringLiteral("search"), query);
        return;
    }
    run(m_sources->searchPrefix(source) + query, QStringLiteral("search"), query);
}

// ---- search across all the sources ---------------------------------------
// One source is queried after the other (each search is a process) and the
// groups fill up: the interface sees each source's results as they
// arrive, without waiting for the last one.
void Catalog::searchAll(const QString &query, bool everySource)
{
    const QString q = query.trimmed();
    if (q.isEmpty())
        return;

    // If the catalogue is busy the request is rejected: the multi state
    // must not be left switched on (the next search would end up in the
    // wrong group).
    if (m_busy) {
        fail(tr("Espera a que termine la operación actual"));
        m_multiActive = false;
        return;
    }

    m_multiQuery = q;
    m_multiActive = true;
    m_multiCurrent.clear();
    m_multiQueue.clear();
    m_resultsBySource.clear();
    m_resultsQuery = q;

    // All the sources of the registry, in their order (YouTube Music first).
    // While typing only the first one is queried: the others go through
    // yt-dlp (~2.7 s each) and the keyboard cannot wait for them.
    const QVariantList all = m_sources->list();
    for (const QVariant &v : all) {
        const QString id = v.toMap().value(QStringLiteral("id")).toString();
        if (!id.isEmpty())
            m_multiQueue << id;
        if (!everySource && !m_multiQueue.isEmpty())
            break;
    }
    emit changed();
    nextMultiSource();
}

void Catalog::nextMultiSource()
{
    if (!m_multiActive)
        return;
    if (m_multiQueue.isEmpty()) {
        m_multiActive = false;
        m_multiCurrent.clear();
        emit changed();
        return;
    }

    const QString id = m_multiQueue.takeFirst();
    m_multiCurrent = id;
    const QVariantMap src = m_sources->entry(id);
    const bool ready = m_sources->isReady(id);

    // The group is created right away (empty) so the interface can show the
    // source's section even if it returns nothing.
    QVariantMap group;
    group.insert(QStringLiteral("id"), id);
    group.insert(QStringLiteral("name"), src.value(QStringLiteral("name")).toString());
    group.insert(QStringLiteral("items"), QVariantList{});
    group.insert(QStringLiteral("locked"), !ready);
    m_resultsBySource.append(group);

    if (!ready) {
        // Locked (it lacks the credentials): there is nothing to query.
        nextMultiSource();
        return;
    }
    searchInSource(id, m_multiQuery);
}

// The results of the source that just finished are stored in its group
// and it moves on to the next one.
void Catalog::absorbMultiResults()
{
    if (m_multiCurrent.isEmpty())
        return;
    const QVariantList items = m_results;
    for (int i = 0; i < m_resultsBySource.size(); ++i) {
        QVariantMap g = m_resultsBySource.at(i).toMap();
        if (g.value(QStringLiteral("id")).toString() != m_multiCurrent)
            continue;
        g.insert(QStringLiteral("items"), items);
        m_resultsBySource[i] = g;
        break;
    }
    nextMultiSource();
}

void Catalog::openPlaylist(int savedIndex)
{
    if (savedIndex < 0 || savedIndex >= m_playlists.size())
        return;
    const QVariantMap pl = m_playlists.at(savedIndex).toMap();
    run(pl.value(QStringLiteral("url")).toString(), QStringLiteral("playlist"),
        pl.value(QStringLiteral("name")).toString());
    const QString thumb = pl.value(QStringLiteral("thumb")).toString();
    if (!thumb.isEmpty()) {
        m_openListThumb = thumb;
        emit changed();
    }
}

void Catalog::openUrl(const QString &url, const QString &name)
{
    const QString u = url.trimmed();
    if (u.isEmpty()) {
        fail(tr("Pega la URL de una playlist"));
        return;
    }
    run(u, QStringLiteral("playlist"), name.trimmed());
}

void Catalog::openUrlArt(const QString &url, const QString &name,
                         const QString &thumb)
{
    openUrl(url, name);
    const QString t = thumb.trimmed();
    if (!t.isEmpty() && !m_openListUrl.isEmpty()) {
        m_openListThumb = t;
        emit changed();
    }
}

// YouTube Music radio/autoplay: the list the app itself plays "next"
// after a video is the RDAMVM<videoId> mix. yt-dlp resolves it as a flat
// playlist (the seed first and then the self radio). It uses a background
// purpose on purpose (not "playlist") so run() skips the internal API
// fast path (ytm_api.py returns empty for RDAMVM...) and ends in
// runYtdlp(), which already attaches the YouTube Music cookies.
//
// There are two variants, and the difference is the track cap, which is
// the only thing that decides the timeout (YouTube delivers the list page
// by page):
//   . fetchRadio()    - the autoplay one: it asks for 80 (~5 h) because it
//                     goes without interrupting anybody.
//   . prefetchRadio() - the prefetch of the home radios: it asks for 25
//                     (~1.4 s), just what whoever opens the radio by hand
//                     will see. Storing it in the list cache as well
//                     makes opening it next instant.
void Catalog::fetchRadio(const QString &videoId, const QString &title)
{
    runRadio(videoId, title, QStringLiteral("radio"));
}

void Catalog::prefetchRadio(const QString &videoId, const QString &title)
{
    runRadio(videoId, title, QStringLiteral("prefetch"));
}

void Catalog::runRadio(const QString &videoId, const QString &title,
                       const QString &purpose)
{
    const QString v = videoId.trimmed();
    if (v.isEmpty())
        return;
    // Best-effort: the radio is an extra (it must not interrupt nor report an
    // error if there is another query in progress). It is retried on the next track.
    if (m_busy)
        return;
    m_radioSeed = v;
    const QString target =
        QStringLiteral("https://www.youtube.com/watch?v=") + v
        + QStringLiteral("&list=RDAMVM") + v;
    run(target, purpose,
        title.trimmed().isEmpty() ? tr("Radio") : title.trimmed());
}

// ---- Artists -------------------------------------------------------------
// The three launches run in m_artistProc (one request at a time); the output
// is read in the finished() connected in the constructor.

void Catalog::runArtist(const QStringList &args, const QString &mode,
                        const QString &arg)
{
    if (m_artistProc.state() != QProcess::NotRunning) {
        // The new request wins: the previous one is cancelled and its
        // answer is ignored (m_artistMode is emptied before the kill).
        m_artistMode.clear();
        m_artistArg.clear();
        m_artistProc.kill();
        m_artistProc.waitForFinished(250);
    }
    m_artistMode = mode;
    m_artistArg = arg;
    // normalize() tags the tracks with the active source.
    m_currentSource = m_sources->activeId();
    m_artistProc.setProgram(AppPaths::pythonProgram());
    m_artistProc.setArguments(args);
    m_artistProc.start();
}

void Catalog::searchArtists(const QString &query)
{
    const QString q = query.trimmed();
    if (q.isEmpty()) {
        emit artistsReady({});
        return;
    }
    runArtist({ytmApiPath(), QStringLiteral("artists"), q},
              QStringLiteral("artists"), q);
}

void Catalog::searchPlaylists(const QString &query)
{
    const QString q = query.trimmed();
    if (q.isEmpty()) {
        emit playlistsReady({});
        return;
    }
    // No helper (a stripped APK) or no session: the rail stays empty
    // instead of answering with an error on every keystroke.
    if (!ytmHelperReady()) {
        emit playlistsReady({});
        return;
    }
    if (m_plSearchProc.state() != QProcess::NotRunning) {
        m_plSearchProc.kill();
        m_plSearchProc.waitForFinished(250);
    }
    m_plSearchProc.setProgram(AppPaths::pythonProgram());
    m_plSearchProc.setArguments({ytmApiPath(), QStringLiteral("playlists"), q});
    m_plSearchProc.start();
}

void Catalog::fetchArtist(const QString &browseId)
{
    const QString id = browseId.trimmed();
    if (id.isEmpty()) {
        emit artistReady(id, {});
        return;
    }
    runArtist({ytmApiPath(), QStringLiteral("artist"), id},
              QStringLiteral("artist"), id);
}

void Catalog::fetchArtistPage(const QString &browseId, const QString &name)
{
    const QString id = browseId.trimmed();
    if (id.isEmpty()) {
        emit artistPageReady(id, {});
        return;
    }
    // The name travels along: the page lists tracks whose artist column can
    // be the play count instead of the name, and this is the name to put
    // there when the row brings nothing.
    QStringList args{ytmApiPath(), QStringLiteral("artistpage"), id};
    if (!name.trimmed().isEmpty())
        args << name.trimmed();
    runArtist(args, QStringLiteral("artistpage"), id);
}

// Best effort: the artist of a track that arrived with the play count in
// the artist column. The CLI is looked up with the title (the same search
// the search page uses) and the entry with the same video id wins.
void Catalog::resolveTrackArtist(const QString &url, const QString &title)
{
    const QString u = url.trimmed();
    const QString q = title.trimmed();
    if (u.isEmpty() || q.isEmpty())
        return;
    // One request at a time: the artist page shares this process.
    if (m_artistProc.state() != QProcess::NotRunning)
        return;
    runArtist({ytmApiPath(), QStringLiteral("search"), q},
              QStringLiteral("trackartist"), u);
}

void Catalog::fetchAlbumTracks(const QString &browseId)
{
    const QString id = browseId.trimmed();
    if (id.isEmpty()) {
        emit albumTracksReady(id, {});
        return;
    }
    runArtist({ytmApiPath(), QStringLiteral("album"), id},
              QStringLiteral("album"), id);
}

// Shows `tracks` as the open list (no URL involved). It is the answer to
// the `album` request used by the artist page to open a record: the
// tracks are already there, so nothing else is asked and it works on
// Android too (the python `albuminfo` used for the download does not).
void Catalog::showTracks(const QVariantList &tracks, const QString &title)
{
    // No URL: reopening this list by URL is not possible, but the list is
    // not "already open" either (it must be rebuilt from the same tracks).
    m_openListUrl.clear();
    m_tracks = tracks;
    m_tracksTitle = title.trimmed().isEmpty()
                        ? QStringLiteral("Álbum") : title;
    emit tracksReady(m_tracks, m_tracksTitle);
    emit changed();
}

// Audio list of an album (OLAK5uy...): the download of a whole record asks
// ytm_api.py for it and then hands it to yt-dlp like any other list.
void Catalog::fetchAlbumPlaylist(const QString &browseId, const QString &name)
{
    const QString id = browseId.trimmed();
    const QString title = name.trimmed();
    if (id.isEmpty()) {
        emit albumPlaylistFailed(id, title);
        return;
    }
    // One request at a time: the discography asks for the next album when
    // the previous answer arrives. A new request replaces the one in
    // flight (its answer is ignored: the ids are emptied first).
    if (m_albumInfoProc.state() != QProcess::NotRunning) {
        m_albumInfoId.clear();
        m_albumInfoName.clear();
        m_albumInfoProc.kill();
        m_albumInfoProc.waitForFinished(200);
    }
    m_albumInfoTimer.stop();
    m_albumInfoId = id;
    m_albumInfoName = title;
    m_albumInfoProc.setProgram(AppPaths::pythonProgram());
    m_albumInfoProc.setArguments({ytmApiPath(), QStringLiteral("albuminfo"), id});
    m_albumInfoProc.start();
    m_albumInfoTimer.start();
}

// The artist's main track (the most played one): it is the best seed for
// their radio without going through "Radio of the song". If the artist
// process is busy it gives up at once (the menu falls back to the radio of
// the pressed track).
void Catalog::resolveArtistRadio(const QString &artistName)
{
    const QString name = artistName.trimmed();
    if (name.isEmpty() || m_artistProc.state() != QProcess::NotRunning) {
        emit artistTopTrackResolved(name, {});
        return;
    }
    m_topTrack = {};
    runArtist({ytmApiPath(), QStringLiteral("toptrack"), name},
              QStringLiteral("toptrack"), name);
}

// Alternative video for a track whose original video died. It is looked up
// in YouTube Music dropping the failed id; the YTM search only returns
// playable videos, so the best candidate serves to replace it. The
// argument travels with fields separated by TAB (title with spaces
// included).
void Catalog::resolveAlternate(const QString &artist, const QString &title,
                               const QString &failedVideoId, double duration)
{
    const QString a = artist.trimmed();
    const QString t = title.trimmed();
    if (t.isEmpty()) {
        emit alternateResolved(failedVideoId, {});
        return;
    }
    // A half done replacement: it is ignored (the failed track is skipped anyway).
    if (m_altProc.state() != QProcess::NotRunning)
        return;
    m_altKey = failedVideoId;
    QString spec = a + QLatin1Char('\t') + t;
    if (!failedVideoId.isEmpty())
        spec += QLatin1Char('\t') + failedVideoId;
    QStringList args;
    args << ytmApiPath() << QStringLiteral("alternate") << spec;
    if (duration > 0.0)
        args << QString::number(duration);
    m_altProc.setProgram(AppPaths::pythonProgram());
    m_altProc.setArguments(args);
    m_altProc.start();
}

void Catalog::syncLiked()
{
    if (m_sources->activeId() != QLatin1String("ytm")) {
        fail(tr("El sync de «Me gusta» es de YouTube Music"));
        return;
    }
    if (!ytmLoggedIn()) {
        fail(tr("Inicia sesión en Ajustes para sincronizar «Me gusta»"));
        return;
    }
    // Manual button: it forces the network fetch of the "liked" set (it
    // ignores the TTL and the on-disk cache) so the heart reflects the
    // real state.
    launchLikedFetch();
    // And it reloads the "Liked Music" list in the queue, skipping the
    // memory cache to bring the fresh content.
    const QString lm =
        QStringLiteral("https://music.youtube.com/playlist?list=LM");
    forgetCachedPlaylist(cacheKeyFor(lm));
    run(lm, QStringLiteral("playlist"), QStringLiteral("Liked Music"));
}

// ------------------------------------------------------------ "my lists" ----

void Catalog::refreshYtmLibrary()
{
    qInfo() << "[ux] refreshYtmLibrary loggedIn" << ytmLoggedIn()
            << "proc" << m_libraryProc.state() << "helper" << ytmHelperReady();
    if (!ytmLoggedIn()) {
        m_libraryError = tr("Inicia sesión en Ajustes para ver tus listas.");
        m_libraryPendingAfterBusy = true;
        emit libraryChanged();
        return;
    }
    if (m_libraryProc.state() != QProcess::NotRunning) {
        // Retry when the query in flight finishes: dropping this silently
        // left the lists empty until the app was restarted.
        m_libraryPendingAfterBusy = true;
        return;
    }
    if (!ytmHelperReady()) {
        m_libraryError = tr("No se encontró el asistente de YouTube Music.");
        m_libraryPendingAfterBusy = true;
        emit libraryChanged();
        return;
    }

    m_libraryBusy = true;
    m_libraryRetryCount = 0;
    m_libraryError.clear();
    emit libraryChanged();
    m_libraryProc.setProgram(AppPaths::pythonProgram());
    m_libraryProc.setArguments({ytmApiPath(), QStringLiteral("library")});
    m_libraryProc.start();
}

QString Catalog::diagnostics() const
{
    QStringList out;
    out << QStringLiteral("Lotus Tune %1").arg(QCoreApplication::applicationVersion());
    out << QStringLiteral("Qt %1").arg(QString::fromLatin1(qVersion()));
#ifdef Q_OS_ANDROID
    const QJniObject model = QJniObject::getStaticObjectField(
        "android/os/Build", "MODEL", "Ljava/lang/String;");
    const QJniObject device = QJniObject::getStaticObjectField(
        "android/os/Build", "DEVICE", "Ljava/lang/String;");
    const QJniObject release = QJniObject::getStaticObjectField(
        "android/os/Build$VERSION", "RELEASE", "Ljava/lang/String;");
    const jint sdk = QJniObject::getStaticField<jint>(
        "android/os/Build$VERSION", "SDK_INT");
    out << QStringLiteral("%1 (%2) · Android %3 · SDK %4 · %5")
               .arg(model.toString(), device.toString(), release.toString())
               .arg(sdk)
               .arg(QSysInfo::currentCpuArchitecture());
#else
    out << QStringLiteral("%1 · %2").arg(QSysInfo::prettyProductName(),
                                         QSysInfo::currentCpuArchitecture());
#endif

    out << QStringLiteral("source: %1").arg(m_sources ? m_sources->activeId()
                                                      : QString());
    // Whether the connection is charged by bytes: it is what decides if the
    // app pre-downloads audio.
    out << QStringLiteral("network: %1")
               .arg(m_metered ? QStringLiteral("metered")
                              : QStringLiteral("unmetered"));

    // Session. Only whether it exists and how many cookies: the values are
    // the account and must not leave the device.
    int cookies = 0;
    QFile f(cookieFile());
    if (f.open(QIODevice::ReadOnly | QIODevice::Text)) {
        const QList<QByteArray> lines = f.readAll().split('\n');
        for (const QByteArray &line : lines) {
            if (!line.startsWith('#') && !line.trimmed().isEmpty())
                ++cookies;
        }
    }
    out << QStringLiteral("session: %1 · state %2 · cookies %3")
               .arg(ytmLoggedIn() ? QStringLiteral("signed in")
                                  : QStringLiteral("no session"),
                    m_loginState.isEmpty() ? QStringLiteral("-") : m_loginState)
               .arg(cookies);
    if (m_sessionRejected)
        out << QStringLiteral("session rejected by YouTube");
    out << QStringLiteral("helper: %1").arg(ytmHelperReady() ? QStringLiteral("ok")
                                                            : QStringLiteral("missing"));
    out << QStringLiteral("lists: %1%2")
               .arg(QString::number(m_ytmLibrary.size()),
                    m_libraryError.isEmpty() ? QString()
                                             : QStringLiteral(" · ") + m_libraryError);
    if (!m_error.isEmpty())
        out << QStringLiteral("last error: %1").arg(m_error);

    // Support: how many lyric caches are available and whether the public
    // now-playing file is being written. No cookie values are ever printed.
    const QString cacheDir = AppPaths::cacheDir() + QStringLiteral("/lyrics");
    const int lyricCaches = QDir(cacheDir, QStringLiteral("*.json")).count();
    out << QStringLiteral("lyrics: %1 cached").arg(lyricCaches);
    out << QStringLiteral("now-playing: %1")
               .arg(QFile::exists(AppPaths::stateDir()
                                  + QStringLiteral("/now-playing.json"))
                        ? QStringLiteral("ok") : QStringLiteral("none"));
    return out.join(QLatin1Char('\n'));
}

void Catalog::waitForStartupQueries()
{
    // QProcess::waitForFinished() does not emit finished(); pump events so
    // the existing handlers parse the replies and fill the diagnostics.
    QElapsedTimer t;
    t.start();
    while (t.elapsed() < 10000) {
        bool running = (m_statusProc.state() != QProcess::NotRunning)
                    || (m_libraryProc.state() != QProcess::NotRunning)
                    || (m_likedProc.state() != QProcess::NotRunning);
        if (!running)
            return;
        QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
    }
}

// --------------------------------------------------- YouTube Music interaction ----

void Catalog::runYtmAction(const QStringList &args, const QString &okMessage)
{
    if (!ytmLoggedIn()) {
        emit interactionDone(false,
                             tr("Inicia sesión en Ajustes para "
                                            "interactuar con YouTube Music"));
        return;
    }
    if (m_ytmProc.state() != QProcess::NotRunning) {
        emit interactionDone(false, tr("Hay una acción en curso"));
        return;
    }
    if (!ytmHelperReady()) {
        emit interactionDone(false,
                             tr("No se encontró el asistente de "
                                            "YouTube Music"));
        return;
    }
    qInfo() << "[ux] runYtmAction" << args.value(1)
            << "cookies" << QFile::exists(cookieFile());
    m_ytmOkMessage = okMessage;
    m_ytmProc.setProgram(AppPaths::pythonProgram());
    m_ytmProc.setArguments(args);
    m_ytmProc.start();
}

void Catalog::rateTrack(const QString &videoId, const QString &rating)
{
    const QString v = videoId.trimmed();
    if (v.isEmpty()) {
        emit interactionDone(false, tr("Pista sin vídeo de YouTube"));
        return;
    }
    const QString r = rating.trimmed().toUpper();
    QString msg;
    if (r == QLatin1String("LIKE"))
        msg = tr("Me gusta añadido");
    else if (r == QLatin1String("DISLIKE"))
        msg = tr("No me gusta registrado");
    else
        msg = tr("Valoración quitada");
    runYtmAction({ytmApiPath(), QStringLiteral("rate"), v, r}, msg);
}

void Catalog::addToPlaylist(const QString &playlistId, const QString &videoId)
{
    const QString p = playlistId.trimmed();
    const QString v = videoId.trimmed();
    if (p.isEmpty() || v.isEmpty()) {
        emit interactionDone(false, tr("Faltan datos de la lista"));
        return;
    }
    runYtmAction({ytmApiPath(), QStringLiteral("addpl"), p, v},
                 tr("Añadido a la lista"));
}

void Catalog::addManyToPlaylist(const QString &playlistId, const QStringList &videoIds)
{
    const QString p = playlistId.trimmed();
    if (p.isEmpty() || videoIds.isEmpty()) {
        emit interactionDone(false, tr("No hay pistas para añadir"));
        return;
    }
    QStringList args{ytmApiPath(), QStringLiteral("addplmany"), p};
    args.append(videoIds);
    runYtmAction(args, tr("Pistas añadidas en bloque"));
}

void Catalog::mergePlaylists(const QString &sourceId, const QString &targetId, int limit)
{
    const QString src = sourceId.trimmed();
    const QString dst = targetId.trimmed();
    if (src.isEmpty() || dst.isEmpty()) {
        emit interactionDone(false, tr("Faltan listas para fusionar"));
        return;
    }
    runYtmAction({ytmApiPath(), QStringLiteral("mergepl"), src, dst,
                  QString::number(qMax(1, qMin(500, limit)))},
                 tr("Listas fusionadas"));
}

void Catalog::clonePlaylist(const QString &sourceId, const QString &title, int limit)
{
    const QString src = sourceId.trimmed();
    const QString t = title.trimmed();
    if (src.isEmpty() || t.isEmpty()) {
        emit interactionDone(false, tr("Faltan datos para copiar la lista"));
        return;
    }
    // Create the new list first; the copied tracks are added afterwards.
    m_plAddVideo = src;
    m_plCloneLimit = qMax(1, qMin(500, limit));
    m_plCloneTitle = t;
    runPlaylistAction({ytmApiPath(), QStringLiteral("createpl"), t,
                       QStringLiteral("0")}, QStringLiteral("clone"));
}

void Catalog::removeFromPlaylist(const QString &playlistId, const QString &videoId,
                                 const QString &setVideoId)
{
    const QString p = playlistId.trimmed();
    const QString v = videoId.trimmed();
    const QString s = setVideoId.trimmed();
    if (p.isEmpty() || v.isEmpty() || s.isEmpty()) {
        emit interactionDone(false, tr("Faltan datos de la lista"));
        return;
    }
    runYtmAction({ytmApiPath(), QStringLiteral("rmpl"), p, v, s},
                 QStringLiteral("Quitado de la lista"));
}

// Reorders the track `setVideoId` of the open list by `delta` positions
// (+1 or -1). The row moves at once locally and the change is uploaded to
// YouTube Music.
void Catalog::moveOpenPlaylistTrack(const QString &setVideoId, int delta)
{
    const QString sid = setVideoId.trimmed();
    if (m_openPlaylistId.isEmpty() || sid.isEmpty() || delta == 0)
        return;
    if (!ytmLoggedIn() || m_plProc.state() != QProcess::NotRunning) {
        emit interactionDone(false,
                             QStringLiteral("No se puede reordenar ahora mismo"));
        return;
    }
    int i = -1;
    for (int k = 0; k < m_tracks.size(); k++) {
        if (m_tracks.at(k).toMap().value(QStringLiteral("setId")).toString() == sid) {
            i = k;
            break;
        }
    }
    if (i < 0)
        return;
    const int j = i + delta;
    if (j < 0 || j >= m_tracks.size())
        return;   // it is already at one end
    // Neighbour and direction BEFORE mutating the local list.
    const QString neighbor =
        m_tracks.at(j).toMap().value(QStringLiteral("setId")).toString();
    if (neighbor.isEmpty())
        return;
    const bool before = delta < 0;   // up -> before the neighbour above
    const QString plId = m_openPlaylistId;
    m_tracks.move(i, j);
    forgetCachedPlaylist(QStringLiteral("list:") + plId);
    emit changed();
    runPlaylistAction({ytmApiPath(), QStringLiteral("movepl"), plId, sid,
                       neighbor, before ? QStringLiteral("before")
                                        : QStringLiteral("after")},
                      QStringLiteral("move"));
}

// Removes from the open list the track with that setVideoId. It waits for
// YouTube to confirm before deleting the row (so it does not end up
// misaligned if it fails).
void Catalog::removeOpenPlaylistTrack(const QString &videoId,
                                      const QString &setVideoId)
{
    const QString vid = videoId.trimmed();
    const QString sid = setVideoId.trimmed();
    if (m_openPlaylistId.isEmpty() || vid.isEmpty() || sid.isEmpty()) {
        emit interactionDone(false,
                             QStringLiteral("Esta pista no se puede quitar"));
        return;
    }
    m_plSetId = sid;
    runPlaylistAction({ytmApiPath(), QStringLiteral("rmpl"), m_openPlaylistId,
                       vid, sid},
                      QStringLiteral("remove"));
}

// --------------------------------------------------- list management ----

void Catalog::runPlaylistAction(const QStringList &args, const QString &mode)
{
    if (!ytmLoggedIn()) {
        emit interactionDone(false,
                             tr("Inicia sesión en Ajustes para "
                                            "gestionar tus listas"));
        return;
    }
    if (m_plProc.state() != QProcess::NotRunning) {
        emit interactionDone(false, tr("Hay una operación de lista en curso"));
        return;
    }
    if (!ytmHelperReady()) {
        emit interactionDone(false,
                             tr("No se encontró el asistente de "
                                            "YouTube Music"));
        return;
    }
    m_plMode = mode;
    m_plProc.setProgram(AppPaths::pythonProgram());
    m_plProc.setArguments(args);
    m_plProc.start();
}

void Catalog::createPlaylist(const QString &title, bool isPrivate,
                             const QString &addVideoId)
{
    const QString t = title.trimmed();
    if (t.isEmpty()) {
        emit interactionDone(false, tr("La lista necesita un nombre"));
        return;
    }
    m_plAddVideo = addVideoId.trimmed();
    runPlaylistAction({ytmApiPath(), QStringLiteral("createpl"), t,
                       isPrivate ? QStringLiteral("1") : QStringLiteral("0")},
                      QStringLiteral("create"));
}

void Catalog::importSpotifyPlaylist(const QString &urlOrId)
{
    const QString u = urlOrId.trimmed();
    if (u.isEmpty()) {
        emit spotifyImportDone(false, tr("Pega un enlace de Spotify"), 0);
        return;
    }
    if (!ytmLoggedIn() || !ytmHelperReady()
        || m_spotifyProc.state() != QProcess::NotRunning) {
        emit spotifyImportDone(
            false,
            tr("Inicia sesión en YouTube Music para importar playlists"), 0);
        return;
    }
    m_spotifyProc.setProgram(AppPaths::pythonProgram());
    m_spotifyProc.setArguments(
        {ytmApiPath(), QStringLiteral("importpl"), u});
    m_spotifyProc.start();
}

void Catalog::importLikedFromSpotify(const QString &filePath)
{
    QString p = filePath.trimmed();
    if (p.isEmpty()) {
        emit spotifyLikedDone(false, tr("Elige el archivo JSON de Spotify"), 0);
        return;
    }
#ifdef Q_OS_ANDROID
    if (p.startsWith(QLatin1String("content:"))) {
        // The Android file picker returns a content:// URI that the native
        // helper cannot open (QFile saw "content:/..."). Stage it into the
        // app's private cache first, same as importSession does.
        const QJniObject j = QJniObject::callStaticObjectMethod(
            QStringLiteral("com/lotustuneremote/app/MainActivity")
                .toUtf8().constData(),
            "copyUriToCache",
            "(Ljava/lang/String;)Ljava/lang/String;",
            QJniObject::fromString(p).object());
        if (j.isValid())
            p = j.toString();
        if (p.isEmpty()) {
            emit spotifyLikedDone(false,
                tr("No se pudo leer el archivo elegido"), 0);
            return;
        }
    }
#endif
    if (!ytmLoggedIn() || !ytmHelperReady()
        || m_spotifyLikedProc.state() != QProcess::NotRunning) {
        emit spotifyLikedDone(
            false,
            tr("Inicia sesión en YouTube Music para importar Me gusta"), 0);
        return;
    }
    m_spotifyLikedProc.setProgram(AppPaths::pythonProgram());
    m_spotifyLikedProc.setArguments(
        {ytmApiPath(), QStringLiteral("importliked"), p});
    m_spotifyLikedProc.start();
}

void Catalog::updatePlaylist(const QString &id, const QString &title, bool isPrivate)
{
    const QString i = id.trimmed();
    const QString t = title.trimmed();
    if (i.isEmpty() || t.isEmpty()) {
        emit interactionDone(false, tr("Faltan datos de la lista"));
        return;
    }
    runPlaylistAction({ytmApiPath(), QStringLiteral("renamepl"), i, t,
                       isPrivate ? QStringLiteral("1") : QStringLiteral("0")},
                      QStringLiteral("update"));
}

void Catalog::deletePlaylist(const QString &id)
{
    const QString i = id.trimmed();
    if (i.isEmpty()) {
        emit interactionDone(false, tr("Falta la lista"));
        return;
    }
    runPlaylistAction({ytmApiPath(), QStringLiteral("deletepl"), i},
                      QStringLiteral("delete"));
}

void Catalog::fetchPlaylistInfo(const QString &id)
{
    const QString i = id.trimmed();
    if (i.isEmpty()) {
        emit playlistInfoReady({});
        return;
    }
    if (!ytmLoggedIn() || !ytmHelperReady()
        || m_plProc.state() != QProcess::NotRunning) {
        emit playlistInfoReady({});
        return;
    }
    runPlaylistAction({ytmApiPath(), QStringLiteral("playlistinfo"), i},
                      QStringLiteral("info"));
}

bool Catalog::isLiked(const QString &videoId) const
{
    const QString id = videoIdOf(videoId);
    return !id.isEmpty() && m_likedIds.contains(id);
}

bool Catalog::isBlocked(const QString &url) const
{
    const QString s = url.trimmed();
    if (s.isEmpty())
        return false;
    const QString id = videoIdOf(s);
    return m_blocked.contains(id.isEmpty() ? s : id);
}

void Catalog::setBlocked(const QString &url, bool blocked)
{
    const QString s = url.trimmed();
    if (s.isEmpty())
        return;
    const QString id = videoIdOf(s);
    const QString key = id.isEmpty() ? s : id;
    if (blocked)
        m_blocked.insert(key);
    else
        m_blocked.remove(key);
    QSettings settings;
    settings.setValue(QStringLiteral("blockedTracks"),
                      QStringList(m_blocked.cbegin(), m_blocked.cend()));
    settings.sync();
    emit likedChanged();
}

QString Catalog::videoIdOf(const QString &urlOrId) const
{
    const QString s = urlOrId.trimmed();
    if (s.isEmpty())
        return {};

    // Downloaded local file: the sibling .info.json stores the real YouTube
    // videoId. That way the local tracks can be "liked" and synced with
    // YouTube Music just like the cloud ones. It is cached by path (I/O
    // only the first time).
    if (s.startsWith(QLatin1String("file://"))) {
        const QString path = QUrl(s).toLocalFile();
        const auto cached = m_localIdCache.constFind(path);
        if (cached != m_localIdCache.constEnd())
            return cached.value();
        QString id;
        const QFileInfo fi(path);
        const QStringList candidates{
            path + QStringLiteral(".info.json"),
            fi.absolutePath() + QLatin1Char('/') + fi.completeBaseName()
                + QStringLiteral(".info.json"),
        };
        for (const QString &info : candidates) {
            QFile f(info);
            if (!f.open(QIODevice::ReadOnly))
                continue;
            const QJsonObject o = QJsonDocument::fromJson(f.readAll()).object();
            const QString wid = o.value(QStringLiteral("id")).toString().trimmed();
            if (!wid.isEmpty()) {
                id = wid;
                break;
            }
        }
        m_localIdCache.insert(path, id);
        return id;
    }

    int i = s.indexOf(QLatin1String("watch?v="));
    if (i >= 0) {
        QString id = s.mid(i + 8);
        const int amp = id.indexOf(QLatin1Char('&'));
        return amp >= 0 ? id.left(amp) : id;
    }
    i = s.indexOf(QLatin1String("youtu.be/"));
    if (i >= 0) {
        QString id = s.mid(i + 9);
        const int q = id.indexOf(QLatin1Char('?'));
        return q >= 0 ? id.left(q) : id;
    }
    i = s.indexOf(QLatin1String("/shorts/"));
    if (i >= 0) {
        QString id = s.mid(i + 8);
        const int q = id.indexOf(QLatin1Char('?'));
        return q >= 0 ? id.left(q) : id;
    }
    // Is it already a raw YouTube videoId? (11 characters, no separators).
    if (s.size() == 11 && !s.contains(QLatin1Char('/'))
        && !s.contains(QLatin1Char('.')) && !s.contains(QLatin1Char(' ')))
        return s;
    return {};
}

void Catalog::setLiked(const QString &videoId, bool liked)
{
    // The id is normalised as in isLiked(): with an URL (or a local
    // file) the heart would never be marked.
    const QString id = videoIdOf(videoId);
    if (id.isEmpty())
        return;
    const bool had = m_likedIds.contains(id);
    if (liked && !had)
        m_likedIds.insert(id);
    else if (!liked && had)
        m_likedIds.remove(id);
    // The revision goes up even if nothing changed: the vote has already
    // been sent and the rows/heart must repaint with the locally decided
    // state.
    ++m_likedRevision;
    // The "Liked" list (LM) has gone stale anyway: its cache is dropped
    // (memory and disk) so the next open brings the fresh content from
    // YouTube Music.
    forgetCachedPlaylist(QStringLiteral("list:LM"));
    // And if the LM list is open right now: removing the heart makes the
    // row disappear at once (in YouTube that track is no longer in
    // "Liked"). Only in the "Liked" view: in other open lists the
    // unlike does not touch rows.
    if (!liked && m_openPlaylistId == QLatin1String("LM")) {
        bool removed = false;
        for (int k = 0; k < m_tracks.size(); k++) {
            if (videoIdOf(m_tracks.at(k).toMap()
                              .value(QStringLiteral("url")).toString())
                == videoId) {
                m_tracks.removeAt(k);
                removed = true;
                break;
            }
        }
        if (removed)
            emit changed();
    }
    // Persist the local set (keeping m_likedTs) so the startup paints the
    // heart at once and does not lose the vote that was just made.
    saveLikedToDisk();
    emit likedChanged();
}

void Catalog::toggleLiked(const QString &videoIdOrUrl, bool currentlyLiked)
{
    const QString id = videoIdOf(videoIdOrUrl);
    if (id.isEmpty()) {
        emit interactionDone(false,
                             QStringLiteral("La pista no es de YouTube"));
        return;
    }
    const bool next = !currentlyLiked;
    // Only change the local set if the vote can actually reach YouTube
    // Music. Before, setLiked() ran first and rateTrack() then aborted
    // silently (no session / helper busy), leaving a heart marked locally
    // that YTM never received: the two stayed out of sync indefinitely.
    if (!ytmLoggedIn()) {
        emit interactionDone(false,
                             tr("Inicia sesión en Ajustes para "
                                                "interactuar con YouTube Music"));
        return;
    }
    if (m_ytmProc.state() != QProcess::NotRunning) {
        emit interactionDone(false, tr("Hay una acción en curso"));
        return;
    }
    if (!ytmHelperReady()) {
        emit interactionDone(false,
                             tr("No se encontró el asistente de "
                                                "YouTube Music"));
        return;
    }
    qInfo() << "[ux] toggleLiked" << id << "->" << (next ? "LIKE" : "REMOVE");
    setLiked(id, next);
    rateTrack(id, next ? QStringLiteral("LIKE") : QStringLiteral("INDIFFERENT"));
}

void Catalog::refreshLikedSet()
{
    if (!ytmLoggedIn())
        return;

    // 1) Immediate load from disk (no network): the set is ready at once
    //    and the rows paint the heart without waiting for the fetch.
    if (loadLikedFromDisk()) {
        m_likedReady = true;
        ++m_likedRevision;
        emit likedChanged();
    }

    // 2) Automatic sync: the network query is always fired when there is
    //    a session (startup and login), not only when the cache expires.
    //    That way the "liked" you gave - or took away - somewhere else
    //    shows up on its own without pressing anything. It is asynchronous
    //    and cheap (one page of the internal API).
    launchLikedFetch();
}

// Starts the network fetch of the "liked" set (m_likedProc). It does not
// look at the TTL nor the cache: the lazy refresh (already filtered) and
// syncLiked() call it.
void Catalog::launchLikedFetch()
{
    qInfo() << "[ux] launchLikedFetch loggedIn" << ytmLoggedIn()
            << "proc" << m_likedProc.state();
    if (!ytmLoggedIn())
        return;
    if (m_likedProc.state() != QProcess::NotRunning) {
        m_likedPendingAfterBusy = true;
        return;
    }
    if (!ytmHelperReady())
        return;
    m_likedProc.setProgram(AppPaths::pythonProgram());
    m_likedProc.setArguments({ytmApiPath(), QStringLiteral("playlist"),
                              QStringLiteral("LM")});
    m_likedProc.start();
}

// ------------------------------------------------- "liked" cache ----

// JSON file next to the library state (library.json).
QString Catalog::likedFile()
{
    const QString dir = AppPaths::stateDir();
    QDir().mkpath(dir);
    return dir + QStringLiteral("/liked.json");
}

// Loads the set from disk; it leaves m_likedTs with its timestamp.
bool Catalog::loadLikedFromDisk()
{
    QFile f(likedFile());
    if (!f.open(QIODevice::ReadOnly))
        return false;
    const QJsonObject o = QJsonDocument::fromJson(f.readAll()).object();
    const QJsonArray ids = o.value(QStringLiteral("ids")).toArray();
    QSet<QString> set;
    for (const QJsonValue &v : ids) {
        const QString id = v.toString();
        if (!id.isEmpty())
            set.insert(id);
    }
    if (set.isEmpty())
        return false;
    m_likedIds = set;
    // The metadata is not stored on disk: until the next sync the home
    // falls back to the recently played tracks for its recommendations.
    m_likedTracks.clear();
    m_likedTs = qint64(o.value(QStringLiteral("ts")).toDouble());
    return true;
}

void Catalog::saveLikedToDisk() const
{
    QJsonArray ids;
    for (const QString &id : m_likedIds)
        ids.append(id);
    const QJsonObject o{
        {QStringLiteral("ts"), QJsonValue(double(m_likedTs))},
        {QStringLiteral("ids"), ids},
    };
    QSaveFile f(likedFile());
    if (f.open(QIODevice::WriteOnly)) {
        f.write(QJsonDocument(o).toJson(QJsonDocument::Compact));
        if (f.commit())
            QFile::setPermissions(likedFile(),
                                  QFile::ReadOwner | QFile::WriteOwner);
    }
}

// ------------------------------------------- list cache (memory) ----

// Normalises YouTube's `list=<id>`: the same list opened by URL, by id
// or from "my lists" shares a cache entry. The other targets
// (ytsearch..., SoundCloud, etc.) use the URL as it is.
QString Catalog::cacheKeyFor(const QString &target)
{
    static const QRegularExpression re(QStringLiteral("list=([A-Za-z0-9_-]+)"));
    const QRegularExpressionMatch m = re.match(target);
    if (m.hasMatch())
        return QStringLiteral("list:") + m.captured(1);
    return target;
}

void Catalog::cachePlaylist(const QString &key, const QVariantList &tracks,
                            const QString &title)
{
    if (key.isEmpty())
        return;
    if (!m_playlistCache.contains(key)) {
        m_cacheOrder.append(key);
        // RAM limit: evict the oldest ones above 24 entries.
        while (m_cacheOrder.size() > 24) {
            const QString old = m_cacheOrder.takeFirst();
            m_playlistCache.remove(old);
            m_playlistTitles.remove(old);
            m_playlistCacheAt.remove(old);
        }
    }
    m_playlistCache.insert(key, tracks);
    m_playlistTitles.insert(key, title);
}

void Catalog::forgetCachedPlaylist(const QString &key)
{
    m_playlistCache.remove(key);
    m_playlistTitles.remove(key);
    m_cacheOrder.removeAll(key);
    m_playlistCacheAt.remove(key);
    // The on-disk copy is dropped too: otherwise the next open would serve
    // it stale (e.g. after removing or reordering a track, or when forcing
    // the refresh of "Liked Music").
    m_cacheForgotten.insert(key);
    m_cacheDirty = true;
    m_cacheSaveTimer.start();
}

// Forgets the cached lists (memory and disk): the next open reloads them.
// It is used on sign out and to "refresh" the library.
void Catalog::invalidatePlaylistCache()
{
    m_playlistCache.clear();
    m_playlistTitles.clear();
    m_cacheOrder.clear();
    m_playlistCacheAt.clear();
    m_cacheForgotten.clear();
    // The file is forgotten too: without this, reopening an "invalidated"
    // list would be served from disk.
    QFile::remove(playlistsFile());
    m_cacheDirty = false;
}

// ------------------------------------------------- on-disk cache ----

// On-disk cache of the lists already loaded (it survives restarts). It
// lives in the user's cache, like the player's streams.json.
QString Catalog::playlistsFile()
{
    return QStandardPaths::writableLocation(QStandardPaths::CacheLocation)
           + QStringLiteral("/playlists.json");
}

// Reads the file on startup and seeds the in-memory cache with the most
// recent entries (respecting the RAM cap of cachePlaylist). It does not
// mark it dirty: what was read does not need to be written again. A
// corrupt or unreadable file is ignored.
void Catalog::loadPlaylistCache()
{
    QFile f(playlistsFile());
    if (!f.open(QIODevice::ReadOnly))
        return;
    QJsonParseError perr;
    const QJsonObject o = QJsonDocument::fromJson(f.readAll(), &perr).object();
    f.close();
    if (perr.error != QJsonParseError::NoError || o.isEmpty())
        return;

    // Chronological ascending order: when seeded with cachePlaylist() (FIFO of
    // 24) the most recent ones stay in memory, just as if they had been
    // opened.
    const qint64 now = QDateTime::currentSecsSinceEpoch();
    QList<QPair<qint64, QString>> order;
    order.reserve(o.size());
    for (auto it = o.constBegin(); it != o.constEnd(); ++it)
        order.append({qint64(it.value().toObject()
                                 .value(QStringLiteral("t")).toDouble()),
                      it.key()});
    std::sort(order.begin(), order.end(),
              [](const QPair<qint64, QString> &a,
                 const QPair<qint64, QString> &b) {
                  return a.first < b.first;
              });
    for (const auto &p : order) {
        const qint64 ts = p.first;
        if (ts <= 0 || now - ts > kPlaylistTtlSecs)
            continue;   // expired: it is not seeded (it will be pruned on save)
        const QJsonObject e = o.value(p.second).toObject();
        const QJsonArray arr = e.value(QStringLiteral("l")).toArray();
        if (arr.isEmpty())
            continue;
        QVariantList tracks;
        tracks.reserve(arr.size());
        for (const QJsonValue &v : arr)
            tracks.append(v.toObject().toVariantMap());
        cachePlaylist(p.second, tracks, e.value(QStringLiteral("n")).toString());
        m_playlistCacheAt.insert(p.second, ts);
    }
}

// Serves a list from the file (if it is still within the TTL) when it is
// not in memory. The fast path of run() uses it before firing any query.
bool Catalog::cachedPlaylistFromDisk(const QString &key, QVariantList *tracks,
                                     QString *title) const
{
    if (key.isEmpty() || m_cacheForgotten.contains(key))
        return false;
    QFile f(playlistsFile());
    if (!f.open(QIODevice::ReadOnly))
        return false;
    QJsonParseError perr;
    const QJsonObject o = QJsonDocument::fromJson(f.readAll(), &perr).object();
    f.close();
    if (perr.error != QJsonParseError::NoError || o.isEmpty())
        return false;
    const QJsonObject e = o.value(key).toObject();
    if (e.isEmpty())
        return false;
    const qint64 ts = qint64(e.value(QStringLiteral("t")).toDouble());
    const qint64 now = QDateTime::currentSecsSinceEpoch();
    if (ts <= 0 || now - ts > kPlaylistTtlSecs)
        return false;
    const QJsonArray arr = e.value(QStringLiteral("l")).toArray();
    if (arr.isEmpty())
        return false;
    QVariantList l;
    l.reserve(arr.size());
    for (const QJsonValue &v : arr)
        l.append(v.toObject().toVariantMap());
    if (tracks)
        *tracks = l;
    if (title)
        *title = e.value(QStringLiteral("n")).toString();
    return true;
}

// Marks a freshly loaded list with its timestamp and schedules the
// deferred dump (it does not write to disk on every load).
void Catalog::rememberPlaylistForDisk(const QString &key)
{
    if (key.isEmpty())
        return;
    m_cacheForgotten.remove(key);   // freshly loaded: there is nothing to forget any more
    m_playlistCacheAt.insert(key, QDateTime::currentSecsSinceEpoch());
    m_cacheDirty = true;
    m_cacheSaveTimer.start();
}

// Dumps the cache to disk. It starts from what was already in the file
// (old entries that did not fit in memory), merges it with the in-memory
// cache, prunes the expired ones and cuts to the 300 most recent entries.
void Catalog::savePlaylistCache()
{
    if (!m_cacheDirty)
        return;
    m_cacheDirty = false;
    const qint64 now = QDateTime::currentSecsSinceEpoch();

    // The file is written whole and compact; if it were corrupt it starts
    // from empty (the memory regenerates it).
    QJsonObject o;
    QFile f(playlistsFile());
    if (f.open(QIODevice::ReadOnly)) {
        o = QJsonDocument::fromJson(f.readAll()).object();
        f.close();
    }
    for (const QString &key : m_cacheForgotten)
        o.remove(key);
    m_cacheForgotten.clear();
    for (auto it = m_playlistCache.constBegin(); it != m_playlistCache.constEnd();
         ++it) {
        QJsonArray arr;
        for (const QVariant &v : it.value())
            arr.append(QJsonObject::fromVariantMap(v.toMap()));
        o.insert(it.key(),
                 QJsonObject{
                     {QStringLiteral("t"),
                      QJsonValue(double(m_playlistCacheAt.value(it.key(), now)))},
                     {QStringLiteral("n"), m_playlistTitles.value(it.key())},
                     {QStringLiteral("l"), arr},
                 });
    }

    // Pruning: out goes the expired stuff, and only the 300 most recent
    // entries stay.
    QList<QPair<qint64, QString>> items;
    items.reserve(o.size());
    for (auto it = o.constBegin(); it != o.constEnd(); ++it) {
        const qint64 ts = qint64(it.value().toObject()
                                     .value(QStringLiteral("t")).toDouble());
        if (ts <= 0 || now - ts > kPlaylistTtlSecs)
            continue;
        items.append({ts, it.key()});
    }
    std::sort(items.begin(), items.end(),
              [](const QPair<qint64, QString> &a,
                 const QPair<qint64, QString> &b) {
                  return a.first > b.first;   // most recent first
              });
    if (items.size() > kPlaylistCacheMax)
        items = items.mid(0, kPlaylistCacheMax);

    QJsonObject out;
    for (const auto &p : items)
        out.insert(p.second, o.value(p.second));

    QDir().mkpath(QFileInfo(playlistsFile()).absolutePath());
    QFile w(playlistsFile());
    if (w.open(QIODevice::WriteOnly | QIODevice::Truncate))
        w.write(QJsonDocument(out).toJson(QJsonDocument::Compact));
}

// ------------------------------------------------------------ login ----

bool Catalog::ytmLoggedIn() const
{
    // The cookies file is the ONLY source of truth. An update can leave a
    // stale "ok" state (or a ytm_session.json) while cookies.txt is gone:
    // without this check the app shows "Sesión iniciada" with no real
    // session, and every YTM call fails silently.
    QFile f(cookieFile());
    if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) {
        if (m_loginState == QLatin1String("ok"))
            const_cast<Catalog *>(this)->m_loginState.clear();
        return false;
    }
    const QList<QByteArray> lines = f.readAll().split('\n');
    for (const QByteArray &line : lines) {
        if (line.startsWith('#') || line.trimmed().isEmpty())
            continue;
        const QList<QByteArray> cols = line.split('\t');
        if (cols.size() >= 7) {
            const QByteArray name = cols.at(5).trimmed();
            if (name == "SAPISID" || name == "__Secure-3PAPISID"
                || name == "__Secure-1PAPISID") {
                // YouTube already rejected these cookies: do not claim a
                // session just because the file has a SAPISID.
                if (m_sessionRejected)
                    return false;
                return true;
            }
        }
    }
    // The file exists but has no session: a stale "ok" must not survive.
    if (m_loginState == QLatin1String("ok"))
        const_cast<Catalog *>(this)->m_loginState.clear();
    return false;
}

void Catalog::startStatusCheck()
{
    if (m_statusProc.state() != QProcess::NotRunning) {
        // The status process from startup may still be running with the
        // OLD cookies. Retry shortly so a fresh login is validated in this
        // same session (no restart needed). A polling timer is used instead
        // of `finished`: by the time the login poll calls us, the startup
        // process may already have finished and its signal was lost.
        if (!m_statusRetryPending) {
            m_statusRetryPending = true;
            QTimer::singleShot(600, this, [this]() {
                m_statusRetryPending = false;
                startStatusCheck();
            });
        }
        return;
    }
    if (!ytmHelperReady()) {
        if (m_loginState == QLatin1String("ok"))
            m_loginState.clear();
        return;
    }
    // On the phone the check is built into libytmcli.so; the first
    // argument is the .py path the desktop helper expects and the native
    // helper ignores.
    m_statusProc.setProgram(AppPaths::pythonProgram());
    m_statusProc.setArguments({helperPath(), QStringLiteral("status")});
    m_statusProc.start();
}

void Catalog::setLoginState(const QString &state)
{
    // Any path that reaches "ok" (fresh login, imported session, the status
    // check) means the cookies on disk are usable again.
    if (state == QLatin1String("ok"))
        m_sessionRejected = false;
    if (m_loginState == state)
        return;
    m_loginState = state;
    qInfo() << "[ux] loginState" << state;
    emit loginChanged();
    // On sign in, automatically bring the saved lists and the "liked"
    // set.
    if (state == QLatin1String("ok")) {
        forgetCachedPlaylist(QStringLiteral("list:LM"));
        refreshYtmLibrary();
        refreshLikedSet();
        // Safety net: if either query was busy and the finished() handler
        // had already run, the pending flag would never be consumed. Retry
        // once after the UI settles.
        QTimer::singleShot(1500, this, [this]() {
            if (m_libraryPendingAfterBusy && m_libraryRetryCount < 3) {
                m_libraryPendingAfterBusy = false;
                ++m_libraryRetryCount;
                refreshYtmLibrary();
            }
            if (m_likedPendingAfterBusy) {
                m_likedPendingAfterBusy = false;
                launchLikedFetch();
            }
        });
    }
}

void Catalog::handleLoginOutput()
{
    m_loginBuf += m_loginProc.readAll();
    int nl;
    while ((nl = m_loginBuf.indexOf('\n')) >= 0) {
        const QString line = QString::fromUtf8(m_loginBuf.left(nl)).trimmed();
        m_loginBuf.remove(0, nl + 1);
        if (line.startsWith(QLatin1String("LOGIN_URL "))) {
            m_loginUrl = line.mid(int(qstrlen("LOGIN_URL ")));
            emit loginChanged();
        } else if (line.startsWith(QLatin1String("STATUS error "))) {
            m_loginError = line.mid(int(qstrlen("STATUS error ")));
        }
    }
}

void Catalog::finishLogin(int code)
{
    if (m_loginCancel) {
        m_loginCancel = false;
        return;
    }
    // The login wrote a fresh cookies.txt: whatever YouTube rejected before
    // is no longer the session in use.
    if (code == 0)
        m_sessionRejected = false;
    if (code == 0 && ytmLoggedIn()) {
        m_loginError.clear();
        setLoginState(QStringLiteral("ok"));
    } else {
        if (m_loginError.isEmpty())
            m_loginError = tr("No se completó el inicio de sesión.");
        setLoginState(QStringLiteral("error"));
    }
}

void Catalog::loginYTM()
{
#ifndef Q_OS_ANDROID
    if (ytmLoggedIn()) {
        setLoginState(QStringLiteral("ok"));
        return;
    }
#endif
    // On the phone the stored cookies may be from a session YouTube
    // rejected: an explicit "sign in" always opens a fresh tab.
    if (m_loginProc.state() != QProcess::NotRunning)
        return;  // already waiting for the user
#ifdef Q_OS_ANDROID
    // Real login, like any modern app: an in-app Google tab (WebView)
    // opens, the session is captured when the sign-in lands on
    // YouTube Music, and a light poll turns the state over to "ok".
    m_loginError.clear();
    m_loginUrl.clear();
    m_loginBuf.clear();
    m_loginCancel = false;
    setLoginState(QStringLiteral("waiting"));
    const bool started = QJniObject::callStaticMethod<jboolean>(
        QStringLiteral("com/lotustuneremote/app/MainActivity")
            .toUtf8().constData(),
        "startYtmLogin",
        "(Ljava/lang/String;)Z",
        QJniObject::fromString(cookieFile()).object());
    if (!started) {
        m_loginError = QStringLiteral(
            "No se pudo abrir la pesta\u00f1a de Google.");
        setLoginState(QStringLiteral("error"));
        return;
    }
    QTimer *poll = new QTimer(this);
    poll->setInterval(700);
    connect(poll, &QTimer::timeout, this, [poll, this]() {
        if (m_loginState == QLatin1String("ok")) {
            poll->stop();
            poll->deleteLater();
            return;
        }
        if (m_loginCancel) {
            poll->stop();
            poll->deleteLater();
            m_loginCancel = false;
            setLoginState(QString());
            m_loginError.clear();
            return;
        }
        // A previous status check may have rejected the OLD cookies and
        // left m_sessionRejected set. ytmLoggedIn() checks that flag BEFORE
        // reading the file, so a fresh cookies.txt written by the WebView
        // still looks "not logged in" and the app stays "waiting" until a
        // restart. Clear the rejection as soon as the file has a SAPISID,
        // then ask YouTube to validate the new session.
        QFile f(cookieFile());
        bool freshSession = false;
        if (f.open(QIODevice::ReadOnly | QIODevice::Text)) {
            const QList<QByteArray> lines = f.readAll().split('\n');
            for (const QByteArray &line : lines) {
                const QList<QByteArray> cols = line.split('\t');
                if (cols.size() >= 7) {
                    const QByteArray name = cols.at(5).trimmed();
                    if (name == "SAPISID" || name == "__Secure-3PAPISID"
                        || name == "__Secure-1PAPISID") {
                        freshSession = true;
                        break;
                    }
                }
            }
        }
        if (freshSession) {
            m_sessionRejected = false;
            poll->stop();
            poll->deleteLater();
            m_loginError.clear();
            startStatusCheck();
        }
    });
    poll->start();
    return;
#endif
    if (!QFile::exists(helperPath())) {
        m_loginError = tr("Falta el asistente de login (ytm_login.py).");
        setLoginState(QStringLiteral("error"));
        return;
    }

    m_loginError.clear();
    m_loginUrl.clear();
    m_loginBuf.clear();
    m_loginCancel = false;
    setLoginState(QStringLiteral("waiting"));

    m_loginProc.setProgram(AppPaths::pythonProgram());
    m_loginProc.setArguments({helperPath(), QStringLiteral("login")});
    m_loginProc.start();
    if (!m_loginProc.waitForStarted(3000)) {
        m_loginError = tr("No se pudo abrir la ventana de Google.");
        setLoginState(QStringLiteral("error"));
    }
}

void Catalog::logoutYTM()
{
    if (m_loginProc.state() != QProcess::NotRunning) {
        m_loginCancel = true;
        m_loginProc.kill();
    }
    QFile::remove(cookieFile());
    QFile::remove(AppPaths::configDir()
                  + QStringLiteral("/ytm_session.json"));
    // The session is gone: forget the cached lists and the persisted
    // "liked" set.
    invalidatePlaylistCache();
    QFile::remove(likedFile());
    // The lists from the account must disappear at once: keeping them
    // made the app look still signed in until it was restarted.
    m_ytmLibrary.clear();
    m_libraryBusy = false;
    m_libraryPendingAfterBusy = false;
    m_libraryRetryCount = 0;
    m_libraryError.clear();
    emit libraryChanged();
    m_loginError.clear();
    m_sessionRejected = false;
    setLoginState(QString());
    // On sign out, forget the "liked" set.
    if (!m_likedIds.isEmpty() || m_likedReady) {
        m_likedIds.clear();
        m_likedReady = false;
        m_likedTs = 0;
        ++m_likedRevision;
        emit likedChanged();
    }
}

bool Catalog::handleOutput(const QByteArray &json)
{
    QJsonParseError perr;
    const QJsonObject root = QJsonDocument::fromJson(json, &perr).object();
    if (perr.error != QJsonParseError::NoError || root.isEmpty()) {
        fail(tr("Respuesta ilegible"));
        return false;
    }

    QVariantList list;
    const QJsonArray entries = root.value(QStringLiteral("entries")).toArray();
    if (!entries.isEmpty()) {
        for (const QJsonValue &v : entries) {
            const QVariantMap t = normalize(v.toObject().toVariantMap());
            if (!t.isEmpty())
                list.append(t);
        }
    } else {
        const QVariantMap t = normalize(root.toVariantMap());
        if (!t.isEmpty())
            list.append(t);
    }

    fillMissingThumbs(list);

    if (list.isEmpty()) {
        if (m_purpose == QLatin1String("search"))
            fail(tr("Nada encontrado para «%1»").arg(m_pendingTitle));
        else if (m_purpose == QLatin1String("radio"))
            fail(tr("No se pudo obtener la radio de YouTube Music"));
        else
            fail(tr("La playlist está vacía o no es accesible"));
        return false;
    }

    if (m_purpose == QLatin1String("search")) {
        m_results = list;
        if (!m_multiActive && !m_pendingTitle.isEmpty()) {
            const QString key = m_sources->activeId() + QLatin1Char('|')
                + m_pendingTitle.toLower();
            m_searchCache.insert(key, list);
            m_searchCacheTs.insert(key, QDateTime::currentSecsSinceEpoch());
        }
    } else if (isBackgroundPurpose(m_purpose)) {
        // The radio does not replace the queue: the player only uses it to
         // extend "up next" after the seed track. It is cached with its
         // normal key (list:RDAMVM<seed>), so the prefetch done in the
         // background from Home leaves the list ready and opening it from
         // "Recommended for you" is instant.
        cachePlaylist(m_pendingKey, list, m_pendingTitle);
        rememberPlaylistForDisk(m_pendingKey);
        emit radioReady(m_radioSeed, list);
        // If the user opened the radio by hand while it was loading, that
         // same result works as the open list (it is not downloaded
         // again).
        if (m_promotePending) {
            m_promotePending = false;
            m_tracks = list;
            m_tracksTitle = m_pendingTitle;
            emit tracksReady(list, m_pendingTitle);
        }
    } else {
        QString title = m_pendingTitle;
        if (title.isEmpty())
            title = root.value(QStringLiteral("title")).toString();
        if (title.isEmpty())
            title = QStringLiteral("Playlist");
        m_tracks = list;
        m_tracksTitle = title;
        // It is stored in the in-memory cache: reopening this list will be
         // instant.
        cachePlaylist(m_pendingKey, list, title);
        rememberPlaylistForDisk(m_pendingKey);
        qInfo() << "[catalog] About to emit tracksReady with " << list.size() << " tracks, title: " << title;
        emit tracksReady(list, title);
        qInfo() << "[catalog] Emitted tracksReady with " << list.size() << " tracks";
    }
    emit changed();
    return true;
}

// YT Music tags some shelf rows with the KIND in front of the artist
// ("Song - FloyyMenor y Cris Mj"). That prefix is not part of the name:
// it ended up saved as the artist in the history and the player showed
// it verbatim.
static QString artistWithoutKindPrefix(QString a)
{
    static const QRegularExpression re(
        QStringLiteral("^\\s*(?:canci[oó]n|v[ií]deo|song|video|"
                       "[aá]lbum|album|lista|playlist|artista|artist|"
                       "sencillo|single|radio)\\s*[•·|]\\s*"),
        QRegularExpression::CaseInsensitiveOption);
    const QRegularExpressionMatch m = re.match(a);
    if (m.hasMatch())
        a = a.mid(m.capturedLength());
    // YouTube Music artist columns often read "Isirecords and 2 more":
    // the "and N more" suffix is a UI hint, not part of the artist name.
    static const QRegularExpression moreRe(
        QStringLiteral("[,]?\\s+(?:and|y)\\s+\\d+\\s+(?:more|m[aá]s)\\s*$"),
        QRegularExpression::CaseInsensitiveOption);
    a = a.remove(moreRe).trimmed();
    return a;
}

// Video id of a watch url ("...?v=ID" or youtu.be/ID): the search entries
// and the queue carry the same one for the same song.
static QString videoIdOfUrl(const QString &url)
{
    static const QRegularExpression re(
        QStringLiteral("[?&]v=([A-Za-z0-9_-]{6,})"));
    const QRegularExpressionMatch m = re.match(url);
    if (m.hasMatch())
        return m.captured(1);
    static const QRegularExpression shortRe(
        QStringLiteral("youtu\\.be/([A-Za-z0-9_-]{6,})"));
    const QRegularExpressionMatch m2 = shortRe.match(url);
    return m2.hasMatch() ? m2.captured(1) : QString();
}

// On some YouTube Music lists the artist column carries the number of
// plays ("19 M reproducciones") instead of the artist. That text is never
// an artist, and saving it made the player show it and the home page build
// a radio named after it.
// YouTube writes some of these texts with non-breaking spaces ("3,3 M
// reproducciones") and Qt's \s does not match those. They are turned into
// plain spaces before looking at the text.
static QString plainSpaces(QString s)
{
    s.replace(QChar(0x00A0), QLatin1Char(' '));
    s.replace(QChar(0x202F), QLatin1Char(' '));
    s.replace(QChar(0x2009), QLatin1Char(' '));
    return s;
}

bool Catalog::looksLikePlayCount(const QString &a)
{
    static const QRegularExpression re(
        QStringLiteral("^\\s*[\\d.,]+\\s*"
                       "(?:[kmb]|mil|mill[oó]n(?:es)?|million)?\\s*"
                       "(?:reproducciones|reproducci[oó]n|plays?|"
                       "visualizaciones|vistas|views)\\s*$"),
        QRegularExpression::CaseInsensitiveOption);
    return re.match(plainSpaces(a)).hasMatch();
}

// YT Music often puts the upload channel (a label or a "topic" channel) in
// the channel/uploader column instead of the performer. When that name is a
// known label, a title shaped "Artista - Título" carries the real artist and
// is what the home radio cards must use.
QString Catalog::realArtistFromTitle(const QString &artist, const QString &title)
{
    static const QStringList labels{
        QStringLiteral("sumerian"), QStringLiteral("sumerian records"),
        QStringLiteral("fearless records"), QStringLiteral("riserecords"),
        QStringLiteral("rise records"), QStringLiteral("epitaph records"),
        QStringLiteral("epitaph"), QStringLiteral("warner records"),
        QStringLiteral("warner music"), QStringLiteral("atlantic records"),
        QStringLiteral("interscope records"), QStringLiteral("capitol records"),
        QStringLiteral("columbia records"), QStringLiteral("rca records"),
        QStringLiteral("universal music"), QStringLiteral("sony music"),
        QStringLiteral("top Dawg entertainment"), QStringLiteral("topdawg entertainment"),
        QStringLiteral("def jam records"), QStringLiteral("budget alien"),
        QStringLiteral("spinning")
    };
    QString a = plainSpaces(artist).trimmed();
    // "riserecords and 2 more" is a UI hint: strip it before matching the
    // label (the same cleanup normalize() does via artistWithoutKindPrefix).
    static const QRegularExpression moreRe(
        QStringLiteral("[,]?\\s+(?:and|y)\\s+\\d+\\s+(?:more|m[aá]s)\\s*$"),
        QRegularExpression::CaseInsensitiveOption);
    a = a.remove(moreRe).trimmed();
    const QString key = a.toLower();
    const bool known = labels.contains(key)
        || key.contains(QStringLiteral("-topic"))
        || key.endsWith(QStringLiteral(" records"))
        || key.endsWith(QStringLiteral(" recordings"))
        || key.endsWith(QStringLiteral(" music"));
    if (!known)
        return artist;

    const QString t = plainSpaces(title).trimmed();
    const int dash = t.indexOf(QLatin1String(" - "));
    if (dash <= 0)
        return artist;
    const QString real = t.left(dash).trimmed();
    return real.isEmpty() ? artist : real;
}

QVariantMap Catalog::normalize(const QVariantMap &e) const
{
    QVariantMap t;

    QString artist = e.value(QStringLiteral("channel")).toString();
    if (artist.isEmpty())
        artist = e.value(QStringLiteral("uploader")).toString();
    if (artist.isEmpty())
        artist = e.value(QStringLiteral("artist")).toString();
    artist = artistWithoutKindPrefix(artist);
    if (looksLikePlayCount(artist))
        artist.clear();

    // Flat SoundCloud entries carry the canonical permalink in webpage_url
    // (their url is an api.soundcloud.com/tracks/... API URL); YouTube flat
    // entries have no webpage_url and use url (already a watch URL).
    QString url = e.value(QStringLiteral("webpage_url")).toString();
    if (!url.startsWith(QLatin1String("http")))
        url = e.value(QStringLiteral("url")).toString();
    const QString id = e.value(QStringLiteral("id")).toString();
    const QString source = m_currentSource;

    if (!url.startsWith(QLatin1String("http"))) {
        if (source == QLatin1String("ytm") && !id.isEmpty())
            url = QStringLiteral("https://www.youtube.com/watch?v=") + id;
        else if (url.startsWith(QLatin1String("soundcloud.com/")))
            url = QStringLiteral("https://www.") + url;
        else
            return {};
    }

    QString title = e.value(QStringLiteral("title")).toString().trimmed();
    if (title.isEmpty()) {
        // Bare SoundCloud permalink stubs: rebuild a title from the slug
        // (https://soundcloud.com/user/my-love -> "My Love").
        const QUrl u(url);
        const QStringList segs =
            u.path().split(QLatin1Char('/'), Qt::SkipEmptyParts);
        if (u.host().contains(QLatin1String("soundcloud.com"))
            && segs.size() >= 2) {
            const QString slug =
                QUrl::fromPercentEncoding(segs.constLast().toUtf8());
            bool numeric = !slug.isEmpty();
            for (const QChar c : slug)
                numeric = numeric && c.isDigit();
            if (!numeric && !slug.isEmpty()) {
                title = slug;
                title.replace(QLatin1Char('-'), QLatin1Char(' '));
                title = title.trimmed();
            }
        }
    }
    if (title.isEmpty())
        return {};

    // A label/channel in the artist column is not the performer: for home
    // radios recover the artist from a "Artista - Título" title.
    artist = realArtistFromTitle(artist, title);

    if (artist.isEmpty()) {
        // SoundCloud permalink stubs without uploader: owner is the first
        // path segment (https://soundcloud.com/user/slug -> "user").
        const QUrl u(url);
        const QStringList segs =
            u.path().split(QLatin1Char('/'), Qt::SkipEmptyParts);
        if (u.host().contains(QLatin1String("soundcloud.com"))
            && segs.size() >= 2)
            artist = segs.constFirst();
    }

    // Thumbnail: if yt-dlp brings several resolutions, it takes the best one
     // that does not go over 480 px so it does not waste RAM; if there is
     // no valid one, the plain `thumbnail` string; and as a last resort
     // the last one of the list.
    QString thumb = e.value(QStringLiteral("thumbnail")).toString();
    const QVariantList thumbs = e.value(QStringLiteral("thumbnails")).toList();
    if (!thumbs.isEmpty()) {
        QString best;
        QString last;
        int bestDim = 0;
        for (const QVariant &tv : thumbs) {
            const QVariantMap tm = tv.toMap();
            const QString u = tm.value(QStringLiteral("url")).toString();
            if (u.isEmpty())
                continue;
            last = u;
            const int dim = qMax(tm.value(QStringLiteral("width")).toInt(),
                                 tm.value(QStringLiteral("height")).toInt());
            if (dim > 0 && dim <= 480 && dim > bestDim) {
                bestDim = dim;
                best = u;
            }
        }
        if (!best.isEmpty())
            thumb = best;
        else if (thumb.isEmpty())
            thumb = last;
    }

    t.insert(QStringLiteral("title"), title);
    t.insert(QStringLiteral("artist"), artist);
    t.insert(QStringLiteral("duration"), e.value(QStringLiteral("duration")).toDouble());
    t.insert(QStringLiteral("url"), url);
    t.insert(QStringLiteral("source"), source);
    if (thumb.isEmpty())
        thumb = coverFromUrl(id, url);
    t.insert(QStringLiteral("thumb"), thumb);
    // setVideoId of YouTube Music: it identifies the row of the track inside
    // the playlist it was in, needed to remove it with rmpl.
    const QString setId = e.value(QStringLiteral("setVideoId")).toString();
    if (!setId.isEmpty())
        t.insert(QStringLiteral("setId"), setId);
    // YouTube Music's likeStatus ("LIKE"/"DISLIKE"/"INDIFFERENT"): the
     // "liked" state that every track brings with a session, to paint
     // the row's heart.
    const QString like = e.value(QStringLiteral("likeStatus")).toString();
    if (!like.isEmpty())
        t.insert(QStringLiteral("liked"), like == QLatin1String("LIKE"));
    return t;
}

void Catalog::fail(const QString &message)
{
    m_error = message;
    qWarning() << "[catalog]" << message;
    emit changed();
}

void Catalog::dismissError()
{
    if (m_error.isEmpty())
        return;
    m_error.clear();
    emit changed();
}

// ------------------------------------------------------------- library ----

void Catalog::addPlaylist(const QString &name, const QString &url)
{
    const QString u = url.trimmed();
    if (u.isEmpty()) {
        fail(tr("Pega la URL de una playlist"));
        return;
    }
    for (const QVariant &v : m_playlists) {
        if (v.toMap().value(QStringLiteral("url")).toString() == u) {
            fail(tr("Esa playlist ya está guardada"));
            return;
        }
    }
    QVariantMap pl{
        {QStringLiteral("url"), u},
        {QStringLiteral("source"), m_sources->activeId()},
        {QStringLiteral("count"), 0},
    };
    QString n = name.trimmed();
    if (n.isEmpty())
        n = u.endsWith(QLatin1Char('/'))
                ? u.mid(u.lastIndexOf(QLatin1Char('/'), u.size() - 2) + 1)
                : u.section(QLatin1Char('='), -1);
    if (n.isEmpty())
        n = QStringLiteral("Playlist");
    pl.insert(QStringLiteral("name"), n);
    m_playlists.prepend(pl);
    while (m_playlists.size() > 25)
        m_playlists.removeLast();
    saveLibrary();
    emit libraryChanged();
    emit changed();
}

void Catalog::removePlaylist(int index)
{
    if (index < 0 || index >= m_playlists.size())
        return;
    m_playlists.removeAt(index);
    saveLibrary();
    emit libraryChanged();
}

void Catalog::addRecent(const QVariantMap &track)
{
    const QString url = track.value(QStringLiteral("url")).toString();
    if (url.isEmpty())
        return;
    // The same song can come back as a live version, a cover or another
    // edit with a different video id. Deduplicate by title + artist so
    // the history keeps one entry per song, not one per upload.
    const QString title = track.value(QStringLiteral("title")).toString().trimmed();
    const QString artist = track.value(QStringLiteral("artist")).toString().trimmed();
    QVariantMap merged = track;
    for (int i = m_recent.size() - 1; i >= 0; --i) {
        const QVariantMap old = m_recent.at(i).toMap();
        if (old.value(QStringLiteral("url")).toString() == url
            || (!title.isEmpty()
                && old.value(QStringLiteral("title")).toString().trimmed() == title
                && old.value(QStringLiteral("artist")).toString().trimmed() == artist)) {
            // The fresh track metadata must not drop the listening time
            // already recorded for this song. Without this, every play
            // reset "Más escuchado" to zero.
            const double heard = old.value(QStringLiteral("playedSeconds")).toDouble();
            if (heard > 0.0)
                merged.insert(QStringLiteral("playedSeconds"), heard);
            m_recent.removeAt(i);
        }
    }
    m_recent.prepend(merged);
    while (m_recent.size() > 12)
        m_recent.removeLast();
    saveLibrary();
    emit libraryChanged();
}

void Catalog::notePlayed(const QString &url, double seconds)
{
    if (url.isEmpty() || !(seconds > 0.0))
        return;
    // QML reports www.youtube.com URLs while the history stores
    // music.youtube.com ones: compare the video id, not the whole string.
    const QString id = videoIdOfUrl(url);
    bool changed = false;
    for (int i = 0; i < m_recent.size(); ++i) {
        QVariantMap m = m_recent.at(i).toMap();
        const QString rowUrl = m.value(QStringLiteral("url")).toString();
        if (id.isEmpty() ? (rowUrl != url) : (videoIdOfUrl(rowUrl) != id))
            continue;
        const double before = m.value(QStringLiteral("playedSeconds")).toDouble();
        m.insert(QStringLiteral("playedSeconds"), before + seconds);
        m_recent[i] = m;
        changed = true;
        break;
    }
    if (changed) {
        saveLibrary();
        // Do NOT emit libraryChanged(): that rebuilds every home card and
        // restarts radio prefetching on every five-second tick.
        emit listenTimeChanged();
    }
}

double Catalog::playedSeconds(const QString &url) const
{
    const QString id = videoIdOfUrl(url);
    for (const QVariant &v : m_recent) {
        const QVariantMap m = v.toMap();
        const QString rowUrl = m.value(QStringLiteral("url")).toString();
        if (id.isEmpty() ? (rowUrl == url) : (videoIdOfUrl(rowUrl) == id))
            return m.value(QStringLiteral("playedSeconds")).toDouble();
    }
    return 0.0;
}

QVariantList Catalog::mostListened(int limit) const
{
    QList<QPair<double, QVariantMap>> ranked;
    for (const QVariant &v : m_recent) {
        const QVariantMap m = v.toMap();
        const double secs = m.value(QStringLiteral("playedSeconds")).toDouble();
        if (secs > 0.0)
            ranked.append(qMakePair(secs, m));
    }
    std::sort(ranked.begin(), ranked.end(),
              [](const QPair<double, QVariantMap> &a,
                 const QPair<double, QVariantMap> &b) { return a.first > b.first; });
    QVariantList out;
    for (int i = 0; i < ranked.size() && i < limit; ++i)
        out.append(ranked.at(i).second);
    return out;
}

void Catalog::clearRecent()
{
    m_recent.clear();
    saveLibrary();
    emit libraryChanged();
}

void Catalog::loadLibrary()
{
    QFile f(stateFile());
    if (!f.open(QIODevice::ReadOnly))
        return;
    const QJsonObject o = QJsonDocument::fromJson(f.readAll()).object();
    const QJsonArray pls = o.value(QStringLiteral("playlists")).toArray();
    for (const QJsonValue &v : pls)
        m_playlists.append(v.toObject().toVariantMap());
    // The "recent" ones before v1 did not store `setId`, so it cannot be
     // known which ones played inside a playlist. They are tagged as
     // "legacy": they are not painted as loose songs, but they still feed
     // "Recommended for you" until they fall away on their own.
    const int schema = o.value(QStringLiteral("schema")).toInt();
    const QJsonArray rec = o.value(QStringLiteral("recent")).toArray();
    for (const QJsonValue &v : rec) {
        QVariantMap m = v.toObject().toVariantMap();
        if (schema < 1)
            m.insert(QStringLiteral("legacy"), true);
        // Old history: the artist may have been saved with the kind tag
        // in front ("Song - ..."). It is cleaned up on load.
        const QString a = m.value(QStringLiteral("artist")).toString();
        if (!a.isEmpty()) {
            const QString clean = artistWithoutKindPrefix(a);
            m.insert(QStringLiteral("artist"),
                     looksLikePlayCount(clean) ? QString() : clean);
        }
        m_recent.append(m);
    }
}

bool Catalog::exportLibrary(const QString &path)
{
    if (path.isEmpty())
        return false;
    saveLibrary();
    return QFile::copy(stateFile(), path);
}

// The home deck orders its radios by how many plays of that artist are saved
// on the phone (the listening history). Each artist keeps the track of their
// most recent play; only the order changes, never the cards themselves.
QVariantList Catalog::homeRadios() const
{
    struct Artist {
        QString name;
        int plays = 0;
        QVariantMap track;
    };
    QHash<QString, int> byName;
    QList<Artist> artists;
    for (const QVariant &v : m_recent) {
        const QVariantMap t = v.toMap();
        QString name = t.value(QStringLiteral("artist")).toString().trimmed();
        if (name.isEmpty() || looksLikePlayCount(name))
            continue;
        const QString key = faceKey(name);
        int pos = byName.value(key, -1);
        if (pos < 0) {
            pos = artists.size();
            byName.insert(key, pos);
            artists.append(Artist{name, 0, t});
        }
        Artist &a = artists[pos];
        ++a.plays;
        // m_recent is newest first: the first track seen stays the seed.
    }

    std::stable_sort(artists.begin(), artists.end(),
                     [](const Artist &x, const Artist &y) {
                         if (x.plays != y.plays)
                             return x.plays > y.plays;
                         return x.name.compare(y.name, Qt::CaseInsensitive) < 0;
                     });

    QVariantList out;
    QSet<QString> seen;
    const auto addRadio = [&](const QVariantMap &t, const QString &artist,
                              const QString &sub) {
        const QString key = faceKey(artist);
        if (artist.isEmpty() || seen.contains(key))
            return;
        seen.insert(key);
        QVariantMap r;
        r.insert(QStringLiteral("kind"), QStringLiteral("radio"));
        r.insert(QStringLiteral("title"), tr("Radio de %1").arg(artist));
        r.insert(QStringLiteral("sub"), sub);
        r.insert(QStringLiteral("icon"), QStringLiteral("radio"));
        r.insert(QStringLiteral("trackId"), videoIdOf(t.value(QStringLiteral("url")).toString()));
        r.insert(QStringLiteral("artist"), artist);
        const QString face = artistThumb(artist);
        r.insert(QStringLiteral("thumb"),
                 face.isEmpty() ? t.value(QStringLiteral("thumb")).toString() : face);
        out.append(r);
    };

    for (const Artist &a : artists)
        addRadio(a.track, a.name, a.track.value(QStringLiteral("title")).toString());
    for (const QVariant &v : m_likedTracks) {
        if (out.size() >= 10)
            break;
        const QVariantMap t = v.toMap();
        addRadio(t, t.value(QStringLiteral("artist")).toString().trimmed(),
                 t.value(QStringLiteral("title")).toString());
    }
    return out;
}

QVariantList Catalog::searchLibraryTracks(const QString &query) const
{
    return searchInLists(m_playlists, m_recent, query);
}

QVariantList Catalog::searchInLists(const QVariantList &playlists,
                                    const QVariantList &recent,
                                    const QString &query)
{
    const QString q = query.trimmed().toLower();
    QVariantList out;
    if (q.size() < 2)
        return out;
    QSet<QString> seen;
    const auto add = [&](const QVariantList &src, const QString &listName) {
        for (const QVariant &v : src) {
            const QVariantMap m = v.toMap();
            const QString title = m.value(QStringLiteral("title")).toString();
            const QString artist = m.value(QStringLiteral("artist")).toString();
            const QString url = m.value(QStringLiteral("url")).toString();
            const QString hay = title + QLatin1Char(' ') + artist;
            if (!hay.toLower().contains(q))
                continue;
            const QString key = url + QLatin1Char('|') + title;
            if (key.isEmpty() || seen.contains(key))
                continue;
            seen.insert(key);
            QVariantMap r;
            r.insert(QStringLiteral("title"), title);
            r.insert(QStringLiteral("artist"), artist);
            r.insert(QStringLiteral("thumb"), m.value(QStringLiteral("thumb")).toString());
            r.insert(QStringLiteral("url"), url);
            r.insert(QStringLiteral("listName"), listName);
            out.append(r);
            if (out.size() >= 30)
                return;
        }
    };
    add(recent, QStringLiteral("Historial"));
    for (const QVariant &v : playlists) {
        const QVariantMap pl = v.toMap();
        add(pl.value(QStringLiteral("tracks")).toList(),
            pl.value(QStringLiteral("name")).toString());
        if (out.size() >= 30)
            break;
    }
    return out;
}

bool Catalog::exportRecentCsv(const QString &path)
{
    if (path.isEmpty())
        return false;
    QStringList rows;
    rows.append(QStringLiteral("artist,title,url"));
    const auto csv = [](const QString &s) {
        QString v = s;
        v.replace(QLatin1Char('"'), QStringLiteral("\"\""));
        return QLatin1Char('"') + v + QLatin1Char('"');
    };
    for (const QVariant &v : m_recent) {
        const QVariantMap m = v.toMap();
        rows.append(csv(m.value(QStringLiteral("artist")).toString())
                    + QLatin1Char(',')
                    + csv(m.value(QStringLiteral("title")).toString())
                    + QLatin1Char(',')
                    + csv(m.value(QStringLiteral("url")).toString()));
    }
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate))
        return false;
    return f.write((rows.join(QLatin1Char('\n')) + QLatin1Char('\n')).toUtf8()) > 0;
}

bool Catalog::importLibrary(const QString &path)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return false;
    const QJsonDocument doc = QJsonDocument::fromJson(f.readAll());
    f.close();
    if (!doc.isObject())
        return false;
    const QJsonObject o = doc.object();
    const QJsonValue pls = o.value(QStringLiteral("playlists"));
    const QJsonValue rec = o.value(QStringLiteral("recent"));
    // A bad file must not wipe the current library.
    if (!pls.isArray() || !rec.isArray())
        return false;
    // Atomic replace: a failed write (full disk, permissions) must leave the
    // current library intact instead of truncating it before the write.
    QSaveFile dest(stateFile());
    if (!dest.open(QIODevice::WriteOnly))
        return false;
    if (dest.write(QJsonDocument(o).toJson(QJsonDocument::Indented)) < 0)
        return false;
    if (!dest.commit())
        return false;
    QFile::setPermissions(stateFile(), QFile::ReadOwner | QFile::WriteOwner);
    m_playlists.clear();
    m_recent.clear();
    loadLibrary();
    emit libraryChanged();
    return true;
}

void Catalog::saveLibrary() const
{
    QJsonArray pls, rec;
    for (const QVariant &v : m_playlists)
        pls.append(QJsonObject::fromVariantMap(v.toMap()));
    for (const QVariant &v : m_recent)
        rec.append(QJsonObject::fromVariantMap(v.toMap()));
    const QJsonObject o{{QStringLiteral("schema"), 1},
                        {QStringLiteral("playlists"), pls},
                        {QStringLiteral("recent"), rec}};
    QSaveFile f(stateFile());
    if (f.open(QIODevice::WriteOnly)) {
        f.write(QJsonDocument(o).toJson(QJsonDocument::Indented));
        if (f.commit())
            QFile::setPermissions(stateFile(),
                                  QFile::ReadOwner | QFile::WriteOwner);
    }
}

// ---- the session of YouTube Music -----------------------------------------

bool Catalog::exportSession(const QString &path)
{
    QFile f(AppPaths::cookiesFile());
    if (!f.open(QIODevice::ReadOnly))
        return false;
    QJsonArray cookies;
    const QList<QByteArray> lines = f.readAll().split('\n');
    for (const QByteArray &lb : lines) {
        const QString line = QString::fromUtf8(lb).trimmed();
        if (line.isEmpty() || line.startsWith(QLatin1Char('#')))
            continue;
        const QStringList f2 = line.split(QLatin1Char('\t'));
        if (f2.size() < 7)
            continue;
        QJsonObject c;
        c[QStringLiteral("domain")] = f2.at(0);
        c[QStringLiteral("path")] = f2.at(2);
        c[QStringLiteral("secure")] = f2.at(3);
        c[QStringLiteral("expires")] = f2.at(4);
        c[QStringLiteral("name")] = f2.at(5);
        c[QStringLiteral("value")] = f2.at(6);
        cookies.append(c);
    }
    f.close();
    if (cookies.isEmpty())
        return false;

    QJsonObject root;
    root[QStringLiteral("app")] = QStringLiteral("lotus-tune");
    root[QStringLiteral("version")] = QStringLiteral("1");
    root[QStringLiteral("cookies")] = cookies;

    QSaveFile out(path);
    if (!out.open(QIODevice::WriteOnly))
        return false;
    const QByteArray data = QJsonDocument(root).toJson(QJsonDocument::Indented);
    if (out.write(data) < 0)
        return false;
    if (!out.commit())
        return false;
    QFile::setPermissions(path, QFile::ReadOwner | QFile::WriteOwner);
    return true;
}

bool Catalog::importSession(const QString &path)
{
    QString at = path;
#ifdef Q_OS_ANDROID
    if (path.startsWith(QLatin1String("content:"))) {
        // The system picker hands out content:// URIs QFile cannot open:
        // stage the picked file into our private cache first (Java).
        const QJniObject j = QJniObject::callStaticObjectMethod(
            QStringLiteral("com/lotustuneremote/app/MainActivity")
                .toUtf8().constData(),
            "copyUriToCache",
            "(Ljava/lang/String;)Ljava/lang/String;",
            QJniObject::fromString(path).object());
        if (!j.isValid())
            return false;
        at = j.toString();
        if (at.isEmpty())
            return false;
    }
#endif
    QFile f(at);
    if (!f.open(QIODevice::ReadOnly))
        return false;
    const QJsonObject root = QJsonDocument::fromJson(f.readAll()).object();
    f.close();
    const QJsonArray cookies = root.value(QStringLiteral("cookies")).toArray();
    if (cookies.isEmpty())
        return false;

    const QString target = AppPaths::cookiesFile();
    QDir().mkpath(QFileInfo(target).absolutePath());
    QFile out(target);
    if (!out.open(QIODevice::WriteOnly | QIODevice::Truncate))
        return false;
    out.write("# Netscape HTTP Cookie File\n");
    out.write("# Exported by LotusTune\n\n");
    for (const QJsonValue &v : cookies) {
        const QJsonObject c = v.toObject();
        out.write(QStringLiteral("%1\tFALSE\t%2\t%3\t%4\t%5\t%6\n")
                     .arg(c.value(QStringLiteral("domain")).toString(),
                          c.value(QStringLiteral("path")).toString(),
                          c.value(QStringLiteral("secure")).toString(),
                          c.value(QStringLiteral("expires")).toString(),
                          c.value(QStringLiteral("name")).toString(),
                          c.value(QStringLiteral("value")).toString())
                     .toUtf8());
    }
    out.close();
    // The session file is in place: flip the login state without needing
    // to restart the app.
    setLoginState(ytmLoggedIn() ? QStringLiteral("ok") : QString());
    return true;
}

// ---- photos of the artists (the face of their radio) ---------------------

QString Catalog::facesFile()
{
    return QStandardPaths::writableLocation(QStandardPaths::CacheLocation)
           + QStringLiteral("/artistfaces.json");
}

QString Catalog::faceKey(const QString &name)
{
    return name.trimmed().toLower();
}

QString Catalog::artistThumb(const QString &name) const
{
    return m_artistFaces.value(faceKey(name));
}

void Catalog::ensureArtistThumb(const QString &name)
{
    const QString clean = name.trimmed();
    if (clean.isEmpty())
        return;
    // Known already (even if it has no photo: that is also an answer).
    if (m_artistFaces.contains(faceKey(clean)))
        return;
    if (m_faceName == clean || m_faceQueue.contains(clean))
        return;
    if (m_faceQueue.size() >= 24)      // the home deck asks for 10 at most
        return;
    m_faceQueue.append(clean);
    startNextFace();
}

void Catalog::startNextFace()
{
    if (m_faceProc.state() != QProcess::NotRunning || m_faceQueue.isEmpty())
        return;
    m_faceName = m_faceQueue.takeFirst();
    m_faceProc.setProgram(AppPaths::pythonProgram());
    m_faceProc.setArguments({ytmApiPath(), QStringLiteral("artists"), m_faceName});
    m_faceProc.start();
}

void Catalog::saveFaces() const
{
    QJsonObject o;
    for (auto it = m_artistFaces.cbegin(); it != m_artistFaces.cend(); ++it)
        o.insert(it.key(), it.value());
    QFile f(facesFile());
    if (f.open(QIODevice::WriteOnly | QIODevice::Truncate))
        f.write(QJsonDocument(o).toJson(QJsonDocument::Compact));
}
