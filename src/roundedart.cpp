#include "roundedart.h"
#include "wash.h"

#include <QColor>
#include <QDateTime>
#include <QCryptographicHash>
#include <QImage>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPainter>
#include <QPainterPath>
#include <QTimer>
#include <QUrl>

namespace {

// Sube la saturacion sin tocar el valor (HSV). Se usa en el fondo
// desenfocado de la lista: el blur del wash apaga el color y la pagina
// quedaba gris.
QImage boostSaturation(const QImage &src, qreal factor)
{
    if (src.isNull() || factor == 1.0)
        return src;
    QImage out = src.convertToFormat(QImage::Format_RGB32);
    for (int y = 0; y < out.height(); ++y) {
        auto *line = reinterpret_cast<QRgb *>(out.scanLine(y));
        for (int x = 0; x < out.width(); ++x) {
            QColor c = QColor::fromRgb(line[x]);
            int h, s, v;
            c.getHsv(&h, &s, &v);
            s = qBound(0, int(s * factor), 255);
            line[x] = QColor::fromHsv(h, s, v).rgb();
        }
    }
    return out;
}

// The key identifies the combination (candidates + slot + radius + dpr).
// It travels in the provider's URL, so it is summarised with a hash.
QString makeKey(const QStringList &candidates, int boxW, int boxH, int radius,
                qreal scale, int blur = 0)
{
    QCryptographicHash h(QCryptographicHash::Sha1);
    for (const QString &c : candidates)
        h.addData(c.toUtf8());
    h.addData(QByteArray::number(boxW));
    h.addData(QByteArray::number(boxH));
    h.addData(QByteArray::number(radius));
    h.addData(QByteArray::number(qRound(scale * 100)));
    // Blurred and sharp jobs are different images: the strength is part
    // of the key (an open list and its header background never collide).
    if (blur > 0)
        h.addData(QByteArray("blur").append(QByteArray::number(blur)));
    return h.result().toHex().left(16);
}

// Only the candidates that can be downloaded (http/https).
QStringList usable(const QStringList &candidates)
{
    QStringList real;
    for (const QString &c : candidates) {
        const QUrl u(c);
        if (u.isEmpty())
            continue;
        const QString scheme = u.scheme();
        // A locally cached cover (Downloads writes cover.jpg) is as good
        // as a remote one: it survives the expiry of YouTube's signed
        // URLs and works offline.
        if (scheme != QStringLiteral("http") && scheme != QStringLiteral("https")
                && scheme != QStringLiteral("file"))
            continue;
        real << c;
    }
    return real;
}

// Is it YouTube's "no cover" grey frame? A BLACK-AND-WHITE photo is not:
// some artists and albums only have B&W artwork and it was being thrown
// away (the slot stayed empty). The placeholder is a flat grey block, so
// what gives it away is the (lack of) contrast, not the colour.
bool flatGrey(const QImage &img)
{
    if (!img.allGray())
        return false;
    const QImage s = img.scaled(32, 32, Qt::IgnoreAspectRatio,
                                Qt::SmoothTransformation)
                        .convertToFormat(QImage::Format_RGB32);
    int lo = 255, hi = 0;
    for (int y = 0; y < s.height(); ++y) {
        const QRgb *row = reinterpret_cast<const QRgb *>(s.constScanLine(y));
        for (int x = 0; x < s.width(); ++x) {
            const int v = qGray(row[x]);
            lo = qMin(lo, v);
            hi = qMax(hi, v);
        }
    }
    return (hi - lo) < 12;
}

} // namespace

RoundedArt::RoundedArt(QObject *parent)
    : QObject(parent), m_net(new QNetworkAccessManager(this))
{
}

QString RoundedArt::url(const QString &src, int boxW, int boxH, int radius,
                         qreal scale)
{
    return url(QStringList{src}, boxW, boxH, radius, scale);
}

QString RoundedArt::url(const QStringList &candidates, int boxW, int boxH,
                         int radius, qreal scale)
{
    return urlBlurred(candidates, boxW, boxH, radius, scale, 0);
}

QString RoundedArt::urlBlurred(const QStringList &candidates, int boxW, int boxH,
                               int radius, qreal scale, int blur)
{
    const QStringList real = usable(candidates);
    if (real.isEmpty() || boxW <= 0 || boxH <= 0)
        return QString();

    const QString key = makeKey(real, boxW, boxH, radius, scale, blur);
    int version = 0;
    bool needStart = false;
    {
        QMutexLocker lock(&m_mutex);
        auto it = m_jobs.find(key);
        if (it == m_jobs.end()) {
            Job job;
            job.candidates = real;
            job.boxW = boxW;
            job.boxH = boxH;
            job.radius = radius;
            job.scale = scale > 0 ? scale : 1.0;
            job.blur = blur;
            m_jobs.insert(key, job);
            // Every size (and every radius) is a different job with its own
            // image: without a limit the map grows with every resize of
            // the window.
            while (m_jobs.size() > 128) {
                // QHash has no insertion order: never evict a job that still
                // has a live QNetworkReply, or its finished handler finds no
                // job and the QML never gets "ready" (blank cover forever).
                auto victim = m_jobs.end();
                for (auto it = m_jobs.begin(); it != m_jobs.end(); ++it) {
                    // A live reply's finished handler looks the job up again;
                    // removing it leaves the QML waiting for "ready" forever.
                    if (it->started && !it->done && !it->failed)
                        continue;
                    if (it->done) { victim = it; break; }
                    if (victim == m_jobs.end()
                        || (!it->started && victim->started)
                        || (it->failed && !victim->failed))
                        victim = it;
                }
                if (victim == m_jobs.end())
                    break;   // all in flight: let them finish
                m_jobs.erase(victim);
            }
            needStart = true;
        } else {
            version = it->version;
            const qint64 now = QDateTime::currentMSecsSinceEpoch();
            if (!it->started && !it->done) {
                it->started = true;
                it->lastTryMs = now;
                needStart = true;
            } else if (it->failed && !it->done && it->attempts < 3
                       && now - it->lastTryMs > 15000) {
                // Every candidate failed last time: retry, but only after a
                // pause so a burst of ready signals cannot exhaust attempts.
                it->failed = false;
                it->started = true;
                it->attempts++;
                it->lastTryMs = now;
                needStart = true;
            }
        }
    }
    if (needStart)
        start(key);

    // While the photo is not processed NO url is returned: the QML leaves
    // the slot empty (without asking for an image that does not exist yet)
    // and paints it when the "ready" signal arrives.
    {
        QMutexLocker lock(&m_mutex);
        auto it = m_jobs.constFind(key);
        if (it == m_jobs.constEnd() || !it->done)
            return QString();
        version = it->version;
    }
    return QStringLiteral("image://rart/%1?v=%2").arg(key).arg(version);
}

QString RoundedArt::key(const QStringList &candidates, int boxW, int boxH,
                         int radius, qreal scale) const
{
    const QStringList real = usable(candidates);
    if (real.isEmpty() || boxW <= 0 || boxH <= 0)
        return QString();
    return makeKey(real, boxW, boxH, radius, scale);
}

QString RoundedArt::keyBlurred(const QStringList &candidates, int boxW, int boxH,
                               int radius, qreal scale, int blur) const
{
    const QStringList real = usable(candidates);
    if (real.isEmpty() || boxW <= 0 || boxH <= 0)
        return QString();
    return makeKey(real, boxW, boxH, radius, scale, blur);
}

QImage RoundedArt::image(const QString &key) const
{
    QMutexLocker lock(&m_mutex);
    auto it = m_jobs.constFind(key);
    if (it == m_jobs.constEnd())
        return QImage();
    return it->image;
}

void RoundedArt::emitReadyLater(const QString &key)
{
    QMetaObject::invokeMethod(this, [this, key]() { emit ready(key); },
                              Qt::QueuedConnection);
}

void RoundedArt::start(const QString &key)
{
    bool done = false;
    {
        QMutexLocker lock(&m_mutex);
        auto it = m_jobs.find(key);
        if (it == m_jobs.end())
            return;
        for (const QString &c : it->candidates) {
            auto orig = m_originals.constFind(c);
            if (orig == m_originals.constEnd())
                continue;
            const QImage img = process(*orig, it->boxW, it->boxH, it->radius,
                                       it->scale, it->blur);
            it->image = img;
            it->done = true;
            it->version++;
            done = true;
            break;
        }
    }
    if (done) {
        // Served from memory: starting the whole network cascade again here
        // re-downloaded the same cover on every card recycle.
        emitReadyLater(key);
        return;
    }
    {
        QMutexLocker lock(&m_mutex);
        auto it = m_jobs.find(key);
        if (it != m_jobs.end())
            it->lastTryMs = QDateTime::currentMSecsSinceEpoch();
    }
    tryNext(key, 0);
}

void RoundedArt::tryNext(const QString &key, int index)
{
    QStringList candidates;
    int boxW = 0, boxH = 0, radius = 0, blur = 0;
    qreal scale = 1.0;
    QImage fallback;
    {
        QMutexLocker lock(&m_mutex);
        auto it = m_jobs.find(key);
        if (it == m_jobs.end())
            return;
        if (it->done)
            return;
        candidates = it->candidates;
        boxW = it->boxW;
        boxH = it->boxH;
        radius = it->radius;
        scale = it->scale;
        blur = it->blur;
        fallback = it->fallback;
    }
    if (index >= candidates.size()) {
        // Every candidate failed. If a small picture was downloaded it is
        // used now — never a black-and-white placeholder though (for
        // those the slot keeps its gradient). The job is marked as
        // failed so the next request tries it again.
        if (fallback.isNull() || flatGrey(fallback)) {
            {
                QMutexLocker lock(&m_mutex);
                auto it = m_jobs.find(key);
                if (it != m_jobs.end())
                    it->failed = true;
            }
            // The QML asks for the url again: the job starts over.
            emitReadyLater(key);
            return;
        }
        const QImage img = process(fallback, boxW, boxH, radius, scale, blur);
        {
            QMutexLocker lock(&m_mutex);
            auto it = m_jobs.find(key);
            if (it == m_jobs.end())
                return;
            it->image = img;
            it->done = true;
            it->version++;
        }
        emitReadyLater(key);
        return;
    }

    const QString url = candidates.at(index);
    // Cached file: read it right here, no network request.
    if (QUrl(url).isLocalFile()) {
        QImage src(QUrl(url).toLocalFile());
        if (src.isNull()) {
            tryNext(key, index + 1);
            return;
        }
        const QImage img = process(src, boxW, boxH, radius, scale, blur);
        {
            QMutexLocker lock(&m_mutex);
            auto it = m_jobs.find(key);
            if (it == m_jobs.end())
                return;
            it->image = img;
            it->done = true;
            it->version++;
        }
        emitReadyLater(key);
        return;
    }
    QNetworkRequest req{QUrl(url)};
    req.setTransferTimeout(2500);
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                     QNetworkRequest::NoLessSafeRedirectPolicy);
    QNetworkReply *reply = m_net->get(req);
    // Safety net: if this candidate does not answer in 2.5 s (a URL that
    // hangs, a CDN that does not respond) it is aborted and the next one is
    // tried. An empty cover for four seconds looked like a slow app start.
    QTimer::singleShot(2500, reply, [this, reply, key, index]() {
        if (reply->isRunning()) {
            reply->abort();
        }
    });
    QObject::connect(reply, &QNetworkReply::finished, this,
                     [this, reply, key, index, url, boxW, boxH, radius, scale, blur]() {
        reply->deleteLater();
        if (reply->error() != QNetworkReply::NoError) {
            tryNext(key, index + 1);
            return;
        }
        QImage src = QImage::fromData(reply->readAll());
        if (src.isNull()) {
            tryNext(key, index + 1);
            return;
        }
        // The YouTube cascade sometimes answers with a 120x90 grey frame
        // instead of the real cover: it is kept as a fallback (better than
        // an empty slot) and the next candidate is tried first.
        if (flatGrey(src) || src.width() < 100 || src.height() < 100) {
            {
                QMutexLocker lock(&m_mutex);
                auto it = m_jobs.find(key);
                if (it == m_jobs.end())
                    return;
                it->fallback = src;
            }
            tryNext(key, index + 1);
            return;
        }

        {
            QMutexLocker lock(&m_mutex);
            // Keep the photo so another box size does not re-download it,
            // but cap it: a full 544 px ARGB copy costs ~1.2 MB each and
            // 24 of them added ~28 MB to the phone's native heap. The
            // processed cover is small anyway, so 320 px is plenty.
            QImage keep = src;
            if (keep.width() > 320 || keep.height() > 320)
                keep = keep.scaled(320, 320, Qt::KeepAspectRatio,
                                   Qt::FastTransformation);
            m_originals.insert(url, keep);
            m_originalOrder.removeAll(url);
            m_originalOrder << url;
            while (m_originalOrder.size() > 8) {
                m_originals.remove(m_originalOrder.takeFirst());
            }
        }

        const QImage img = process(src, boxW, boxH, radius, scale, blur);
        {
            QMutexLocker lock(&m_mutex);
            auto it = m_jobs.find(key);
            if (it == m_jobs.end())
                return;
            it->image = img;
            it->done = true;
            it->version++;
        }
        emitReadyLater(key);
    });
}

QImage RoundedArt::process(const QImage &src, int boxW, int boxH, int radius,
                           qreal scale, int blur)
{
    if (src.isNull() || boxW <= 0 || boxH <= 0)
        return QImage();

    const qreal s = scale > 0 ? scale : 1.0;
    const int w = qMax(1, qRound(boxW * s));
    const int h = qMax(1, qRound(boxH * s));
    const int r = qBound(0, qRound(radius * s), qMin(w, h) / 2);

    // Centre crop (KeepAspectRatioByExpanding + centre crop =
    // PreserveAspectCrop) and the corner mask.
    QImage scaled = src.scaled(w, h, Qt::KeepAspectRatioByExpanding,
                               Qt::SmoothTransformation);
    const int x = (scaled.width() - w) / 2;
    const int y = (scaled.height() - h) / 2;
    scaled = scaled.copy(x, y, w, h);

    // Desenfoque de verdad (CPU): el mismo pipeline del wash. El backend
    // de Qt es software, asi que un MultiEffect no dibujaria nada.
    if (blur > 0) {
        // `blur` = numero de pasadas (1-3). El pipeline del wash trabaja
        // en 480x480 y devuelve ese tamano: se vuelve al tamano del hueco
        // para que la imagen no se quede en una esquina.
        for (int i = 0; i < qBound(1, blur, 3); ++i)
            scaled = Wash::blurPipeline(scaled);
        // El blur del wash devuelve 480x480: se vuelve al tamano del hueco.
        scaled = scaled.scaled(w, h, Qt::IgnoreAspectRatio,
                               Qt::SmoothTransformation);
        // La referencia no deja el fondo gris: lo tiñe con el color de la
        // portada. Se sube la saturacion (sobre 480 px, es barato) para
        // que el velo se lea como color y no como una mancha.
        scaled = boostSaturation(scaled, 1.45);
    }

    QImage out(w, h, QImage::Format_ARGB32_Premultiplied);
    out.fill(Qt::transparent);
    {
        QPainter p(&out);
        p.setRenderHint(QPainter::Antialiasing, true);
        if (r > 0) {
            QPainterPath path;
            path.addRoundedRect(QRectF(0, 0, w, h), r, r);
            p.setClipPath(path);
        }
        p.drawImage(0, 0, scaled);
    }
    return out;
}

RoundedArtProvider::RoundedArtProvider(RoundedArt *art)
    : QQuickImageProvider(QQuickImageProvider::Image), m_art(art)
{
}

QImage RoundedArtProvider::requestImage(const QString &id, QSize *size,
                                         const QSize &requestedSize)
{
    Q_UNUSED(requestedSize);
    // The key goes before the «?v=…».
    const QString key = id.section(QLatin1Char('?'), 0, 0);
    const QImage img = m_art->image(key);
    if (size)
        *size = img.size();
    return img;
}
