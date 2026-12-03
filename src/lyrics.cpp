#include "lyrics.h"
#include "paths.h"

#include "player.h"

#include <functional>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QDateTime>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QRegularExpression>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>
#include <QHash>
#include <QCryptographicHash>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QTimer>
#include <QUrlQuery>
#include <QVariantMap>
#include <QXmlStreamReader>

#include <algorithm>

#include <QDebug>

// Source mix: FollowTheLyrics (LRCLIB, NetEase, Liriqo) plus Apple Music
// via lrc.red, which covers the songs the three others do not know.
namespace {
constexpr bool kOnlySelectedSources = true;
// Musixmatch richsync is the widest word-level catalogue. Its public
// android client token works without a paid key; when it asks for a captcha
// the app already reuses the cached token and retries.
constexpr bool kEnableMusixmatch = true;
}

// Helpers of the lyrics alignment (they are defined next to the
// Musixmatch code, further down).
static QString normLine(const QString &t);
static QStringList wordsOf(const QString &s);
static bool isInstrumental(const QString &norm);
static bool isNoteOnly(const QString &text);
static bool isStale(QNetworkReply *reply, const QString &key,
                    const QString &currentKey, int currentGen);

// LRCLIB: public API, no key. GET returns the best match (or 404); search
// returns a list. The User-Agent is required out of courtesy to the service
// (and so that we are not blocked as an anonymous client).
static const char *kUserAgent = "LotusTune/0.1 (https://github.com/lotus-tune)";
static const char *kApiGet = "https://lrclib.net/api/get";
static const char *kApiSearch = "https://lrclib.net/api/search";
// NetEase Cloud Music: also without a key. /api/search/get finds the song id
// and /song/lyric returns the LRC in "lrc.lyric". It is our plan C when
// LRCLIB only has plain text (without timestamps).
static const char *kNeteaseSearch = "https://music.163.com/api/search/get";
static const char *kNeteaseLyric = "https://music.163.com/api/song/lyric";
// ---- YouTube Music (first source) --------------------------------------
// Internal API of the YouTube Music web/mobile client. It carries no
// authorisation key and no cookies: it is queried anonymously (see the note
// in lyrics.h) with the same public key the web player uses.
static const char *kYtmApi = "https://music.youtube.com/youtubei/v1/";
static const char *kYtmKey = "AIzaSyC9XL3ZjWddXya6X74dJoCTL-WEYFDNX30";
static const char *kYtmWebClient = "WEB_REMIX";
static const char *kYtmWebVersion = "1.20241001.01.00";
static const char *kYtmAndroidClient = "ANDROID_MUSIC";
static const char *kYtmAndroidVersion = "7.27.52";
static const char *kYtmWebUa =
    "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 "
    "(KHTML, like Gecko) Chrome/124.0.0.0 Safari/537.36";
static const char *kYtmAppUa =
    "com.google.android.apps.youtube.music/7.27.52 "
    "(Linux; U; Android 14) gzip";
// YouTube Music search params with the "Songs" filter.
static const char *kYtmSearchParams = "EgWKAQIIAWoKEAoQAxAEEAkQBQ==";
// How many videos are tried before giving up on YouTube Music. Each
// attempt is two short requests (next + browse); with 3 we cover the
// cases where the official video has no lyrics and the alternative upload
// does.
static const int kYtmMaxCandidates = 3;
// Enough for home networks; it avoids staying "loading" forever.
static const int kTimeoutMs = 10000;
// lrc.red: a public catalogue of lyrics in the TTML format of Apple Music
// (the timing of every word and the voice that sings every line). It is
// the one the desktop player uses and it needs no key and no account.
static const char *kLrcRedSearch = "https://lyrics-api.binimum.org/";
static const char *kLrcRedAgent =
    "LotusTune/1.0 (https://github.com/LotsV8pro/lotus-tune)";

Lyrics::Lyrics(QObject *parent)
    : QObject(parent)
    , m_net(new QNetworkAccessManager(this))
{
    m_publishTimer = new QTimer(this);
    m_publishTimer->setSingleShot(true);
    connect(m_publishTimer, &QTimer::timeout, this, &Lyrics::publishFinal);
}

// Normalises for comparison: no capitals, no accents, no spaces, no
// punctuation.
static QString norm(const QString &s)
{
    static const QRegularExpression junk(
        QStringLiteral("[^\\p{L}\\p{N}]+"));
    return s.normalized(QString::NormalizationForm_KD)
        .toLower()
        .remove(junk);
}

// Two sources can contribute the same phrase at the same instant (the
// adlib merge in pickWorded, a cache line kept beside its timed copy).
// Merge those copies: keep the richer one, drop the other. A real repeat
// seconds later is a different line and stays.
// One source may also write an adlib into the same line ("Mmm, stand up and
// fight" vs "stand up and fight"). Compare with the little lead-in syllables
// stripped ("mmm", "oh", "yeah"...) so those copies collapse too.
static QString stripLeadIn(QString s)
{
    s = s.trimmed();
    static const QRegularExpression lead(
        QStringLiteral("^(?:mmm+|mm+|oh+|ooh+|ah+|yeah+|hey+|ha+|wo+|"
                       "la+|na+|mmm,|oh,|yeah,|hey,)\\s*[-–—:]?\\s*"),
        QRegularExpression::CaseInsensitiveOption);
    for (int i = 0; i < 3; ++i) {
        const QString before = s;
        s.remove(lead);
        if (s == before)
            break;
    }
    return s.trimmed();
}

void Lyrics::collapseDuplicateLines(QVector<LrcLine> &lines)
{
    std::stable_sort(lines.begin(), lines.end(),
                     [](const LrcLine &a, const LrcLine &b) {
                         return a.time < b.time;
                     });
    QVector<LrcLine> out;
    for (const LrcLine &l : lines) {
        if (!l.instrumental) {
            const QString key = norm(l.text);
            const QString leadKey = norm(stripLeadIn(l.text));
            if (!key.isEmpty()) {
                bool merged = false;
                // Sources often place the same chorus phrase a couple of
                // seconds apart (one marks the start of the singing, the
                // other the start of the words). A narrow window let both
                // copies through and the viewer showed the phrase twice.
                // Compare against the recent lines too: a real repeat
                // seconds later is a different line and must stay.
                const int from = qMax(0, out.size() - 8);
                for (int i = out.size() - 1; i >= from; --i) {
                    LrcLine &o = out[i];
                    const QString otherKey = norm(o.text);
                    const QString otherLead = norm(stripLeadIn(o.text));
                    const bool same = otherKey == key
                        || (!leadKey.isEmpty() && otherLead == leadKey);
                    if (o.instrumental || !same)
                        continue;
                    const double gap = qAbs(o.time - l.time);
                    if (gap > 6.0)
                        break;
                    // Beyond 2 s this is the same phrase sung again, not
                    // two sources marking one occurrence. The old rule let
                    // a 6 s gap through when it was the latest line, so a
                    // chorus repeated twice lost its second copy.
                    if (gap > 2.0)
                        continue;
                    // Keep the variant that is really SYNCED to the audio.
                    // A line with word timings follows the voice; one with
                    // only phrase timings does not, so it jumped halfway
                    // through. Two sources may write the same phrase with a
                    // small lead-in difference ("Mmm, stand up and fight"
                    // vs "stand up and fight"): the word-timed one wins,
                    // even if the other text looks fuller.
                    auto timed = [](const LrcLine &x) {
                        int n = 0;
                        for (const QVariant &w : x.words) {
                            const QVariantMap m = w.toMap();
                            if (m.value(QStringLiteral("e")).toDouble() > 0)
                                ++n;
                        }
                        return n;
                    };
                    const int timedL = timed(l);
                    const int timedO = timed(o);
                    bool take = false;
                    if (timedL != timedO)
                        take = timedL > timedO;
                    else if (l.words.size() != o.words.size())
                        take = l.words.size() > o.words.size();
                    else if (!l.translation.isEmpty() != !o.translation.isEmpty())
                        take = !l.translation.isEmpty();
                    else if (key != otherKey)
                        take = l.text.size() > o.text.size();
                    if (take)
                        o = l;
                    merged = true;
                    break;
                }
                if (merged)
                    continue;
            }
        }
        out.append(l);
    }
    lines = std::move(out);
}

// Removes the little tails in parentheses or brackets: "Not Ready to Die
// (From "Call of the Dead")" -> "Not Ready to Die". The Sonora cache
// stores the bare title, so it has to be stripped to compare it.
static QString stripParenthetical(const QString &s)
{
    QString out = s;
    static const QRegularExpression re(
        QStringLiteral("\\s*[\\(\\[].*$"));
    out.remove(re);
    return out.trimmed();
}

// Kugou and some Apple Music lyrics mask the word that cannot be said with
// asterisks ("your **** nightmare"). The shell widget removes them; the
// app painted them literally and, on top of that, their time range broke
// the word by word sweep. The asterisk goes INSIDE the token
// ("your **** "), so it has to be cleaned, not the whole token dropped.
// NOTE: the word's trailing space is kept ("your "), otherwise the words
// come out glued when they are painted.
static QString stripMask(const QString &s)
{
    static const QRegularExpression re(QStringLiteral("\\s*\\*+"));
    QString out = s;
    out.remove(re);
    return out;
}

// Is the token only a mask? (then it is dropped entirely)
static bool isMaskedToken(const QString &s)
{
    const QString t = s.trimmed();
    if (t.isEmpty())
        return true;
    for (const QChar &c : t) {
        if (c != QLatin1Char('*'))
            return false;
    }
    return true;
}

// Removes the masks from a lyrics line.
static QString stripMaskedTokens(const QString &text)
{
    QString out;
    const QStringList parts = text.split(QLatin1Char(' '), Qt::SkipEmptyParts);
    for (const QString &p : parts) {
        const QString clean = stripMask(p);
        if (clean.isEmpty())
            continue;
        if (!out.isEmpty())
            out += QLatin1Char(' ');
        out += clean;
    }
    return out;
}

// The search is done with the bare title: the track of a YouTube video
// arrives as "Poppy - New Way Out (Official Visualizer)", and LRCLIB has
// the records of the song under "New Way Out" (with the marks of where the
// phrases stop, which the video title ones usually lack).
static QString cleanSearchTitle(const QString &title, const QString &artist)
{
    QString t = title.trimmed();
    if (!artist.isEmpty() && t.startsWith(artist + QStringLiteral(" - "),
                                          Qt::CaseInsensitive))
        t = t.mid(artist.size() + 3).trimmed();
    // The noise at the end of a video title, in any combination.
    // First the bracketed suffixes: "(Official Video)", "[Lyric Video]", ...
    static const QRegularExpression tail(
        QStringLiteral("\\s*[\\[(](?:official|oficial|video|vídeo|visualizer|"
                       "visualiser|audio|lyric|letra|lyrics|letras|mv|m/v|"
                       "hd|hq|4k|remaster(?:ed)?|en vivo|live)"
                       "[^)\\]]*[)\\]]\\s*$"),
        QRegularExpression::CaseInsensitiveOption);
    for (;;) {
        const QRegularExpressionMatch m = tail.match(t);
        if (!m.hasMatch())
            break;
        t.remove(m.capturedStart(), m.capturedLength());
    }
    // Then the bare (unbracketed) suffixes: "Title Official Music Video",
    // "Title Lyric Video", "Title HD", "Title en vivo", ...
    static const QRegularExpression bare(
        QStringLiteral("\\s+(?:official\\s+)?(?:music\\s+)?"
                       "(?:video|vídeo|visualizer|visualiser|audio|"
                       "lyric\\s+video|letra|lyrics?|letras|mv|m/v|"
                       "hd|hq|4k|oficial|official|en vivo|live)\\s*$"),
        QRegularExpression::CaseInsensitiveOption);
    for (;;) {
        const QRegularExpressionMatch m = bare.match(t);
        if (!m.hasMatch())
            break;
        t.remove(m.capturedStart(), m.capturedLength());
    }
    t = t.trimmed();
    return t.isEmpty() ? title.trimmed() : t;
}

QString Lyrics::cleanTitleForSearch(const QString &title, const QString &artist)
{
    return cleanSearchTitle(title, artist);
}

// Titles such as "Nosebleed!" reach the providers with the exclamation mark.
// Most catalogues index the bare name; keep letters, digits, spaces, apostrophes
// and dashes only. normMatch does this for comparisons, but the queries were
// still sending the raw title.
QString Lyrics::queryText(const QString &s)
{
    QString t = s;
    t.remove(QRegularExpression(QStringLiteral("[^\\p{L}\\p{N} '\\-]+")));
    return t.simplified();
}

// Search variants for a track, in the order the sources try them. Besides
// the clean title, a video title can fail in LRCLIB because of a trailing
// parenthetical, a "Artist - Title" prefix or noise words such as "official".
// Every variant is de-duplicated by (title, artist).
QVector<Lyrics::SearchCandidate> Lyrics::buildSearchCandidates(
    const QString &artist, const QString &title)
{
    const QString clean = cleanSearchTitle(title, artist);
    const QString base = clean.isEmpty() ? title.trimmed() : clean;
    QVector<SearchCandidate> out;
    const auto add = [&out](const QString &t, const QString &a) {
        const QString title = t.trimmed();
        const QString artist = a.trimmed();
        if (title.isEmpty())
            return;
        for (const SearchCandidate &c : out) {
            if (c.title == title && c.artist == artist)
                return;
        }
        out.append({title, artist});
    };

    add(base, artist);
    // Without the trailing "(Live)", "[Official Video]"... part.
    const QString noParen = stripParenthetical(base);
    add(noParen, artist);
    // Guion partido: antes/despues de " - ".
    const int dash = noParen.indexOf(QStringLiteral(" - "));
    if (dash > 0) {
        const QString head = noParen.left(dash).trimmed();
        const QString tail = noParen.mid(dash + 3).trimmed();
        if (!head.isEmpty() && !tail.isEmpty()) {
            add(tail, head);
            add(head, artist.isEmpty() ? QString() : artist);
        }
    }
    // Sin palabras de ruido tipo "official", "video", "lyrics", "audio".
    static const QRegularExpression noise(
        QStringLiteral("\\b(official|oficial|video|vídeo|visualizer|visualiser|"
                       "audio|lyrics?|letras?|mv|m/v|hd|hq|4k|en vivo|live)\\b"),
        QRegularExpression::CaseInsensitiveOption);
    const QString noNoise = QString(base).remove(noise).simplified();
    add(noNoise, artist);
    const QString noNoiseParen = QString(stripParenthetical(base)).remove(noise).simplified();
    add(noNoiseParen, artist);
    return out;
}

// Cache of answers, one file per artist/title. The hash keeps the file
// name short and safe on every filesystem.
static QString lyricCachePath(const QString &artist, const QString &title)
{
    const QByteArray key =
        (artist.toLower() + QLatin1Char('|') + title.toLower()).toUtf8();
    const QString h = QString::fromLatin1(
        QCryptographicHash::hash(key, QCryptographicHash::Sha1).toHex()).left(24);
    return AppPaths::cacheDir() + QStringLiteral("/lyrics/") + h
        + QStringLiteral(".json");
}

#ifdef Q_OS_ANDROID
// Starts every word-level source one at a time. The search id is captured:
// if the user skips before a delayed start runs, that callback is dropped
// so the old song cannot mix its lines into the new one.
void Lyrics::startSourcesSerial(int gen)
{
    const auto run = [this, gen](int delay, std::function<void()> fn) {
        QTimer::singleShot(delay, this, [this, gen, fn]() {
            if (gen != m_gen || !m_serialSources)
                return;
            fn();
        });
    };
    if (m_liriqoEnabled)
        run(0, [this]() { startLiriqo(); });
    run(120, [this]() { startLrclib(); });
    run(240, [this]() { startNetease(); });
    run(360, [this]() {
        if (!trySonoraCache())
            trySonoraByTitle();
    });
    run(480, [this]() { startLrcRed(); });
    run(600, [this]() { startYtm(); });
}
#endif

void Lyrics::fetch(const QString &artist, const QString &title,
                   double durationSeconds, const QString &videoId)
{
    const QString a = artist.trimmed();
    const QString t = title.trimmed();

    // The key identifies the track being played. Any reply whose key does
    // not match m_trackKey is dropped (the user already changed the song).
    // `m_gen` covers the case of two fetch() in a row with the same key.
    m_trackKey = a + QStringLiteral(" - ") + t;
    m_artist = a;
    m_title = t;
    // Search variants, tried in order until one finds usable lyrics.
    // Candidate 0 keeps the cleaned title and the original artist. A video
    // title that repeats the artist before " - " gets another candidate
    // with the part after the dash as title and the part before it as artist
    // ("MK - 17 (Lyric Video)" -> ("17", "MK")): the word-timing catalogues
    // index the song that way, not under the messy video title.
    m_searchCandidates = buildSearchCandidates(a, t);
    m_ytmCandidate = 0;
    m_duration = qMax(0, qRound(durationSeconds));
    m_videoId = videoId.trimmed();
    m_exactTried = m_videoId.isEmpty();
    m_neteaseTried = false;
    m_mxmTried = false;
    m_mxmTokenRetried = false;
    m_mxmVariant = 0;
    m_translated = false;
    m_upgradable = false;
    ++m_gen;
    if (m_publishTimer)
        m_publishTimer->stop();
    m_published = false;

    m_loading = true;
    m_hasLyrics = false;
    m_hasSynced = false;
    m_plain.clear();
    m_synced.clear();
    m_cacheLines.clear();
    m_cacheSource.clear();
    // The word level sources of this track: they are compared with each
    // other and the best aligned one is the one on screen.
    m_candidates.clear();
    m_current = -1;
    m_wordedRaw.clear();
    m_wordedSource.clear();
    m_localWorded = false;
    m_wordedScore = WordedScore();
    // The word level flag belongs to the track that was playing: without
    // this reset the lyrics of the previous song (with its word timings)
    // were kept and the new ones were never shown.
    m_worded = false;
    m_refLines.clear();
    m_lrclibGet.clear();
    m_error.clear();
    m_syncSource.clear();
    m_plainSource.clear();
    m_lines.clear();
    m_ytmIds.clear();
    m_ytmIdx = 0;
    m_ytmBrowseId.clear();
    publishTrack();   // the shell widget finds out before anything arrives
    emit changed();

    if (t.isEmpty()) {
        fail(QStringLiteral("Sin letra disponible"));
        return;
    }

    qInfo().noquote() << QString("[lyrics] buscar pista=\"%1\" dur=%2s%3")
                             .arg(m_trackKey)
                             .arg(m_duration)
                             .arg(m_prefetchOnly ? QStringLiteral(" (precarga)")
                                                 : QString());

    const bool cacheHit = loadFromDiskCache();
    if (m_offlineOnly) {
        // Only the saved lyrics. Never start a network source. The cache
        // hit already published its lines (or the "no lyrics" message).
        if (!cacheHit)
            fail(QStringLiteral("Sin letra disponible (sin conexión)"));
        return;
    }
    if (cacheHit) {
        if (m_upgradable) {
            // Keep the cache on screen, but ask the word-level sources to
            // upgrade it to karaoke. The best aligned one replaces these
            // lines through maybeUpgradeWorded().
#ifdef Q_OS_ANDROID
            m_serialSources = true;
            startSourcesSerial(m_gen);
#else
            if (m_liriqoEnabled)
                startLiriqo();
            startLrclib();
            startNetease();
            trySonoraCache();
            trySonoraByTitle();
            startLrcRed();
            startYtm();
#endif
        }
        return;
    }

#ifdef Q_OS_ANDROID
    // Every route uses the same spaced start, including the cached one.
    m_serialSources = true;
    startSourcesSerial(m_gen);
    return;
#endif
    if (m_liriqoEnabled)
        startLiriqo();
    startLrclib();
    startNetease();

    // The local Sonora cache: it is instant and it brings word level
    // timings (real karaoke). It is shown at once, but the network is
    // asked too: the timings of the cache are the ALBUM's and they only
    // fit the video when the video's own lyrics arrive, so the two
    // sources are compared and the best aligned one wins.
    if (trySonoraCache() || trySonoraByTitle()) {
        finish();
        startLrcRed();
        startYtm();
        return;
    }
    // lrc.red: the TTML of Apple Music with the timing of every word and
    // the voice that sings every line. It is the most musical timing
    // there is (the note that is held is long and the rest are short),
    // so it is asked first.
    startLrcRed();
    startYtm();
}

// A cached or network word-level source can belong to another recording
// with a similar title. When a plain lyric of this track is known, almost
// no shared word PAIRS means the source is not this song. Single words are
// not enough: two English songs share most of "I", "you", "the", "love".
bool Lyrics::plainMatchesLines(const QString &plain,
                               const QVector<Lyrics::LrcLine> &lines)
{
    if (plain.trimmed().isEmpty())
        return true;
    const auto wordsOf = [](const QString &s) {
        static const QRegularExpression word(QStringLiteral("[\\p{L}\\p{N}]+"));
        QStringList out;
        QRegularExpressionMatchIterator it = word.globalMatch(s.toLower());
        while (it.hasNext()) {
            const QString w = it.next().captured();
            if (w.size() >= 3)
                out.append(w);
        }
        return out;
    };
    const QStringList plainWords = wordsOf(plain);
    QSet<QString> plainPairs;
    for (int i = 0; i + 1 < plainWords.size(); ++i)
        plainPairs.insert(plainWords.at(i) + QLatin1Char(' ') + plainWords.at(i + 1));
    QStringList candidateWords;
    for (const Lyrics::LrcLine &l : lines) {
        if (!l.instrumental)
            candidateWords.append(wordsOf(l.text));
    }
    int total = 0, hit = 0;
    for (int i = 0; i + 1 < candidateWords.size(); ++i) {
        ++total;
        if (plainPairs.contains(candidateWords.at(i) + QLatin1Char(' ')
                                + candidateWords.at(i + 1)))
            ++hit;
    }
    return total < 8 || hit * 100 >= total * 10;
}

// A source with timestamps only per line (YouTube Music, LRCLIB, NetEase)
// leaves `words` empty, and the view then shows the whole line as one block.
// Giving each word a slice of the phrase pays for itself: the karaoke moves
// word by word instead of jumping between lines. The slice is estimated by
// character weight, which is all the source gives us.
// shortcut: the end of a phrase is taken from the next line; an instrumental
// gap after it stretches the last word. Upgrade if providers send real word
// timings for these tracks.
void Lyrics::distributeWordTimes(QVector<LrcLine> &lines)
{
    for (int i = 0; i < lines.size(); ++i) {
        LrcLine &l = lines[i];
        if (l.instrumental) {
            // The three dots of a stretch have their own sweep. Without an
            // end, the view falls back to 0.6 s and the front jumps instead
            // of walking. Give the marker a real span up to the next line,
            // plus one stamp per dot so the sweep is evenly paced.
            if (!(l.end > l.time)) {
                double end = 0.0;
                for (int j = i + 1; j < lines.size(); ++j) {
                    if (lines.at(j).time > l.time) {
                        end = lines.at(j).time;
                        break;
                    }
                }
                if (!(end > l.time))
                    end = l.time + 3.0;
                l.end = qMin(end, l.time + 8.0);
            }
            if (l.words.isEmpty()) {
                QVariantList dots;
                const double step = (l.end - l.time) / 3.0;
                for (int k = 0; k < 3; ++k) {
                    QVariantMap w;
                    w.insert(QStringLiteral("t"), l.time + k * step);
                    w.insert(QStringLiteral("e"), l.time + (k + 1) * step);
                    w.insert(QStringLiteral("text"), QStringLiteral("♪"));
                    dots.append(w);
                }
                l.words = dots;
            }
            continue;
        }
        // No invented word timings for sung lines: if the source did not
        // send real per-word stamps, the view lights the whole line. A
        // guessed sweep drifts from the voice and looks worse than none.
        return;
    }
}

// Some caches carry corrupt word stamps: inverted ranges, overlaps, a stray
// word count. Repair them before the karaoke front is computed, otherwise the
// front freezes or jumps. A line left with a single stamp loses its
// guessed timing so the whole line is lit instead.
void Lyrics::sanitizeWordStamps(QVector<LrcLine> &lines)
{
    // A provider can compress one phrase into a fraction of the time its
    // words take in the rest of the song. The front then sweeps it in a
    // blur and jumps to the next line. Stretch a line whose time per word
    // is far below the rest, up to the beginning of the following line.
    QVector<double> perWord;
    for (const LrcLine &l : lines) {
        if (l.instrumental || l.words.size() < 2)
            continue;
        const double span = l.end > l.time ? l.end - l.time : 0.0;
        if (span > 0.0)
            perWord.append(span / l.words.size());
    }
    if (!perWord.isEmpty()) {
        std::sort(perWord.begin(), perWord.end());
        const double typical = perWord.at(perWord.size() / 2);
        for (int i = 0; i < lines.size(); ++i) {
            LrcLine &l = lines[i];
            if (l.instrumental || l.words.size() < 2 || !(l.end > l.time))
                continue;
            const double each = (l.end - l.time) / l.words.size();
            if (each >= typical / 3.0)
                continue;
            double next = l.end + 1.0;
            for (int j = i + 1; j < lines.size(); ++j) {
                if (lines.at(j).time > l.time) {
                    next = lines.at(j).time;
                    break;
                }
            }
            const double want = qMin(l.time + typical * l.words.size(), next);
            if (want <= l.end)
                continue;
            const double scale = (want - l.time) / (l.end - l.time);
            for (QVariant &wv : l.words) {
                QVariantMap w = wv.toMap();
                const double t = l.time + (w.value(QStringLiteral("t")).toDouble()
                                           - l.time) * scale;
                const double e = l.time + (w.value(QStringLiteral("e")).toDouble()
                                           - l.time) * scale;
                w.insert(QStringLiteral("t"), t);
                w.insert(QStringLiteral("e"), e);
                wv = w;
            }
            l.end = want;
        }
    }

    for (int i = 0; i < lines.size(); ++i) {
        LrcLine &l = lines[i];
        if (l.words.isEmpty())
            continue;
        const int last = l.words.size() - 1;
        QVariantList clean;
        for (int k = 0; k <= last; ++k) {
            const QVariantMap w = l.words.at(k).toMap();
            const QString text = w.value(QStringLiteral("text")).toString();
            const double t = w.value(QStringLiteral("t")).toDouble();
            double e = w.value(QStringLiteral("e")).toDouble();
            if (text.trimmed().isEmpty() || t < 0.0)
                continue;
            if (e <= t) {
                if (k != last)
                    continue;
                e = t + 0.2;
            }
            QVariantMap out = w;
            out.insert(QStringLiteral("t"), t);
            out.insert(QStringLiteral("e"), e);
            clean.append(out);
        }
        std::sort(clean.begin(), clean.end(),
                  [](const QVariant &a, const QVariant &b) {
                      return a.toMap().value(QStringLiteral("t")).toDouble()
                          < b.toMap().value(QStringLiteral("t")).toDouble();
                  });
        double limit = l.end;
        if (!(limit > l.time)) {
            limit = 0.0;
            for (int j = i + 1; j < lines.size(); ++j) {
                if (lines.at(j).time > l.time) {
                    limit = lines.at(j).time;
                    break;
                }
            }
            if (!(limit > l.time))
                limit = l.time + 8.0;
        }
        for (int k = 0; k < clean.size(); ++k) {
            QVariantMap w = clean.at(k).toMap();
            const double t = w.value(QStringLiteral("t")).toDouble();
            double e = w.value(QStringLiteral("e")).toDouble();
            e = qMin(e, limit);
            if (k + 1 < clean.size())
                e = qMin(e, clean.at(k + 1).toMap()
                                .value(QStringLiteral("t")).toDouble());
            // A word lit for a few milliseconds is invisible: the front
            // appears to skip it. Give it at least 50 ms when the gap to
            // the next word allows it.
            if (e - t < 0.02 && k + 1 < clean.size()) {
                const double next = clean.at(k + 1).toMap()
                                        .value(QStringLiteral("t")).toDouble();
                if (next - t >= 0.05)
                    e = qMax(e, t + 0.05);
            }
            if (e <= t)
                e = t + 0.001;
            w.insert(QStringLiteral("e"), e);
            clean[k] = w;
        }
        // A TTML source can give the last word an end equal to its start.
        // The sweep then lights it for 1 ms and jumps to the next line,
        // which reads as the front running ahead at the end of every
        // phrase. Give it the median length of the other words, capped by
        // the end of the line.
        if (clean.size() >= 2) {
            QVariantMap last = clean.last().toMap();
            const double t = last.value(QStringLiteral("t")).toDouble();
            double e = last.value(QStringLiteral("e")).toDouble();
            if (e - t < 0.05) {
                QVector<double> lengths;
                for (int k = 0; k + 1 < clean.size(); ++k) {
                    const QVariantMap w = clean.at(k).toMap();
                    const double d = w.value(QStringLiteral("e")).toDouble()
                                     - w.value(QStringLiteral("t")).toDouble();
                    if (d > 0.0)
                        lengths.append(d);
                }
                if (!lengths.isEmpty()) {
                    std::sort(lengths.begin(), lengths.end());
                    const double median = lengths.at(lengths.size() / 2);
                    e = qMin(t + qMax(median, 0.08), limit);
                    if (e > t) {
                        last.insert(QStringLiteral("e"), e);
                        clean.last() = last;
                    }
                }
            }
        }
        l.words = (clean.size() == 1) ? QVariantList() : clean;
    }
}

bool Lyrics::loadFromDiskCache()
{
    QFile f(lyricCachePath(m_artist, m_title));
    if (!f.open(QIODevice::ReadOnly))
        return false;
    const QJsonObject o = QJsonDocument::fromJson(f.readAll()).object();
    if (o.value(QStringLiteral("v")).toInt() != 1)
        return false;
    const int dur = o.value(QStringLiteral("duration")).toInt();
    if (m_duration > 0 && dur > 0 && qAbs(dur - m_duration) > 6)
        return false;   // another version of the song

    if (o.value(QStringLiteral("lines")).isNull()) {
        // Retry "no lyrics" once. A source fix or an artist-normalisation
        // change must get one fresh attempt before the answer is trusted;
        // after that the marker is respected until it goes stale.
        const int retried = o.value(QStringLiteral("retried")).toInt();
        // A lookup without a known duration is not the retry: it asks the
        // sources with a wrong length and often fails. Spend the single
        // retry only when the real duration is known, so the second fetch
        // (the one with the right length) still gets a fresh attempt.
        const bool haveDuration = m_duration > 0 && dur > 0
                                  && qAbs(dur - m_duration) <= 6;
        if (retried < 1 && haveDuration) {
            qInfo() << "[lyrics] cache sin letra: se reintenta una vez";
            QJsonObject retry = o;
            retry.insert(QStringLiteral("retried"), 1);
            retry.insert(QStringLiteral("saved"),
                         QDateTime::currentSecsSinceEpoch());
            QFile rf(lyricCachePath(m_artist, m_title));
            if (rf.open(QIODevice::WriteOnly | QIODevice::Truncate))
                rf.write(QJsonDocument(retry).toJson(QJsonDocument::Compact));
            return false;
        }
        const qint64 saved = qint64(o.value(QStringLiteral("saved"))
                                         .toDouble());
        // A "no lyrics" answer goes stale quickly: a source fix (or a
        // better artist match) must be retried the same day, not in a week.
        if (QDateTime::currentSecsSinceEpoch() - saved > 12 * 3600)
            return false;
        qInfo() << "[lyrics] sin letra guardada: se salta la busqueda";
        fail(m_offlineOnly ? QStringLiteral("Sin letra disponible (sin conexión)")
                           : QStringLiteral("Sin letra disponible"));
        return true;
    }

    // A line of the cache has the same shape as the one published to the
    // shell widget: t (start), x (text), e (end), w (words), s (voice).
    const auto cachedLine = [](const QJsonObject &o) {
        LrcLine l;
        l.time = o.value(QStringLiteral("t")).toDouble();
        l.text = o.value(QStringLiteral("x")).toString();
        l.end = o.value(QStringLiteral("e")).toDouble();
        l.secondary = o.value(QStringLiteral("s")).toString()
            == QLatin1String("counter");
        l.translation = o.value(QStringLiteral("tr")).toString();
        for (const QJsonValue &v : o.value(QStringLiteral("w")).toArray()) {
            const QJsonObject w = v.toObject();
            QVariantMap m;
            m.insert(QStringLiteral("t"), w.value(QStringLiteral("t")).toDouble());
            m.insert(QStringLiteral("e"), w.value(QStringLiteral("e")).toDouble());
            m.insert(QStringLiteral("text"),
                     w.value(QStringLiteral("text")).toString());
            l.words.append(m);
        }
        return l;
    };
    QVector<LrcLine> lines;
    for (const QJsonValue &v : o.value(QStringLiteral("lines")).toArray())
        lines.append(cachedLine(v.toObject()));
    if (lines.size() < 2)
        return false;
    m_plain = o.value(QStringLiteral("plain")).toString();
    // A cached word-level entry without the plain text has no reference to
    // prove it belongs to this track. In the past one slipped in from
    // another song and stayed forever. Drop it and ask the sources again.
    if (m_plain.trimmed().isEmpty()) {
        qInfo().noquote() << QStringLiteral("[lyrics] cache sin referencia: se descarta y se busca de nuevo");
        QFile::remove(lyricCachePath(m_artist, m_title));
        return false;
    }
    if (!plainMatchesLines(m_plain, lines)) {
        qInfo().noquote() << QStringLiteral("[lyrics] cache descartado: la letra no es de esta cancion");
        return false;
    }
    m_lines = lines;
    m_hasSynced = true;
    m_hasLyrics = true;
    m_loading = false;
    m_syncSource = QStringLiteral("caché");
    m_worded = hasWordTimings();
    // Translations are kept with the lyrics: a translated song must not
    // spend translator quota again on every play.
    int withTr = 0;
    int singable = 0;
    for (const LrcLine &l : lines) {
        if (l.instrumental)
            continue;
        ++singable;
        if (!l.translation.isEmpty())
            ++withTr;
    }
    m_translated = singable > 0 && withTr == singable;
    m_partialTranslation = withTr > 0 && withTr < singable;
    // A cached entry was aligned for the duration it was saved with. If
    // the audio now comes from a different edit (the videoclip of 229 s
    // instead of the 163 s track) its timeline no longer matches: stretch
    // line and word stamps to the real length so the karaoke stays in sync.
    const int savedDuration = o.value(QStringLiteral("duration")).toInt();
    if (savedDuration > 0 && m_duration > 0
        && qAbs(savedDuration - m_duration) > 3) {
        const double scale = double(m_duration) / double(savedDuration);
        for (LrcLine &l : m_lines) {
            l.time *= scale;
            if (l.end > 0.0)
                l.end *= scale;
            for (QVariant &wv : l.words) {
                QVariantMap w = wv.toMap();
                w.insert(QStringLiteral("t"),
                         w.value(QStringLiteral("t")).toDouble() * scale);
                w.insert(QStringLiteral("e"),
                         w.value(QStringLiteral("e")).toDouble() * scale);
                wv = w;
            }
        }
        m_wordedScore.shift *= scale;
        qInfo() << "[lyrics] caché re-alineada a la duración real:"
                << savedDuration << "->" << m_duration << "s (x"
                << QString::number(scale, 'f', 3) << ")";
    }
    m_refLines = m_lines;
    for (LrcLine &l : m_lines) {
        if (isInstrumental(norm(l.text))) {
            l.instrumental = true;
            l.text = QStringLiteral("♪");
            l.words.clear();
            l.translation.clear();
        }
    }
    markNoteStretches(m_lines);
    markLongGaps(m_lines);
    markChorus(m_lines);
    joinSplitWords(m_lines, m_plain);
    sanitizeWordStamps(m_lines);
    distributeWordTimes(m_lines);
    computeWordMeta(m_lines);
    qInfo().noquote() << QString("[lyrics] cache en disco: %1 lineas")
                             .arg(lines.size());
    if (!m_prefetchOnly) {
        publishLines();
        if (!m_offlineOnly)
            startTranslate();
        emit changed();
    }
    // A line-level cache hit stays upgradable: a late word-level source may
    // still replace these lines through maybeUpgradeWorded().
    m_upgradable = !hasWordTimings();
    return true;
}

void Lyrics::saveToDiskCache(bool found)
{
    QJsonObject o;
    o.insert(QStringLiteral("v"), 1);
    o.insert(QStringLiteral("duration"), m_duration);
    // The word-level shift computed against the video: without it a cached
    // entry loses its alignment and the karaoke runs on the studio timing
    // while the audio is a videoclip (different intro).
    o.insert(QStringLiteral("shift"), m_wordedScore.shift);
    o.insert(QStringLiteral("saved"), QDateTime::currentSecsSinceEpoch());
    o.insert(QStringLiteral("trackKey"), m_trackKey);
    // videoId is stored so a queued track can be checked for cached lyrics
    // before it starts (skipNoLyrics), using only its YouTube URL.
    if (!m_videoId.isEmpty())
        o.insert(QStringLiteral("videoId"), m_videoId);
    // Keep the clean text as the reference that proves these lines belong
    // to this track. A cache without it is dropped on the next load.
    if (!m_plain.trimmed().isEmpty())
        o.insert(QStringLiteral("plain"), m_plain);
    if (!found) {
        o.insert(QStringLiteral("lines"), QJsonValue::Null);
    } else {
        QJsonArray arr;
        for (const LrcLine &l : m_lines) {
            QJsonObject lo;
            lo.insert(QStringLiteral("t"), l.time);
            lo.insert(QStringLiteral("x"), l.text);
            lo.insert(QStringLiteral("e"), l.end);
            lo.insert(QStringLiteral("s"),
                      l.secondary ? QStringLiteral("counter") : QString());
            if (!l.translation.isEmpty())
                lo.insert(QStringLiteral("tr"), l.translation);
            QJsonArray ws;
            for (const QVariant &wv : l.words)
                ws.append(QJsonValue::fromVariant(wv));
            if (!ws.isEmpty())
                lo.insert(QStringLiteral("w"), ws);
            arr.append(lo);
        }
        o.insert(QStringLiteral("lines"), arr);
        o.insert(QStringLiteral("worded"), hasWordTimings());
        if (!m_plain.isEmpty())
            o.insert(QStringLiteral("plain"), m_plain);
    }
    const QString path = lyricCachePath(m_artist, m_title);
    QDir().mkpath(QFileInfo(path).absolutePath());
    QSaveFile f(path);
    if (f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        f.write(QJsonDocument(o).toJson(QJsonDocument::Compact));
        f.commit();
    }
}

// Extracts the videoId from a YouTube URL (watch?v=, youtu.be/ or
// youtube.com/shorts/). Empty when the URL does not carry one.
static QString videoIdFromUrl(const QString &url)
{
    const QString u = url.trimmed();
    const QRegularExpression rx(
        QStringLiteral("(?:v=|youtu\\.be/|/shorts/|/embed/)([\\w-]{11})"));
    const QRegularExpressionMatch m = rx.match(u);
    return m.hasMatch() ? m.captured(1) : QString();
}

// True when the disk cache already holds resolved lyrics for this track.
// Used by Main.qml when skipping tracks without lyrics at end of file: a
// cached entry means the next track will show lyrics right away, so it is
// a valid skip target. Old entries without a videoId are ignored.
bool Lyrics::isCached(const QString &url) const
{
    const QString vid = videoIdFromUrl(url);
    if (vid.isEmpty())
        return false;
    const QString dir = AppPaths::cacheDir() + QStringLiteral("/lyrics");
    const QStringList files = QDir(dir).entryList(
        { QStringLiteral("*.json") }, QDir::Files);
    for (const QString &name : files) {
        QFile f(dir + QLatin1Char('/') + name);
        if (!f.open(QIODevice::ReadOnly))
            continue;
        const QJsonObject o = QJsonDocument::fromJson(f.readAll()).object();
        if (o.value(QStringLiteral("v")).toInt() != 1)
            continue;
        if (o.value(QStringLiteral("videoId")).toString() != vid)
            continue;
        if (o.value(QStringLiteral("lines")).isNull())
            continue;   // "no lyrics" is not a usable skip target
        return true;
    }
    return false;
}

// Cache folder shared by the count and the bulk clear. Only the hashed
// <sha>.json entries live here; the published lyrics.json and
// lyrics-runtime.json go to stateDir and are never touched.
static QString lyricsCacheDir()
{
    return AppPaths::cacheDir() + QStringLiteral("/lyrics");
}

int Lyrics::cachedLyricsCount() const
{
    return QDir(lyricsCacheDir()).entryList(
        { QStringLiteral("*.json") }, QDir::Files).size();
}

int Lyrics::clearAllCachedLyrics()
{
    const QString dir = lyricsCacheDir();
    const QStringList files = QDir(dir).entryList(
        { QStringLiteral("*.json") }, QDir::Files);
    int removed = 0;
    for (const QString &name : files) {
        if (QFile::remove(dir + QLatin1Char('/') + name))
            ++removed;
    }
    return removed;
}

int Lyrics::clearCacheForUrls(const QStringList &urls)
{
    QStringList ids;
    for (const QString &url : urls) {
        const QString vid = videoIdFromUrl(url);
        if (!vid.isEmpty() && !ids.contains(vid))
            ids.append(vid);
    }
    if (ids.isEmpty())
        return 0;
    const QString dir = lyricsCacheDir();
    const QStringList files = QDir(dir).entryList(
        { QStringLiteral("*.json") }, QDir::Files);
    int removed = 0;
    for (const QString &name : files) {
        const QString path = dir + QLatin1Char('/') + name;
        QFile f(path);
        if (!f.open(QIODevice::ReadOnly))
            continue;
        const QJsonObject o = QJsonDocument::fromJson(f.readAll()).object();
        f.close();
        if (!ids.contains(o.value(QStringLiteral("videoId")).toString()))
            continue;
        if (QFile::remove(path))
            ++removed;
    }
    if (removed > 0) {
        ++m_gen;
        emit changed();
    }
    return removed;
}

int Lyrics::clearCacheForArtist(const QString &artist)
{
    const QString prefix = artist.trimmed() + QStringLiteral(" - ");
    if (prefix.trimmed().isEmpty() || artist.trimmed().isEmpty())
        return 0;
    const QString dir = lyricsCacheDir();
    const QStringList files = QDir(dir).entryList(
        { QStringLiteral("*.json") }, QDir::Files);
    int removed = 0;
    for (const QString &name : files) {
        const QString path = dir + QLatin1Char('/') + name;
        QFile f(path);
        if (!f.open(QIODevice::ReadOnly))
            continue;
        const QJsonObject o = QJsonDocument::fromJson(f.readAll()).object();
        f.close();
        const QString key = o.value(QStringLiteral("trackKey")).toString();
        // Old entries without a key cannot be matched to an artist: the file
        // name is a hash of "artist|title" and is not reversible.
        if (key.isEmpty())
            continue;
        if (key.startsWith(prefix, Qt::CaseInsensitive)) {
            if (QFile::remove(path))
                ++removed;
        }
    }
    return removed;
}

// ---------------------------------------------------------------------------
// Liriqo: a public aggregator with syllable/word stamps. It answers in one
// GET and is used as another word-level candidate, so the same comparison
// with the video timeline picks it only when it really is this recording.
// ---------------------------------------------------------------------------
void Lyrics::startLiriqo(int candidate)
{
    qInfo().noquote() << QString("[lyrics] liriqo: consultar \"%1\" - \"%2\"")
                             .arg(searchCandidate(candidate).title,
                                  searchCandidate(candidate).artist);
    const SearchCandidate &c = searchCandidate(candidate);
    QUrl url(QStringLiteral(
        "https://api.liriqo-alfarrizi.my.id/v1/lyrics"));
    QUrlQuery q;
    q.addQueryItem(QStringLiteral("title"), c.title);
    if (!c.artist.isEmpty())
        q.addQueryItem(QStringLiteral("artist"), c.artist);
    if (m_duration > 0)
        q.addQueryItem(QStringLiteral("duration"), QString::number(m_duration));
    q.addQueryItem(QStringLiteral("fast"), QStringLiteral("1"));
    url.setQuery(q);
    request(url, Stage::LiriqoGet, m_trackKey, kUserAgent, nullptr, candidate);
}

void Lyrics::onLiriqoReply(QNetworkReply *reply, const QString &key)
{
    reply->deleteLater();
    if (finishedOrStale(reply, key))
        return;
    const int candidate = reply->property("candidate").toInt();
    // One retry with the next (title, artist) pair, only when this one gave
    // nothing usable. The index lives on the reply, so parallel sources
    // never skip their own first attempt.
    const auto retryOrReturn = [this, candidate]() {
        if (candidate + 1 < m_searchCandidates.size())
            startLiriqo(candidate + 1);
    };
    if (reply->error() != QNetworkReply::NoError) {
        qInfo() << "[lyrics] liriqo: error de red:" << reply->errorString();
        return;   // an optional source: the others keep running
    }
    const QJsonObject root = QJsonDocument::fromJson(reply->readAll()).object();
    const QJsonObject meta = root.value(QStringLiteral("metadata")).toObject();
    const QString found = meta.value(QStringLiteral("title")).toString();
    const QString want = searchCandidate(candidate).title;
    if (!found.isEmpty() && !norm(found).contains(norm(want))
        && !norm(want).contains(norm(found))) {
        retryOrReturn();
        return;
    }
    const int foundDur = int(meta.value(QStringLiteral("duration")).toDouble());
    if (m_duration > 0 && foundDur > 0 && qAbs(foundDur - m_duration) > 6) {
        retryOrReturn();
        return;
    }

    const QJsonObject track = root.value(QStringLiteral("primary")).toObject();
    const QString level = track.value(QStringLiteral("syncLevel")).toString();
    const bool worded = level == QLatin1String("word")
        || level == QLatin1String("syllable")
        || level == QLatin1String("character");
    const QJsonArray fallback = track.value(QStringLiteral("words")).toArray();
    const QJsonArray timed = track.value(QStringLiteral("timed")).toArray();
    QVector<LrcLine> lines;
    int withWords = 0;
    for (int i = 0; i < timed.size(); ++i) {
        const QJsonObject raw = timed.at(i).toObject();
        const QString text = raw.value(QStringLiteral("text")).toString().trimmed();
        const double start = raw.value(QStringLiteral("start")).toDouble() / 1000.0;
        if (text.isEmpty() || start <= 0.0
            || raw.value(QStringLiteral("isInstrumental")).toBool())
            continue;
        LrcLine l;
        l.time = start;
        l.text = text;
        l.end = raw.value(QStringLiteral("end")).toDouble() / 1000.0;
        QJsonArray ws = raw.value(QStringLiteral("words")).toArray();
        if (ws.isEmpty() && i < fallback.size())
            ws = fallback.at(i).toArray();
        if (worded) {
            int at = 0;
            for (const QJsonValue &v : ws) {
                const QJsonObject w = v.toObject();
                const QString wt = w.value(QStringLiteral("text")).toString().trimmed();
                const double t = w.value(QStringLiteral("start")).toDouble() / 1000.0;
                double e = w.value(QStringLiteral("end")).toDouble() / 1000.0;
                if (wt.isEmpty() || t < 0.0)
                    continue;
                if (!(e > t))
                    e = t + 0.2;
                const int foundAt = l.text.indexOf(wt, at);
                at = foundAt >= 0 ? foundAt + wt.size() : at;
                QVariantMap m;
                m.insert(QStringLiteral("t"), t);
                m.insert(QStringLiteral("e"), e);
                m.insert(QStringLiteral("text"),
                         (foundAt > 0 ? QStringLiteral(" ") : QString()) + wt);
                l.words.append(m);
            }
        }
        if (l.words.size() > 1)
            ++withWords;
        lines.append(l);
    }
    if (lines.size() < 3) {
        retryOrReturn();
        return;
    }
    qInfo().noquote() << QString("[lyrics] liriqo: %1 lineas, %2 con tiempos")
                             .arg(lines.size()).arg(withWords);
    if (withWords < 1) {
        // The catalog only has line timings for this recording. Line-synced
        // lyrics are still better than none: hand them to the line-level
        // path so the track does not stay "Buscando letra..." forever.
        QString lrc;
        for (const LrcLine &l : lines) {
            const int cs = qMax(0, qRound(l.time * 100.0));
            lrc += QStringLiteral("[%1:%2]%3\n")
                       .arg(cs / 6000)
                       .arg((cs / 100) % 60, 2, 10, QLatin1Char('0'))
                       .arg(l.text);
        }
        if (adoptSynced(lrc, QStringLiteral("liriqo"), /*filterCredits=*/true)) {
            m_hasLyrics = true;
            finish();
        }
        return;
    }
    adoptWorded(std::move(lines), QStringLiteral("liriqo"),
                /*local=*/false, /*musical=*/false);
    if (m_hasLyrics)
        finish();
}

// ---------------------------------------------------------------------------
// Translation of the visible lines. One batch request, mapped back by the
// original text. It is optional and never blocks the lyrics themselves.
// ---------------------------------------------------------------------------
void Lyrics::startTranslate()
{
    if (m_prefetchOnly)
        return;
    if (m_translateTo.isEmpty() || m_translated || m_lines.isEmpty())
        return;
    QStringList texts;
    for (const LrcLine &l : m_lines) {
        // Instrumental markers ("♪ ♪") must not be sent: the translator
        // answers with an extra music note that then sits on the phrase.
        if (l.instrumental)
            continue;
        const QString t = l.text.trimmed();
        if (m_partialTranslation && !l.translation.isEmpty())
            continue;
        if (!t.isEmpty() && !texts.contains(t))
            texts.append(t);
    }
    if (texts.isEmpty())
        return;
    m_translated = true;   // one attempt per track
    // The googleapis host redirects to a "sorry" page after heavy use.
    // The public web endpoint with client=at answers the same JSON with a
    // much higher limit; keep it as the primary.
    QUrl url(QStringLiteral(
        "https://translate.google.com/translate_a/single"));
    QUrlQuery q;
    q.addQueryItem(QStringLiteral("client"), QStringLiteral("at"));
    q.addQueryItem(QStringLiteral("sl"), QStringLiteral("auto"));
    q.addQueryItem(QStringLiteral("tl"), m_translateTo);
    q.addQueryItem(QStringLiteral("dt"), QStringLiteral("t"));
    url.setQuery(q);
    QNetworkRequest req(url);
    req.setRawHeader("User-Agent", QByteArray(kUserAgent));
    req.setHeader(QNetworkRequest::ContentTypeHeader,
                  QStringLiteral("application/x-www-form-urlencoded;charset=utf-8"));
    req.setTransferTimeout(kTimeoutMs);
    const QByteArray body = "q=" + QUrl::toPercentEncoding(texts.join(QLatin1Char('\n')));
    QNetworkReply *reply = m_net->post(req, body);
    reply->setProperty("trackKey", m_trackKey);
    reply->setProperty("gen", m_gen);
    reply->setProperty("translationGen", m_translationGen);
    connect(reply, &QNetworkReply::finished, this, [this, reply] {
        onTranslateReply(reply, reply->property("trackKey").toString());
    });
}

void Lyrics::onTranslateReply(QNetworkReply *reply, const QString &key)
{
    reply->deleteLater();
    if (isStale(reply, key, m_trackKey, m_gen)
        || reply->property("translationGen").toInt() != m_translationGen)
        return;   // built for lines that were replaced (e.g. by an upgrade)
    if (reply->error() != QNetworkReply::NoError) {
        qInfo() << "[lyrics] traduccion limitada, probando MyMemory";
        startTranslateFallback();
        return;
    }
    const QJsonArray root = QJsonDocument::fromJson(reply->readAll()).array();
    if (root.isEmpty() || !root.at(0).isArray()) {
        qInfo() << "[lyrics] traduccion descartada, probando MyMemory";
        startTranslateFallback();
        return;
    }
    QString all;
    for (const QJsonValue &v : root.at(0).toArray()) {
        const QJsonArray seg = v.toArray();
        if (!seg.isEmpty())
            all += seg.at(0).toString();
    }
    applyTranslatedText(all);
}

// Google is the primary service. MyMemory with a contact address has a
// higher daily limit than its anonymous tier, and accepts one line per
// request, so translations cannot be mixed between lines.
void Lyrics::startTranslateFallback()
{
    m_fallbackTexts.clear();
    m_fallbackResults.clear();
    m_fallbackIndex = 0;
    m_fallbackGen = m_translationGen;
    for (const LrcLine &l : m_lines) {
        if (l.instrumental)
            continue;
        const QString t = l.text.trimmed();
        if (!t.isEmpty() && !m_fallbackTexts.contains(t))
            m_fallbackTexts.append(t);
    }
    if (m_fallbackTexts.isEmpty() || m_fallbackTexts.size() > 80)
        return;
    qInfo() << "[lyrics] traduccion MyMemory:" << m_fallbackTexts.size()
            << "lineas";
    pumpTranslateFallback();
}

void Lyrics::pumpTranslateFallback()
{
    if (m_fallbackIndex >= m_fallbackTexts.size()) {
        // MyMemory has no quota left for some lines. One batched request
        // through the public reader fills all of them: a request per line
        // hits its limit after ~20 and leaves the rest untranslated.
        m_jinaIndices.clear();
        for (int i = 0; i < m_fallbackTexts.size(); ++i)
            if (m_fallbackResults.value(i).trimmed().isEmpty())
                m_jinaIndices.append(i);
        if (!m_jinaIndices.isEmpty()) {
            requestJinaBatch();
            return;
        }
        applyFallbackResults();
        return;
    }
    const int index = m_fallbackIndex;
    const QString text = m_fallbackTexts.at(index);
    QUrl url(QStringLiteral("https://api.mymemory.translated.net/get"));
    QUrlQuery q;
    q.addQueryItem(QStringLiteral("q"), text);
    // MyMemory no longer accepts "autodetect" as a source language.
    // Spanish accents mark Spanish lyrics; everything else is treated as
    // English, which is what the interface normally translates.
    const bool looksSpanish = text.contains(QRegularExpression(
        QStringLiteral("[áéíóúñ¿¡]"), QRegularExpression::CaseInsensitiveOption));
    const QString source = looksSpanish ? QStringLiteral("es")
                                        : QStringLiteral("en");
    if (source == m_translateTo) {
        ++m_fallbackIndex;
        pumpTranslateFallback();
        return;
    }
    q.addQueryItem(QStringLiteral("langpair"),
                   source + QLatin1Char('|') + m_translateTo);
    q.addQueryItem(QStringLiteral("de"),
                   QStringLiteral("lotus-tune@users.noreply.github.com"));
    url.setQuery(q);
    QNetworkRequest req(url);
    req.setRawHeader("User-Agent", QByteArray(kUserAgent));
    req.setTransferTimeout(kTimeoutMs);
    QNetworkReply *reply = m_net->get(req);
    reply->setProperty("trackKey", m_trackKey);
    reply->setProperty("gen", m_gen);
    reply->setProperty("translationGen", m_fallbackGen);
    reply->setProperty("lineIndex", index);
    connect(reply, &QNetworkReply::finished, this, [this, reply] {
        onTranslateFallbackReply(reply, reply->property("trackKey").toString());
    });
}

// Public reader proxy. One request translates every line MyMemory could
// not. Google's endpoint ignores newlines in a proxied response, so the
// lines are joined with a delimiter that survives the round trip.
void Lyrics::requestJinaBatch()
{
    // Google truncates very long inputs. Small chunks keep every line and
    // stay far below the public reader's request limit.
    m_jinaPending = 0;
    for (int at = 0; at < m_jinaIndices.size(); at += 3) {
        ++m_jinaPending;
        requestJinaChunk(m_jinaIndices.mid(at, 3));
    }
}

void Lyrics::requestJinaChunk(const QList<int> &indices)
{
    QStringList pending;
    for (int i : indices)
        pending.append(m_fallbackTexts.at(i));
    QUrlQuery inner;
    inner.addQueryItem(QStringLiteral("client"), QStringLiteral("gtx"));
    inner.addQueryItem(QStringLiteral("sl"), QStringLiteral("auto"));
    inner.addQueryItem(QStringLiteral("tl"), m_translateTo);
    inner.addQueryItem(QStringLiteral("dt"), QStringLiteral("t"));
    inner.addQueryItem(QStringLiteral("q"),
                       pending.join(QStringLiteral(" Zx9Kq2 ")));
    const QUrl url(QStringLiteral("https://r.jina.ai/")
                   + QStringLiteral("https://translate.googleapis.com/translate_a/single?")
                   + inner.toString(QUrl::FullyEncoded));
    QNetworkRequest req(url);
    req.setRawHeader("User-Agent", QByteArray(kUserAgent));
    req.setTransferTimeout(kTimeoutMs);
    QNetworkReply *reply = m_net->get(req);
    reply->setProperty("trackKey", m_trackKey);
    reply->setProperty("gen", m_gen);
    reply->setProperty("translationGen", m_fallbackGen);
    reply->setProperty("viaJina", true);
    QVariantList idx;
    for (int i : indices)
        idx.append(i);
    reply->setProperty("jinaIndices", idx);
    connect(reply, &QNetworkReply::finished, this, [this, reply] {
        onTranslateFallbackReply(reply, reply->property("trackKey").toString());
    });
}

void Lyrics::applyFallbackResults()
{
    QHash<QString, QString> byText;
    for (int i = 0; i < m_fallbackTexts.size(); ++i) {
        const QString tr = m_fallbackResults.value(i).trimmed();
        if (!tr.isEmpty())
            byText.insert(m_fallbackTexts.at(i), tr);
    }
    applyTranslationMap(byText);
}

void Lyrics::onTranslateFallbackReply(QNetworkReply *reply, const QString &key)
{
    const int index = reply->property("lineIndex").toInt();
    const int gen = reply->property("translationGen").toInt();
    QString text;
    const bool viaJina = reply->property("viaJina").toBool();
    if (reply->error() == QNetworkReply::NoError) {
        const QByteArray body = reply->readAll();
        if (viaJina) {
            const int at = body.indexOf("Markdown Content:");
            if (at >= 0) {
                const int from = body.indexOf('[', at + 17);
                if (from >= 0) {
                    const QJsonArray root =
                        QJsonDocument::fromJson(body.mid(from)).array();
                    if (!root.isEmpty() && root.at(0).isArray()) {
                        const QJsonArray seg = root.at(0).toArray();
                        if (!seg.isEmpty() && seg.at(0).isArray()) {
                            const QJsonArray first = seg.at(0).toArray();
                            if (!first.isEmpty())
                                text = first.at(0).toString();
                        }
                    }
                }
            }
        } else {
            const QJsonObject o = QJsonDocument::fromJson(body).object();
            text = o.value(QStringLiteral("responseData")).toObject()
                    .value(QStringLiteral("translatedText")).toString();
            if (text.contains(QStringLiteral("MYMEMORY WARNING")))
                text.clear();
        }
    }
    reply->deleteLater();
    if (isStale(reply, key, m_trackKey, m_gen) || gen != m_fallbackGen)
        return;
    if (viaJina) {
        // Each chunk carries its own indices, so out-of-order answers
        // never mix their lines.
        const QVariantList idx = reply->property("jinaIndices").toList();
        const QStringList parts = text.split(QRegularExpression(
            QStringLiteral("\\s*(?:Zx9Kq2|\\|\\|\\||‹|›)\\s*")));
        // A short answer means the service cut the chunk: the parts it
        // did return still belong to the first lines of that chunk.
        for (int i = 0; i < parts.size() && i < idx.size(); ++i) {
            const QString tr = parts.at(i).trimmed();
            if (!tr.isEmpty())
                m_fallbackResults.insert(idx.at(i).toInt(), tr);
        }
        --m_jinaPending;
        if (m_jinaPending <= 0)
            applyFallbackResults();
        return;
    }
    if (!text.isEmpty())
        m_fallbackResults.insert(index, text);
    ++m_fallbackIndex;
    pumpTranslateFallback();
}

void Lyrics::applyTranslatedText(const QString &all)
{
    QStringList seen;
    for (const LrcLine &l : m_lines) {
        if (l.instrumental)
            continue;
        const QString t = l.text.trimmed();
        if (!t.isEmpty() && !seen.contains(t))
            seen.append(t);
    }
    const QStringList parts = all.split(QLatin1Char('\n'));
    if (parts.size() != seen.size()) {
        qInfo() << "[lyrics] traduccion descartada:"
                << parts.size() << "partes para" << seen.size() << "lineas";
        m_translated = false;
        return;
    }
    QHash<QString, QString> byText;
    for (int i = 0; i < seen.size(); ++i) {
        QString tr = parts.at(i).trimmed();
        // A translator sometimes answers with a stray note or separator.
        tr.remove(QRegularExpression(QStringLiteral("[♪♫•·]+")));
        tr = tr.trimmed();
        if (!tr.isEmpty() && tr.toLower() != seen.at(i).toLower())
            byText.insert(seen.at(i), tr);
    }
    applyTranslationMap(byText);
}

void Lyrics::applyTranslationMap(const QHash<QString, QString> &byText)
{
    for (LrcLine &l : m_lines) {
        const QString key = l.text.trimmed();
        if (byText.contains(key))
            l.translation = byText.value(key);
        // A missing line keeps the translation it already had from the
        // cache; partial results must never erase good ones.
    }
    qInfo() << "[lyrics] traduccion aplicada a" << byText.size() << "lineas";
    // Save the translated lines too: the next listen costs no quota.
    if (!m_lines.isEmpty())
        saveToDiskCache(/*found=*/true);
    publishLines();
    emit changed();
}

// The same phrase repeated is the chorus: it gets a bigger row. A held
// word (much longer than the median) gets a longer glow in the view.
void Lyrics::markChorus(QVector<LrcLine> &lines)
{
    QHash<QString, int> count;
    for (const LrcLine &l : lines) {
        const QString k = norm(l.text);
        if (k.size() >= 6)
            ++count[k];
    }
    for (LrcLine &l : lines)
        l.chorus = count.value(norm(l.text), 0) >= 2;
}

void Lyrics::computeWordMeta(QVector<LrcLine> &lines)
{
    QVector<double> perWord;
    for (const LrcLine &l : lines) {
        for (const QVariant &wv : l.words) {
            const QVariantMap w = wv.toMap();
            const double t = w.value(QStringLiteral("t")).toDouble();
            const double e = w.value(QStringLiteral("e")).toDouble();
            const int chars = w.value(QStringLiteral("text")).toString().size();
            if (e > t && chars > 0)
                perWord.append((e - t) / chars);
        }
    }
    if (perWord.isEmpty())
        return;
    std::sort(perWord.begin(), perWord.end());
    const double median = perWord.at(perWord.size() / 2);
    for (LrcLine &l : lines) {
        for (QVariant &wv : l.words) {
            QVariantMap w = wv.toMap();
            const double t = w.value(QStringLiteral("t")).toDouble();
            const double e = w.value(QStringLiteral("e")).toDouble();
            const int chars = w.value(QStringLiteral("text")).toString().size();
            const bool held = e - t >= 0.45 && chars > 0
                && (e - t) / chars > median * 2.0;
            w.insert(QStringLiteral("held"), held);
            wv = w;
        }
    }
}

// Classic plan (LRCLIB -> NetEase), used when YouTube Music has no lyrics
// for the track.
void Lyrics::startLrclib(int candidate)
{
    const SearchCandidate &c = searchCandidate(candidate);
    QUrl url(QString::fromLatin1(kApiGet));
    QUrlQuery q;
    q.addQueryItem(QStringLiteral("artist_name"), queryText(c.artist));
    q.addQueryItem(QStringLiteral("track_name"), queryText(c.title));
    if (m_duration > 0)
        q.addQueryItem(QStringLiteral("duration"), QString::number(m_duration));
    url.setQuery(q);
    request(url, Stage::LrclibGet, m_trackKey, nullptr, nullptr, candidate);
}

void Lyrics::request(const QUrl &url, Stage stage, const QString &key,
                     const char *agent, const char *accept, int candidate)
{
    QNetworkRequest req(url);
    req.setHeader(QNetworkRequest::UserAgentHeader,
                  QString::fromLatin1(agent ? agent : kUserAgent));
    req.setRawHeader("Accept", accept ? accept : "application/json");
    // Qt6 follows redirects safely by default; it is set explicitly so a
    // 301/302 from the CDN does not cut the fetch.
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                     QNetworkRequest::NoLessSafeRedirectPolicy);
    if (url.host().endsWith(QLatin1String("163.com")))
        req.setRawHeader("Referer", "https://music.163.com");
    req.setTransferTimeout(kTimeoutMs);

    QNetworkReply *reply = m_net->get(req);
    // The key travels with the reply: the handler compares it with
    // m_trackKey.
    reply->setProperty("trackKey", key);
    reply->setProperty("gen", m_gen);
    reply->setProperty("candidate", candidate);
    connect(reply, &QNetworkReply::finished, this, [this, reply, stage] {
        const QString key = reply->property("trackKey").toString();
        switch (stage) {
        case Stage::YtmSearch:      onYtmSearchReply(reply, key); break;
        case Stage::YtmNext:        onYtmNextReply(reply, key); break;
        case Stage::YtmBrowse:      onYtmBrowseReply(reply, key); break;
        case Stage::LrclibGet:    onGetReply(reply, key); break;
        case Stage::LrclibSearch: onSearchReply(reply, key); break;
        case Stage::NeteaseSearch: onNeteaseSearchReply(reply, key); break;
        case Stage::NeteaseLyric:  onNeteaseLyricReply(reply, key); break;
        case Stage::MxmToken:      onMxmTokenReply(reply, key); break;
        case Stage::MxmRichsync:   onMxmRichsyncReply(reply, key); break;
        case Stage::LrcRedSearch:  onLrcRedSearchReply(reply, key); break;
        case Stage::LrcRedSheet:   onLrcRedSheetReply(reply, key); break;
        case Stage::LiriqoGet:     onLiriqoReply(reply, key); break;
        case Stage::Translate:     onTranslateReply(reply, key); break;
        case Stage::TranslateFallback:
                                   onTranslateFallbackReply(reply, key); break;
        }
    });
}

// POST with a JSON body for YouTube Music's internal API. No cookies and
// no Authorization: anonymously it works (authenticated the API returns
// "Lyrics not available" or 400).
void Lyrics::postJson(const QUrl &url, const QJsonObject &body, Stage stage,
                      const QString &key, int candidate)
{
    QNetworkRequest req(url);
    req.setRawHeader("User-Agent",
                     stage == Stage::YtmBrowse
                         ? QByteArray(kYtmAppUa)
                         : QByteArray(kYtmWebUa));
    req.setHeader(QNetworkRequest::ContentTypeHeader,
                  QStringLiteral("application/json"));
    req.setRawHeader("Accept", "application/json");
    req.setTransferTimeout(kTimeoutMs);

    QNetworkReply *reply =
        m_net->post(req, QJsonDocument(body).toJson(QJsonDocument::Compact));
    reply->setProperty("trackKey", key);
    reply->setProperty("gen", m_gen);
    reply->setProperty("candidate", candidate);
    connect(reply, &QNetworkReply::finished, this, [this, reply, stage] {
        const QString key = reply->property("trackKey").toString();
        switch (stage) {
        case Stage::YtmSearch: onYtmSearchReply(reply, key); break;
        case Stage::YtmNext:   onYtmNextReply(reply, key); break;
        case Stage::YtmBrowse: onYtmBrowseReply(reply, key); break;
        default:               reply->deleteLater(); break;
        }
    });
}

// Does the reply belong to an earlier fetch() (same track or not)?
static bool isStale(QNetworkReply *reply, const QString &key,
                    const QString &currentKey, int currentGen)
{
    return key != currentKey || reply->property("gen").toInt() != currentGen;
}

bool Lyrics::finishedOrStale(QNetworkReply *reply, const QString &key) const
{
    // A late source may still replace the lines on screen: only answers
    // from an older fetch are ignored.
    return isStale(reply, key, m_trackKey, m_gen);
}

// ---- YouTube Music --------------------------------------------------------

// Base body with the `context` that YouTube Music's internal API demands.
// `android` adds the fields the ANDROID_MUSIC client needs for the
// server to serve the lyrics with timings (only the mobile app gets
// them).
static QJsonObject ytmContext(const char *client, const char *version,
                              bool android)
{
    QJsonObject cli;
    cli[QStringLiteral("clientName")] = QString::fromLatin1(client);
    cli[QStringLiteral("clientVersion")] = QString::fromLatin1(version);
    cli[QStringLiteral("hl")] = QStringLiteral("es");
    cli[QStringLiteral("gl")] = QStringLiteral("ES");
    if (android) {
        cli[QStringLiteral("androidSdkVersion")] = 34;
        cli[QStringLiteral("userAgent")] = QString::fromLatin1(kYtmAppUa);
    }
    QJsonObject user;
    QJsonObject ctx;
    ctx[QStringLiteral("client")] = cli;
    ctx[QStringLiteral("user")] = user;
    QJsonObject body;
    body[QStringLiteral("context")] = ctx;
    return body;
}

static QUrl ytmUrl(const char *endpoint)
{
    return QUrl(QString::fromLatin1(kYtmApi)
                + QString::fromLatin1(endpoint)
                + QStringLiteral("?alt=json&key=")
                + QString::fromLatin1(kYtmKey));
}

// Walks a JSON tree and gathers every value of `key` (deep searches: that
// way we do not depend on the exact path, which changes between
// versions).
static void collectJson(const QJsonValue &v, const QString &key, QJsonArray *out)
{
    if (v.isObject()) {
        const QJsonObject o = v.toObject();
        if (o.contains(key))
            out->append(o.value(key));
        for (auto it = o.begin(); it != o.end(); ++it)
            collectJson(it.value(), key, out);
    } else if (v.isArray()) {
        const QJsonArray arr = v.toArray();
        for (const QJsonValue &e : arr)
            collectJson(e, key, out);
    }
}

// First text string found under `key` (title, videoId, etc.).
static QString firstString(const QJsonValue &v, const QString &key)
{
    if (v.isObject()) {
        const QJsonObject o = v.toObject();
        if (o.contains(key) && o.value(key).isString())
            return o.value(key).toString();
        for (auto it = o.begin(); it != o.end(); ++it) {
            const QString s = firstString(it.value(), key);
            if (!s.isEmpty())
                return s;
        }
    } else if (v.isArray()) {
        for (const QJsonValue &e : v.toArray()) {
            const QString s = firstString(e, key);
            if (!s.isEmpty())
                return s;
        }
    }
    return QString();
}

void Lyrics::startYtm(int candidate)
{
    if (kOnlySelectedSources)
        return;
    m_ytmCandidate = candidate;
    // If the track comes from YouTube with its exact videoId, that video
    // is tried directly in /next (its timings match the recording being
    // played; a title search may bring a cover or another take).
    if (!m_videoId.isEmpty()) {
        qInfo().noquote()
            << QString("[lyrics] youtube music: vídeo exacto %1").arg(m_videoId);
        m_ytmIds = {m_videoId};
        m_ytmIdx = 0;
        ytmNextFor(0);
        return;
    }
    const SearchCandidate &c = searchCandidate(candidate);
    QJsonObject body = ytmContext(kYtmWebClient, kYtmWebVersion, /*android=*/false);
    QString query = c.title;
    if (!c.artist.isEmpty())
        query += QLatin1Char(' ') + c.artist;
    body[QStringLiteral("query")] = query;
    body[QStringLiteral("params")] = QString::fromLatin1(kYtmSearchParams);

    qInfo().noquote()
        << QString("[lyrics] youtube music: buscar \"%1\"").arg(query);
    postJson(ytmUrl("search"), body, Stage::YtmSearch, m_trackKey, candidate);
}

// Splits into normalised words (no accents, no punctuation). Unlike
// `norm()` they are NOT concatenated here: the token by token coverage
// is needed.
static QStringList wordsOf(const QString &s)
{
    static const QRegularExpression junk(
        QStringLiteral("[^\\p{L}\\p{N}]+"));
    const QString flat = s.normalized(QString::NormalizationForm_KD)
                             .toLower();
    QStringList out;
    const QStringList parts = flat.split(junk, Qt::SkipEmptyParts);
    for (const QString &p : parts)
        if (!p.isEmpty())
            out.append(p);
    return out;
}

// Scores a search result: 45 for an exact title, 30 if it fits partially
// (e.g. it adds "(Official Video)") and 25 if the artist shows up too.
// A partial fit needs DOUBLE coverage so the lyrics of the wrong song
// are not read:
//   - at least 70% of the searched title's words appear in the candidate,
//   - and at least 50% of the candidate's words are in the searched
//     title+artist.
// Without this, a short titled candidate ("Python") passed as a
// substring of "Python Full Course for free" and brought the lyrics of
// another song.
static int scoreYtm(const QString &title, const QString &line,
                    const QString &wantTitle, const QString &wantArtist)
{
    const QString got = norm(title);
    const QString want = norm(wantTitle);
    if (want.isEmpty() || got.isEmpty())
        return 0;

    const QString artist = norm(wantArtist);
    int score = 0;
    if (got == want) {
        score = 45;
    } else {
        const QStringList gTok = wordsOf(title);
        const QStringList wTok = wordsOf(wantTitle);
        if (gTok.isEmpty() || wTok.isEmpty())
            return 0;

        int inGot = 0;
        for (const QString &w : wTok)
            if (gTok.contains(w))
                ++inGot;

        QStringList ctx = wTok;
        ctx.append(wordsOf(wantArtist));
        int inCtx = 0;
        for (const QString &g : gTok)
            if (ctx.contains(g))
                ++inCtx;

        const double covWant = double(inGot) / wTok.size();
        const double covGot = double(inCtx) / gTok.size();
        if (covWant < 0.70 || covGot < 0.50)
            return 0;
        score = 30;
    }

    if (!artist.isEmpty() && norm(line).contains(artist))
        score += 25;
    return score;
}

void Lyrics::onYtmSearchReply(QNetworkReply *reply, const QString &key)
{
    reply->deleteLater();
    if (finishedOrStale(reply, key))
        return;   // old answer
    const int candidate = reply->property("candidate").toInt();
    const SearchCandidate &c = searchCandidate(candidate);

    if (reply->error() != QNetworkReply::NoError) {
        ytmGiveUp(QStringLiteral("búsqueda fallida (%1)")
                      .arg(reply->errorString()));
        return;
    }

    const QJsonObject root = QJsonDocument::fromJson(reply->readAll()).object();
    QJsonArray items;
    collectJson(root, QStringLiteral("musicResponsiveListItemRenderer"), &items);

    QList<QPair<int, QString>> ranked;   // score, videoId
    for (const QJsonValue &v : items) {
        const QJsonObject item = v.toObject();
        const QString videoId = firstString(item, QStringLiteral("videoId"));
        if (videoId.isEmpty())
            continue;
        // Title in the first column; artist/album in the second.
        const QJsonArray cols = item.value(QStringLiteral("flexColumns")).toArray();
        auto runsText = [](const QJsonValue &col) {
            const QJsonArray runs = col.toObject()
                .value(QStringLiteral("musicResponsiveListItemFlexColumnRenderer"))
                .toObject().value(QStringLiteral("text"))
                .toObject().value(QStringLiteral("runs")).toArray();
            QString s;
            for (const QJsonValue &r : runs)
                s += r.toObject().value(QStringLiteral("text")).toString();
            return s;
        };
        const QString title = cols.size() > 0 ? runsText(cols.at(0)) : QString();
        const QString line = cols.size() > 1 ? runsText(cols.at(1)) : QString();
        const int score = scoreYtm(title, line, c.title, c.artist);
        if (score >= 30)
            ranked.append(qMakePair(score, videoId));
    }

    std::sort(ranked.begin(), ranked.end(),
              [](const QPair<int, QString> &a, const QPair<int, QString> &b) {
                  return a.first > b.first;
              });

    m_ytmIds.clear();
    for (int i = 0; i < ranked.size() && i < kYtmMaxCandidates; ++i)
        m_ytmIds.append(ranked.at(i).second);
    m_ytmIdx = 0;

    if (m_ytmIds.isEmpty()) {
        if (candidate + 1 < m_searchCandidates.size()) {
            qInfo().noquote() << QString("[lyrics] youtube music: sin vídeo, probando \"%1\"")
                                     .arg(searchCandidate(candidate + 1).title);
            startYtm(candidate + 1);
            return;
        }
        ytmGiveUp(QStringLiteral("ningún vídeo coincide con la pista"));
        return;
    }

    qInfo().noquote()
        << QString("[lyrics] youtube music: %1 candidato(s): %2")
               .arg(m_ytmIds.size())
               .arg(m_ytmIds.join(QLatin1String(", ")));
    ytmNextFor(0);
}

void Lyrics::ytmNextFor(int index)
{
    if (index >= m_ytmIds.size()) {
        if (!m_exactTried) {
            // The exact video being played had no lyrics: it is looked up
            // by title/artist (classic fallback) just once.
            m_exactTried = true;
            m_videoId.clear();
            m_ytmIds.clear();
            startYtm();
            return;
        }
        ytmGiveUp(QStringLiteral("agotados los %1 vídeos candidatos")
                      .arg(m_ytmIds.size()));
        return;
    }
    m_ytmIdx = index;

    QJsonObject body = ytmContext(kYtmWebClient, kYtmWebVersion, /*android=*/false);
    body[QStringLiteral("videoId")] = m_ytmIds.at(index);
    postJson(ytmUrl("next"), body, Stage::YtmNext, m_trackKey);
}

// Finds the "Lyrics" tab (Lyrics/Letra) and its MPLYt_* browseId. If the
// tab comes `unselectable` YouTube will not serve the lyrics for that
// video, so it moves to the next candidate without even asking for the
// browse.
static QString lyricsBrowseId(const QJsonObject &root, bool *unselectable)
{
    *unselectable = false;
    QJsonArray tabs;
    collectJson(root, QStringLiteral("tabRenderer"), &tabs);
    for (const QJsonValue &v : tabs) {
        const QJsonObject tab = v.toObject();
        const QString title = tab.value(QStringLiteral("title")).toString();
        if (title != QLatin1String("Lyrics") && title != QLatin1String("Letra"))
            continue;
        const QJsonObject ep = tab.value(QStringLiteral("endpoint")).toObject()
                                   .value(QStringLiteral("browseEndpoint")).toObject();
        const QString id = ep.value(QStringLiteral("browseId")).toString();
        if (id.isEmpty())
            continue;
        *unselectable = tab.value(QStringLiteral("unselectable")).toBool();
        return id;
    }
    return QString();
}

void Lyrics::onYtmNextReply(QNetworkReply *reply, const QString &key)
{
    reply->deleteLater();
    if (finishedOrStale(reply, key))
        return;   // old answer

    if (reply->error() != QNetworkReply::NoError) {
        qInfo().noquote()
            << QString("[lyrics] youtube music: next falló (%1), vídeo %2")
                   .arg(reply->errorString())
                   .arg(m_ytmIdx + 1);
        ytmNextFor(m_ytmIdx + 1);
        return;
    }

    const QJsonObject root = QJsonDocument::fromJson(reply->readAll()).object();
    bool unselectable = false;
    const QString browseId = lyricsBrowseId(root, &unselectable);
    if (browseId.isEmpty()) {
        qInfo().noquote()
            << QString("[lyrics] youtube music: vídeo %1 sin pestaña de letra")
                   .arg(m_ytmIdx + 1);
        ytmNextFor(m_ytmIdx + 1);
        return;
    }
    if (unselectable) {
        qInfo().noquote()
            << QString("[lyrics] youtube music: letra no disponible para el "
                       "vídeo %1, probando el siguiente").arg(m_ytmIdx + 1);
        ytmNextFor(m_ytmIdx + 1);
        return;
    }
    ytmBrowseFor(browseId);
}

void Lyrics::ytmBrowseFor(const QString &browseId)
{
    m_ytmBrowseId = browseId;
    QJsonObject body = ytmContext(kYtmAndroidClient, kYtmAndroidVersion, /*android=*/true);
    body[QStringLiteral("browseId")] = browseId;
    postJson(ytmUrl("browse"), body, Stage::YtmBrowse, m_trackKey);
}

void Lyrics::onYtmBrowseReply(QNetworkReply *reply, const QString &key)
{
    reply->deleteLater();
    if (finishedOrStale(reply, key))
        return;   // old answer

    if (reply->error() != QNetworkReply::NoError) {
        qInfo().noquote()
            << QString("[lyrics] youtube music: browse falló (%1)")
                   .arg(reply->errorString());
        ytmNextFor(m_ytmIdx + 1);
        return;
    }

    const QJsonObject root = QJsonDocument::fromJson(reply->readAll()).object();

    // Real path: contents.elementRenderer.newElement.type.componentType.model
    //   .timedLyricsModel.lyricsData -> { sourceMessage, timedLyricsData:[...] }
    // It is looked up by key to tolerate path changes between versions.
    QJsonArray timed;
    collectJson(root, QStringLiteral("timedLyricsData"), &timed);
    if (!timed.isEmpty()) {
        const QJsonArray entries = timed.at(0).toArray();
        // Source (LyricFind, Musixmatch, ...) for the log.
        QJsonArray sources;
        collectJson(root, QStringLiteral("sourceMessage"), &sources);
        const QString source = sources.isEmpty()
            ? QStringLiteral("youtube music")
            : QStringLiteral("youtube music · %1")
                  .arg(sources.at(0).toString());

        // An LRC is generated with the same format as the other sources so
        // that a single code parses it (parseLrc).
        QString lrc;
        int withTime = 0;
        for (const QJsonValue &v : entries) {
            const QJsonObject e = v.toObject();
            const QString text = e.value(QStringLiteral("lyricLine")).toString();
            const QJsonValue cr = e.value(QStringLiteral("cueRange"));
            const QJsonValue start = cr.toObject()
                                         .value(QStringLiteral("startTimeMilliseconds"));
            if (text.trimmed().isEmpty())
                continue;
            if (start.isUndefined() || start.isNull())
                continue;
            const qint64 ms = start.isString()
                ? start.toString().toLongLong()
                : qint64(start.toDouble());
            const int mm = int(ms / 60000);
            const int ss = int((ms % 60000) / 1000);
            const int cs = int((ms % 1000) / 10);
            lrc += QStringLiteral("[%1:%2.%3]%4\n")
                       .arg(mm, 2, 10, QLatin1Char('0'))
                       .arg(ss, 2, 10, QLatin1Char('0'))
                       .arg(cs, 2, 10, QLatin1Char('0'))
                       .arg(text);
            ++withTime;
        }

        if (withTime >= 2
            && adoptSynced(lrc, source, /*filterCredits=*/false)) {
            qInfo().noquote()
                << QString("[lyrics] youtube music: %1 líneas con tiempos (%2)")
                       .arg(withTime)
                       .arg(source);
            finish();
            return;
        }
        // Without usable timings: the plain text is kept and the other
        // candidates are looked at, in case those do have timings.
        QString plain;
        for (const QJsonValue &v : entries) {
            const QString t =
                v.toObject().value(QStringLiteral("lyricLine")).toString();
            if (!t.trimmed().isEmpty())
                plain += t + QLatin1Char('\n');
        }
        rememberPlain(plain, "ytmusic");
    }

    // Either there were no timings, or only plain text: next candidate.
    ytmNextFor(m_ytmIdx + 1);
}

// YouTube Music did not give lyrics: the classic plan (LRCLIB/NetEase)
void Lyrics::ytmGiveUp(const QString &why)
{
    qInfo().noquote()
        << QString("[lyrics] youtube music: %1 -> probando LRCLIB").arg(why);
    m_ytmIds.clear();
    startLrclib(m_ytmCandidate);
}

// The timed lines without text of an LRC: they say where a phrase stops.
static int lrcStopMarkers(const QString &synced)
{
    static const QRegularExpression timeRe(
        QStringLiteral("\\[\\d{1,3}:\\d{1,2}(?:[.:]\\d{1,3})?\\]"));
    int stops = 0;
    const QStringList raw = synced.split(QLatin1Char('\n'));
    for (const QString &line : raw) {
        if (!timeRe.match(line).hasMatch())
            continue;
        QString body = line;
        body.remove(timeRe);
        if (body.trimmed().isEmpty())
            ++stops;
    }
    return stops;
}

// ---- LRCLIB ---------------------------------------------------------------

void Lyrics::onGetReply(QNetworkReply *reply, const QString &key)
{
    reply->deleteLater();
    if (finishedOrStale(reply, key))
        return;   // old answer

    const int candidate = reply->property("candidate").toInt();
    const int status =
        reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    const QByteArray body = reply->readAll();

    // 404 (or any failure) => plan B: search by name.
    if (reply->error() == QNetworkReply::NoError && status < 400) {
        const QJsonObject obj = QJsonDocument::fromJson(body).object();
        if (!obj.isEmpty()) {
            const QString synced =
                obj.value(QStringLiteral("syncedLyrics")).toString();
            // The record of the `get` is kept and the search is asked too:
            // several records of the same song exist and the one that marks
            // where the phrases stop is the good one. The search decides
            // between all of them (if it fails, this one is used).
            if (!synced.trimmed().isEmpty()) {
                m_lrclibGet = body;
                startSearch(candidate);
                return;
            }
            applyPayload(obj);
            if (m_hasSynced) {
                finish();
                return;
            }
            if (!m_plain.trimmed().isEmpty())
                qInfo() << "[lyrics] lrclib get: solo texto plano,"
                        << "buscando una versión sincronizada";
        }
    } else {
        qInfo() << "[lyrics] lrclib get falló (" << status << "), probando search";
    }

    startSearch(candidate);
}

void Lyrics::startSearch(int candidate)
{
    const SearchCandidate &c = searchCandidate(candidate);
    QUrl url(QString::fromLatin1(kApiSearch));
    QUrlQuery q;
    q.addQueryItem(QStringLiteral("track_name"),
                   queryText(c.title.isEmpty() ? m_title : c.title));
    q.addQueryItem(QStringLiteral("artist_name"), queryText(c.artist));
    url.setQuery(q);
    request(url, Stage::LrclibSearch, m_trackKey, nullptr, nullptr, candidate);
}

void Lyrics::onSearchReply(QNetworkReply *reply, const QString &key)
{
    reply->deleteLater();
    if (finishedOrStale(reply, key))
        return;   // old answer
    const int candidate = reply->property("candidate").toInt();

    const QJsonArray arr = (reply->error() == QNetworkReply::NoError)
                               ? QJsonDocument::fromJson(reply->readAll()).array()
                               : QJsonArray();
    if (reply->error() != QNetworkReply::NoError)
        qInfo() << "[lyrics] lrclib search falló:" << reply->errorString();

    // More than one record can carry the same song: they differ in the
    // details that matter here. Some of them mark where each phrase stops
    // with a timed line without text, and that mark is what cuts the
    // karaoke when the voice goes quiet; the ones that lack it leave the
    // last word lit over the instrumental stretch. So the first one that
    // comes is not necessarily the best: all of them are scored, and the
    // record of the `get` (if it came) is one more candidate.
    QVector<QJsonObject> candidates;
    if (!m_lrclibGet.isEmpty()) {
        const QJsonObject got = QJsonDocument::fromJson(m_lrclibGet).object();
        if (!got.isEmpty())
            candidates.append(got);
        m_lrclibGet.clear();
    }
    for (const QJsonValue &v : arr) {
        const QJsonObject obj = v.toObject();
        if (obj.value(QStringLiteral("syncedLyrics")).toString().trimmed().isEmpty()) {
            rememberPlain(obj.value(QStringLiteral("plainLyrics")).toString(),
                          "lrclib");
            continue;
        }
        candidates.append(obj);
    }

    int best = -1;
    int bestScore = -1;
    for (int i = 0; i < candidates.size(); ++i) {
        const int s = scoreLrcRecord(candidates.at(i));
        if (s > bestScore) {
            bestScore = s;
            best = i;
        }
    }

    if (best >= 0) {
        const QJsonObject obj = candidates.at(best);
        const QString synced =
            obj.value(QStringLiteral("syncedLyrics")).toString();
        qInfo().noquote()
            << QString("[lyrics] lrclib: elegida \"%1\" (id=%2, puntuación=%3, "
                       "marcas de silencio=%4)")
                   .arg(obj.value(QStringLiteral("trackName")).toString())
                   .arg(obj.value(QStringLiteral("id")).toInt())
                   .arg(bestScore)
                   .arg(lrcStopMarkers(synced));
        applyPayload(obj);
        if (m_hasSynced) {
            finish();
            return;
        }
    }

    // No usable record for this pair: try the next one before leaving
    // LRCLIB. The get record belongs to the old pair, so drop it too.
    if (candidate + 1 < m_searchCandidates.size()) {
        qInfo().noquote() << QString("[lyrics] lrclib: sin letra, probando \"%1\"")
                                 .arg(searchCandidate(candidate + 1).title);
        m_lrclibGet.clear();
        startLrclib(candidate + 1);
        return;
    }

    qInfo() << "[lyrics] lrclib search:" << arr.size()
            << "resultados, ninguno sincronizado -> probando Musixmatch";
    if (!m_mxmTried)
        startMusixmatch(candidate);
    else {
        m_neteaseTried = true;
        startNetease(candidate);
    }
}

// ---- NetEase Cloud Music --------------------------------------------------

void Lyrics::startNetease(int candidate)
{
    if (m_title.trimmed().isEmpty()) {
        settleOrFail();
        return;
    }

    // The search works better with "title artist".
    const SearchCandidate &c = searchCandidate(candidate);
    QString query = c.title;
    if (!c.artist.isEmpty())
        query += QStringLiteral(" ") + c.artist;

    const QUrl url = QUrl::fromEncoded(
        QByteArray(kNeteaseSearch) + "?s="
        + QUrl::toPercentEncoding(query)
        + "&type=1&limit=10");

    qInfo().noquote() << QString("[lyrics] netease: buscar \"%1\"").arg(query);
    request(url, Stage::NeteaseSearch, m_trackKey, nullptr, nullptr, candidate);
}

void Lyrics::onNeteaseSearchReply(QNetworkReply *reply, const QString &key)
{
    reply->deleteLater();
    if (finishedOrStale(reply, key))
        return;   // old answer
    const int candidate = reply->property("candidate").toInt();

    if (reply->error() != QNetworkReply::NoError) {
        qInfo() << "[lyrics] netease search falló:" << reply->errorString();
        settleOrFail();
        return;
    }

    const QJsonObject root = QJsonDocument::fromJson(reply->readAll()).object();
    const QJsonArray songs =
        root.value(QStringLiteral("result")).toObject()
            .value(QStringLiteral("songs")).toArray();

    int best = -1;
    int bestScore = 0;
    for (int i = 0; i < songs.size(); ++i) {
        const int s = scoreNetease(songs.at(i).toObject());
        if (s > bestScore) {
            bestScore = s;
            best = i;
        }
    }
    if (best < 0) {
        if (candidate + 1 < m_searchCandidates.size()) {
            qInfo() << "[lyrics] netease: sin coincidencia, probando"
                    << searchCandidate(candidate + 1).title;
            startNetease(candidate + 1);
            return;
        }
        qInfo() << "[lyrics] netease: sin coincidencia útil de"
                << songs.size() << "candidatas";
        settleOrFail();
        return;
    }

    const QJsonObject song = songs.at(best).toObject();
    const int id = song.value(QStringLiteral("id")).toInt();
    qInfo().noquote()
        << QString("[lyrics] netease: elegida \"%1\" (id=%2, puntuación=%3)")
               .arg(song.value(QStringLiteral("name")).toString())
               .arg(id)
               .arg(bestScore);

    const QUrl url = QUrl::fromEncoded(
        QByteArray(kNeteaseLyric) + "?id=" + QByteArray::number(id)
        + "&lv=-1&kv=-1&tv=-1");
    request(url, Stage::NeteaseLyric, m_trackKey, nullptr, nullptr, candidate);
}

void Lyrics::onNeteaseLyricReply(QNetworkReply *reply, const QString &key)
{
    reply->deleteLater();
    if (finishedOrStale(reply, key))
        return;   // old answer

    if (reply->error() != QNetworkReply::NoError) {
        qInfo() << "[lyrics] netease lyric falló:" << reply->errorString();
        settleOrFail();
        return;
    }

    const QJsonObject root = QJsonDocument::fromJson(reply->readAll()).object();
    if (root.value(QStringLiteral("nolyric")).toBool()
        || root.value(QStringLiteral("uncollected")).toBool()) {
        qInfo() << "[lyrics] netease: la canción no tiene letra";
        settleOrFail();
        return;
    }

    const QString lrc = root.value(QStringLiteral("lrc")).toObject()
                            .value(QStringLiteral("lyric")).toString();
    // "klyric" is the same lyrics with WORD level timings: if it is
    // there, it is used for the karaoke (the shell widget goes for it
    // too).
    const QString klyric = root.value(QStringLiteral("klyric")).toObject()
                                .value(QStringLiteral("lyric")).toString();
    if (!klyric.trimmed().isEmpty()) {
        QVector<LrcLine> worded = parseLrcWords(klyric);
        int withWords = 0;
        for (const LrcLine &l : worded) {
            if (l.words.size() > 1)
                ++withWords;
        }
        if (withWords > 1) {
            qInfo() << "[lyrics] netease: karaoke con tiempos por palabra ("
                    << withWords << "líneas)";
            m_synced = klyric;
            if (adoptWorded(std::move(worded),
                            QStringLiteral("netease · karaoke"))) {
                finish();
                return;
            }
        }
    }
    // Without word level timings: it is only used if there is no synced
    // lyrics yet (a good lyrics is not overwritten with a worse one).
    if (!m_hasSynced && adoptSynced(lrc, "netease", /*filterCredits=*/true)) {
        finish();
        return;
    }
    if (m_hasSynced) {
        // We already had lyrics: NetEase brings nothing better.
        settleOrFail();
        return;
    }

    qInfo() << "[lyrics] netease: LRC no utilizable"
            << (lrc.trimmed().isEmpty() ? "(vacío)" : "(solo créditos/sin tiempos)");
    settleOrFail();
}

// Picks the NetEase song that best fits the title/artist/duration.
// Rough scoring: 45 for an exact title, 30 if it only matches in part, 35
// for the artist and 25 for the duration. At least 45 is required (exact
// title).
int Lyrics::scoreNetease(const QJsonObject &song) const
{
    const QString wantTitle = norm(m_title);
    if (wantTitle.isEmpty())
        return 0;

    const QString gotTitle = norm(song.value(QStringLiteral("name")).toString());
    int score = 0;
    if (gotTitle == wantTitle)
        score += 45;
    else if (!gotTitle.isEmpty()
             && (gotTitle.contains(wantTitle) || wantTitle.contains(gotTitle)))
        score += 30;
    else
        return 0;   // not even the title matches

    const QString wantArtist = norm(m_artist);
    if (!wantArtist.isEmpty()) {
        const QJsonArray artists =
            song.value(QStringLiteral("artists")).toArray();
        for (const QJsonValue &v : artists) {
            const QString a =
                norm(v.toObject().value(QStringLiteral("name")).toString());
            if (!a.isEmpty() && (a == wantArtist || wantArtist.contains(a)
                                 || a.contains(wantArtist))) {
                score += 35;
                break;
            }
        }
    }

    // NetEase gives the duration in milliseconds.
    const int ms = song.value(QStringLiteral("duration")).toInt();
    if (m_duration > 0 && ms > 0) {
        const int diff = qAbs(ms / 1000 - m_duration);
        if (diff <= 4)
            score += 25;
        else if (diff <= 12)
            score += 12;
    }
    return score;
}

// A LRCLIB record is scored so the best of the search results is adopted
// instead of the first one that happens to come. What matters, in order:
// it must be this version of the song (duration), it must be this song
// (title and artist) and, between equals, the one that marks where the
// phrases stop wins (those marks cut the karaoke before the instrumental).
int Lyrics::scoreLrcRecord(const QJsonObject &obj) const
{
    const QString synced =
        obj.value(QStringLiteral("syncedLyrics")).toString();
    if (synced.trimmed().isEmpty())
        return 0;

    // The catalogue may file the song under any of the search variants; the
    // raw video title is compared too, because some records use it.
    QStringList wants;
    wants << norm(m_title);
    for (const SearchCandidate &c : m_searchCandidates)
        wants << norm(c.title);
    const QString gotTitle =
        norm(obj.value(QStringLiteral("trackName")).toString());
    int titleScore = 0;
    if (!gotTitle.isEmpty()) {
        for (const QString &want : wants) {
            if (want.isEmpty())
                continue;
            if (gotTitle == want)
                titleScore = qMax(titleScore, 20);
            else if (gotTitle.contains(want) || want.contains(gotTitle))
                titleScore = qMax(titleScore, 10);
        }
    }
    int score = titleScore;
    const QString wantArtist = norm(m_artist);
    const QString gotArtist =
        norm(obj.value(QStringLiteral("artistName")).toString());
    if (!wantArtist.isEmpty() && !gotArtist.isEmpty()
        && (gotArtist == wantArtist || gotArtist.contains(wantArtist)
            || wantArtist.contains(gotArtist)))
        score += 15;

    // The length of the record: another take (a live version, an extended
    // mix) has another timeline and its marks would cut the wrong phrases.
    const double dur = obj.value(QStringLiteral("duration")).toDouble();
    if (m_duration > 0 && dur > 0) {
        const double diff = qAbs(dur - m_duration);
        if (diff <= 3)
            score += 40;
        else if (diff <= 8)
            score += 25;
        else if (diff <= 20)
            score += 10;
        else
            score -= 30;   // almost certainly another version
    }

    // Timed lines without text: they say where a phrase stops. Each one is
    // worth something (a handful of them is all a song has).
    score += qMin(lrcStopMarkers(synced), 5) * 8;
    return score;
}

// ---- result ------------------------------------------------------------
void Lyrics::applyPayload(const QJsonObject &obj)
{
    // LRCLIB flags a track with no vocals: keep a single instrumental line
    // and stop the cascade instead of asking every other source in vain.
    if (obj.value(QStringLiteral("instrumental")).toBool()) {
        LrcLine l;
        l.time = 0.0;
        l.end = m_duration;
        l.text = QStringLiteral("♪ ♪ ♪");
        l.instrumental = true;
        m_lines.clear();
        m_lines.append(l);
        m_candidates.clear();
        m_refLines = m_lines;
        m_hasSynced = true;
        m_hasLyrics = true;
        m_worded = false;
        m_loading = false;
        m_syncSource = obj.value(QStringLiteral("source")).toString().trimmed();
        if (m_syncSource.isEmpty())
            m_syncSource = QStringLiteral("lrclib");
        publishLines();
        emit changed();
        return;
    }
    const QString file = obj.value(QStringLiteral("lyricsfile")).toString();
    QVector<LrcLine> worded = parseLyricsfile(file);
    if (worded.size() >= 2) {
        // This is the only word-level timing LRCLIB can give. Prefer it to
        // the line-only LRC; keep the plain text of the record as reference.
        bool hasWords = false;
        for (const LrcLine &l : worded)
            if (!l.words.isEmpty()) { hasWords = true; break; }
        if (hasWords) {
            rememberPlain(obj.value(QStringLiteral("plainLyrics")).toString(), "lrclib");
            adoptWorded(std::move(worded), "lrclib", /*local=*/false, /*musical=*/false);
            return;
        }
    }
    rememberPlain(obj.value(QStringLiteral("plainLyrics")).toString(), "lrclib");
    const QString synced = obj.value(QStringLiteral("syncedLyrics")).toString();
    if (!synced.trimmed().isEmpty())
        adoptSynced(synced, "lrclib", /*filterCredits=*/true);
}

void Lyrics::rememberPlain(const QString &plain, const char *source)
{
    if (!m_plain.trimmed().isEmpty() || plain.trimmed().isEmpty())
        return;
    m_plain = plain;
    m_plainSource = QString::fromLatin1(source);
    // A word-level source adopted before this plain arrived can belong to
    // another recording with a similar title. Now that the real words of
    // this track are known, drop it instead of showing the wrong lyrics.
    if (!m_lines.isEmpty() && !plainMatchesLines(m_plain, m_lines)) {
        qInfo().noquote() << QStringLiteral("[lyrics] letra adoptada descartada: no es de esta cancion");
        m_lines.clear();
        m_candidates.clear();
        m_refLines.clear();
        m_worded = false;
        m_hasSynced = false;
        m_hasLyrics = true;
        m_syncSource.clear();
        m_upgradable = false;
        publishLines();
        emit changed();
    }
}

bool Lyrics::adoptSynced(const QString &lrc, const QString &source,
                         bool filterCredits)
{
    QVector<LrcLine> parsed = parseLrc(lrc, filterCredits);
    if (parsed.size() < 2)
        return false;   // almost nothing: it is not worth hiding the plain text

    // A reference that runs past the real end of the track is another
    // version of the song (the studio take of an acoustic video). It is
    // neither the timeline of this video nor its lyrics: using it moved
    // the karaoke of the take that is playing.
    if (!referenceFitsDuration(parsed)) {
        double last = 0.0;
        for (const LrcLine &l : parsed)
            last = qMax(last, l.time);
        qInfo().noquote()
            << QString("[lyrics] \"%1\" no es de esta version (letra hasta "
                       "%2 s, pista de %3 s): se descarta")
                   .arg(source)
                   .arg(QString::number(last, 'f', 1))
                   .arg(m_duration);
        return false;
    }

    if (m_upgradable) {
        // The set on screen came from the cache and had no word timings.
        // A late timed source is the real timeline: keep its reference AND
        // show its lines (only when it is the same song), so a word-level
        // candidate can align with it instead of with the stale cache.
        m_refLines = parsed;
        int same = 0;
        for (const LrcLine &p : parsed) {
            const QString key = norm(p.text);
            if (key.isEmpty())
                continue;
            for (const LrcLine &c : m_lines) {
                if (!norm(c.text).isEmpty() && norm(c.text) == key) {
                    ++same;
                    break;
                }
            }
        }
        if (same >= 2) {
            distributeWordTimes(parsed);
            m_lines = parsed;
            m_syncSource = source;
            // A late line-level source is now the answer on screen: mark it
            // as found so settleOrFail() cannot wipe it with "sin letra".
            m_hasSynced = true;
            m_hasLyrics = true;
            markNoteStretches(m_lines);
            markChorus(m_lines);
            computeWordMeta(m_lines);
            ++m_translationGen;
            m_translated = false;
            qInfo().noquote() << QString("[lyrics] linea temporal corregida "
                                         "desde %1").arg(source);
            if (!m_lines.isEmpty())
                saveToDiskCache(/*found=*/true);
            publishLines();
            startTranslate();
            emit changed();
        }
        maybeUpgradeWorded();
        return true;
    }
    m_synced = lrc;
    // The timed lines of the video are kept as the reference: the word
    // level timings that come later are aligned with them.
    m_refLines = parsed;
    // The word level lyrics are never replaced by the line ones.
    if (!m_worded) {
        distributeWordTimes(parsed);
        m_lines = std::move(parsed);
    } else {
        // The lines of the video arrived after the karaoke: the words are
        // aligned with them now. The alignment is done from the raw lines,
        // so the shift is never applied twice, and the sources are
        // compared again now that the timeline of the video is here.
        if (!m_wordedRaw.isEmpty()) {
            QVector<LrcLine> aligned = m_wordedRaw;
            if (alignWords(aligned, m_refLines, &m_wordedScore))
                m_lines = std::move(aligned);
        }
        pickWorded();
    }
    m_hasSynced = true;
    // The lines on screen are the worded ones: their source is the one
    // that does the karaoke, not the video's line reference.
    m_syncSource = m_worded ? m_wordedSource : source;
    return true;
}

// Prepares the lines that are going to be shown: the instrumental markers
// of the video are added, the long gaps are marked, the stretched words are
// cut and the lines that are not sung are removed.
void Lyrics::prepareWordedLines(QVector<LrcLine> &lines) const
{
    // The end of a phrase: the end of its last word when the source gives
    // it (a line without word timings has no known end). It is what tells
    // whether a line is still being sung at a given instant.
    const auto endOf = [](const LrcLine &l) -> double {
        if (l.end > l.time)
            return l.end;
        if (l.words.isEmpty())
            return 0.0;
        const QVariantMap last = l.words.last().toMap();
        return last.value(QStringLiteral("e")).toDouble();
    };
    // True when `t` falls in the middle of a phrase that is still sounding.
    // A marker there cut the last words of the line (the view jumped to the
    // notes while the singer had not finished: "empieza a medias").
    const auto sungAt = [&lines, &endOf](double t) -> bool {
        for (const LrcLine &l : lines) {
            if (l.instrumental)
                continue;
            const double end = endOf(l);
            if (end > 0.0 && t > l.time + 0.05 && t < end - 0.15)
                return true;
        }
        return false;
    };

    // The instrumental markers of the video are added (the album may not
    // have them) and every one of them is marked with as many "♪" as the
    // stretch lasts.
    for (const LrcLine &r : m_refLines) {
        if (!isInstrumental(normLine(r.text)))
            continue;
        // The marker of the video lands inside a phrase: it is not a
        // stretch without voice, the words are still sounding.
        if (sungAt(r.time))
            continue;
        bool covered = false;
        for (const LrcLine &l : lines) {
            if (l.time >= r.time - 0.5 && l.time <= r.time + 2.0) {
                covered = true;
                break;
            }
        }
        if (covered)
            continue;
        LrcLine m = r;
        m.words.clear();
        m.instrumental = true;
        lines.append(m);
    }
    std::sort(lines.begin(), lines.end(),
              [](const LrcLine &x, const LrcLine &y) { return x.time < y.time; });
    markNoteStretches(lines);
    markLongGaps(lines);
    expandInstrumentals(lines);
    // The lines that are not sung are removed. The stretched words are
    // NOT cut here: that is an artefact of some sources (the last word of
    // the line inherits the end of it) and it is cut where it is born,
    // in the parser of each source. The musical timings keep the note
    // that is held.
    dropJunkLines(lines, m_title, m_artist);
    collapseDuplicateLines(lines);
}

// Picks the word level source that fits the song best and shows it. The
// sources are compared with the timeline of the video being played: the
// one that matches more lines is the same take of the song, and the one
// with more word level timings has the richer karaoke.
void Lyrics::pickWorded()
{
    if (m_candidates.isEmpty())
        return;
    const bool canCompare = m_refLines.size() >= 2;
    int best = -1;
    WordedScore bestScore;
    QVector<LrcLine> bestLines;
    QSet<int> rejected;
    for (int i = 0; i < m_candidates.size(); ++i) {
        const WordedCandidate &c = m_candidates.at(i);
        QVector<LrcLine> lines = c.lines;
        WordedScore score;
        // The video timeline may be missing or may not have the lines the
        // source joined. The plain lyric of this track is the last check
        // that the source is not another song with a similar title.
        if (!plainMatchesLines(m_plain, lines)) {
            qInfo().noquote()
                << QString("[lyrics] la fuente %1 no coincide con la letra de referencia: se descarta")
                       .arg(c.source);
            rejected.insert(i);
            continue;
        }
        if (canCompare) {
            // The alignment moves the lines, and it refuses a source that
            // is another take of the song.
            if (!alignWords(lines, m_refLines, &score, c.musical)) {
                // A line-level source often joins phrases that a word-level
                // source keeps apart ("Never forget, the way you took me by
                // surprise" vs two short lines). No line matches then, but
                // the candidate already passed the title and duration checks
                // when it was fetched. Keep it with its own timings instead
                // of losing word-by-word sync completely.
                score.usable = true;
                score.matched = 0;
                qInfo() << "[lyrics] fuente" << c.source
                        << "sin correspondencia de lineas: se usa tal cual";
            }
            // The musical timings are only trusted when the source is
            // clearly the same song: the video does not have the lines
            // that are only spoken (the dialogue of a duet), so the
            // match is never complete.
            if (score.matched > 0 && c.musical
                && score.matched * 20 < score.total * 7) {
                qInfo() << "[lyrics] la fuente" << c.source
                        << "no coincide con el video: se descarta";
                continue;
            }
        }
        score.musical = c.musical;
        if (best < 0 || score.betterThan(bestScore)) {
            best = i;
            bestScore = score;
            bestLines = std::move(lines);
        }
    }
    if (best < 0) {
        if (!canCompare) {
            // Without the timeline of the video the sources cannot be
            // compared: the first one is used (the local cache, which is
            // instant). A source rejected by the plain reference is not
            // a candidate at all.
            for (int i = 0; i < m_candidates.size(); ++i) {
                if (rejected.contains(i))
                    continue;
                best = i;
                bestLines = m_candidates.at(i).lines;
                break;
            }
            if (best < 0)
                return;
        } else {
            return;   // none of them is this take of the song
        }
    }
    // The chosen source may not have the adlibs of the intro (Apple Music
    // starts with the first verse and leaves out the whispered name of the
    // artist): a line of another aligned source that falls in a hole of
    // this one is kept, so nothing that is sung is missing.
    if (canCompare && best >= 0) {
        QVector<LrcLine> merged = bestLines;
        for (int i = 0; i < m_candidates.size(); ++i) {
            if (i == best)
                continue;
            QVector<LrcLine> other = m_candidates.at(i).lines;
            WordedScore sc;
            if (!alignWords(other, m_refLines, &sc, m_candidates.at(i).musical))
                continue;
            for (const LrcLine &l : other) {
                if (l.instrumental || l.text.trimmed().isEmpty())
                    continue;
                bool near = false;
                for (const LrcLine &b : merged) {
                    if (qAbs(b.time - l.time) < 2.0) {
                        near = true;
                        break;
                    }
                }
                if (!near)
                    merged.append(l);
            }
        }
        std::sort(merged.begin(), merged.end(),
                  [](const LrcLine &a, const LrcLine &b) {
                      return a.time < b.time;
                  });
        bestLines = std::move(merged);
    }
    // Instrumental stretches are not sung, so the "missing adlib" merge
    // above skips them. A source that wins the vote may have no intro
    // marker though: keep the ♪ lines of EVERY candidate (even one that did
    // not align), or the intro the first source had vanishes when a later
    // source wins. prepareWordedLines() marks them and drops duplicates
    // against the video reference.
    for (const WordedCandidate &c : m_candidates) {
        for (const LrcLine &l : c.lines) {
            if (!l.instrumental && !isNoteOnly(l.text))
                continue;
            bool have = false;
            for (const LrcLine &b : bestLines) {
                if (b.instrumental && qAbs(b.time - l.time) < 1.5) {
                    have = true;
                    break;
                }
            }
            if (have)
                continue;
            LrcLine marker = l;
            marker.instrumental = true;
            marker.words.clear();
            bestLines.append(marker);
        }
    }
    std::sort(bestLines.begin(), bestLines.end(),
              [](const LrcLine &a, const LrcLine &b) { return a.time < b.time; });
    prepareWordedLines(bestLines);
    m_lines = std::move(bestLines);
    m_wordedRaw = m_candidates.at(best).lines;
    m_wordedSource = m_candidates.at(best).source;
    m_localWorded = m_candidates.at(best).local;
    m_wordedScore = bestScore;
    m_current = best;
    m_hasSynced = true;
    m_syncSource = m_wordedSource;
    m_worded = true;
}

// A line-level cache hit shows lines without word timings. A word-level
// candidate that aligns with the video reference replaces them here.
// Candidates without word timings never get here, so a late line-level
// source still cannot replace a timed set (anti-flicker).
void Lyrics::maybeUpgradeWorded()
{
    if (!m_upgradable || m_candidates.isEmpty() || hasWordTimings())
        return;
    QVector<LrcLine> bestLines;
    QVector<LrcLine> bestRaw;
    WordedScore bestScore;
    QString bestSource;
    bool bestLocal = false;
    for (const WordedCandidate &c : m_candidates) {
        bool worded = false;
        for (const LrcLine &l : c.lines) {
            if (l.words.size() > 1) {
                worded = true;
                break;
            }
        }
        if (!worded)
            continue;
        QVector<LrcLine> lines = c.lines;
        WordedScore score;
        if (!alignWords(lines, m_refLines, &score, c.musical)) {
            // Different line split: no text match, but the source passed
            // the title and duration checks. Keep its own timings so the
            // cache can be upgraded to word-by-word karaoke.
            score.usable = true;
            score.matched = 0;
        }
        if (!score.usable)
            continue;
        score.musical = c.musical;
        if (bestLines.isEmpty() || score.betterThan(bestScore)) {
            bestLines = std::move(lines);
            bestRaw = c.lines;
            bestScore = score;
            bestSource = c.source;
            bestLocal = c.local;
        }
    }
    if (bestLines.isEmpty())
        return;
    prepareWordedLines(bestLines);
    m_lines = std::move(bestLines);
    m_wordedRaw = bestRaw;
    m_wordedSource = bestSource;
    m_localWorded = bestLocal;
    m_wordedScore = bestScore;
    m_worded = true;
    m_hasSynced = true;
    m_syncSource = bestSource;
    m_upgradable = false;   // one upgrade per fetch

    // The translation in flight was built for the line-level set: drop its
    // replies and translate the final (word-level) lines instead.
    ++m_translationGen;
    m_translated = false;
    qInfo().noquote() << QString("[lyrics] mejora a letra a letra desde %1")
                             .arg(bestSource);
    if (!m_lines.isEmpty())
        saveToDiskCache(/*found=*/true);
    publishLines();
    startTranslate();
    emit changed();
}

// A word level source is kept as a candidate: the ones that arrive later
// are compared with it and the best aligned one is the one on screen.
bool Lyrics::adoptWorded(QVector<LrcLine> lines, const QString &source,
                         bool local, bool musical)
{
    if (lines.size() < 2)
        return false;
    // Providers split words ("Nev er for get"). Join them before comparing
    // with a line-level reference: otherwise the text never matches and a
    // valid karaoke source is thrown away as "another version".
    joinSplitWords(lines, m_plain);
    sanitizeWordStamps(lines);
    WordedCandidate candidate;
    candidate.lines = std::move(lines);
    candidate.source = source;
    candidate.local = local;
    candidate.musical = musical;
    m_candidates.append(candidate);
    pickWorded();
    maybeUpgradeWorded();
    return m_worded;
}

// Aligns the word timings with a reference timeline (the timed lyrics of the
// very video being played). The word level timings come from the ALBUM and
// the video may cut the intro (or the outro): without this correction the
// karaoke front runs seconds ahead of the voice and the lines look already
// sung. The offset is the median of the difference between the lines that
// match by text.

// Converts {"secs":N,"nanos":M} to seconds.
static double secsOf(const QJsonValue &v)
{
    const QJsonObject o = v.toObject();
    return o.value(QStringLiteral("secs")).toDouble()
        + o.value(QStringLiteral("nanos")).toDouble() / 1e9;
}

bool Lyrics::trySonoraCache()
{
    if (kOnlySelectedSources)
        return false;
    if (m_videoId.isEmpty())
        return false;
    const QString path = QDir::homePath()
        + QStringLiteral("/.cache/sonora/cache.sqlite");
    if (!QFile::exists(path))
        return false;

    // Own and ephemeral connection, read only. The handle is destroyed
    // BEFORE removeDatabase(): if it is still alive, Qt warns that the
    // connection is in use.
    QByteArray raw;
    const QString conn = QStringLiteral("lotus_lyrics");
    {
        {
            QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), conn);
            db.setConnectOptions(QStringLiteral("QSQLITE_OPEN_READONLY"));
            db.setDatabaseName(path);
            if (db.open()) {
                QSqlQuery q(db);
                q.prepare(QStringLiteral("SELECT value FROM lyrics WHERE key LIKE :k "
                                         "ORDER BY stored DESC LIMIT 1"));
                q.bindValue(QStringLiteral(":k"),
                            QStringLiteral("youtube:%1:lyrics:%").arg(m_videoId));
                if (q.exec() && q.next())
                    raw = q.value(0).toString().toUtf8();
                db.close();
            }
        }
        QSqlDatabase::removeDatabase(conn);
    }

    if (raw.isEmpty())
        return false;

    const QJsonArray hits =
        QJsonDocument::fromJson(raw).object().value(QStringLiteral("hits")).toArray();

    // The hit with the most "worded" lines wins; on a tie, the most
    // reliable source (Apple Music has the most exact word timings).
    static const QHash<QString, int> rank{
        { QStringLiteral("Apple Music"), 0 }, { QStringLiteral("Musixmatch"), 1 },
        { QStringLiteral("NetEase"), 2 },     { QStringLiteral("Kugou"), 3 },
        { QStringLiteral("LrcLib"), 4 } };

    QVector<LrcLine> best;
    int bestWorded = -1;
    int bestRank = 99;
    QString bestSource;
    for (const QJsonValue &hv : hits) {
        const QJsonObject h = hv.toObject();
        const QJsonArray ls = h.value(QStringLiteral("lyrics")).toObject()
                                  .value(QStringLiteral("Synced")).toObject()
                                  .value(QStringLiteral("lines")).toArray();
        QVector<LrcLine> parsed;
        int worded = 0;
        for (const QJsonValue &lv : ls) {
            const QJsonObject lo = lv.toObject();
            const QString text =
                lo.value(QStringLiteral("text")).toString().trimmed();
            if (text.isEmpty())
                continue;
            LrcLine line;
            line.time = secsOf(lo.value(QStringLiteral("start")));
            line.text = stripMaskedTokens(text);
            const QJsonArray ws = lo.value(QStringLiteral("words")).toArray();
            // The format is word level even when the line has a single
            // word (the whispered name of the intro): it is sung, so the
            // "Artist - Title" filter must keep it.
            line.sung = !ws.isEmpty();
            if (ws.size() > 1) {
                ++worded;
                for (const QJsonValue &wv : ws) {
                    const QJsonObject wo = wv.toObject();
                    const QString rawWord =
                        wo.value(QStringLiteral("text")).toString();
                    if (isMaskedToken(rawWord))
                        continue;
                    const QString wt = stripMask(rawWord);
                    QVariantMap wm;
                    wm.insert(QStringLiteral("t"),
                              secsOf(wo.value(QStringLiteral("start"))));
                    wm.insert(QStringLiteral("e"),
                              secsOf(wo.value(QStringLiteral("end"))));
                    wm.insert(QStringLiteral("text"), wt);
                    line.words.append(wm);
                }
                if (line.words.size() < 2)
                    line.words.clear();
            }
            parsed.append(line);
        }
        if (parsed.size() < 2)
            continue;
        const QString src = h.value(QStringLiteral("source")).toString();
        const int rk = rank.value(src, 9);
        if (worded > bestWorded || (worded == bestWorded && rk < bestRank)) {
            bestWorded = worded;
            bestRank = rk;
            best = parsed;
            bestSource = src;
        }
    }

    if (best.size() < 2)
        return false;

    const QString source = QStringLiteral("lotus tune · %1").arg(
        bestSource.isEmpty() ? QStringLiteral("cache") : bestSource);
    if (bestWorded <= 0) {
        // Without word level timings this is not karaoke: it is kept aside
        // and the network is asked first (YouTube Music may bring the real
        // word timings).
        m_cacheLines = best;
        m_cacheSource = source;
        qInfo().noquote()
            << QString("[lyrics] cache local sin letra a letra: se sigue con la red");
        return false;
    }

    const bool musical = source.contains(QStringLiteral("Apple Music"));
    if (!musical)
        clampStretchedWords(best);
    return adoptWorded(std::move(best), source, /*local=*/true, musical);
}

// Fallback of the Sonora cache: look it up by TITLE and ARTIST, not only
// by videoId. The shell widget does it like this (prefiltering in SQL
// with `instr` and comparing every hit properly) and that is why the
// widget finds word timings for tracks whose videoId is not the one
// Sonora cached: the app fell back to YTM/LRCLIB (times per line) and
// the word level karaoke disappeared. Now the app uses the same search
// and brings the word level timings.
bool Lyrics::trySonoraByTitle()
{
    if (kOnlySelectedSources)
        return false;
    if (m_title.isEmpty())
        return false;
    const QString path = QDir::homePath()
        + QStringLiteral("/.cache/sonora/cache.sqlite");
    if (!QFile::exists(path))
        return false;

    QByteArray conn;
    QVector<QByteArray> payloads;
    {
        // Own and ephemeral connection, read only. The handle is
        // destroyed BEFORE removeDatabase(): if it is still alive, Qt
        // warns that the connection is in use.
        const QString cname = QStringLiteral("lotus_lyrics_title");
        {
            QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), cname);
            db.setConnectOptions(QStringLiteral("QSQLITE_OPEN_READONLY"));
            db.setDatabaseName(path);
            if (db.open()) {
                QSqlQuery q(db);
                // Cheap prefilter: only the rows whose text mentions the
                // track. The good comparison comes later, with the JSON
                // already parsed. Several needles are tried because the
                // app's title usually has little tails ("Not Ready to
                // Die (From "Call of the Dead")") that the cache stores
                // bare.
                QStringList needles;
                const QString bare = stripParenthetical(m_title);
                if (!bare.isEmpty() && bare != m_title)
                    needles << bare;
                needles << m_title;
                // The first words of the title: a short prefix that
                // appears inside the row's value.
                const QStringList words = m_title.split(QLatin1Char(' '),
                                                        Qt::SkipEmptyParts);
                if (words.size() >= 3) {
                    QString head = words.mid(0, 3).join(QLatin1Char(' '));
                    if (head.size() >= 6 && !needles.contains(head))
                        needles << head;
                }
                if (!m_artist.isEmpty())
                    needles << m_artist;
                for (const QString &needle : needles) {
                    if (needle.isEmpty())
                        continue;
                    q.prepare(QStringLiteral("SELECT value FROM lyrics "
                                             "WHERE instr(lower(value), lower(?)) > 0 "
                                             "LIMIT 60"));
                    q.bindValue(0, needle);
                    if (q.exec()) {
                        while (q.next())
                            payloads.append(q.value(0).toString().toUtf8());
                    }
                    if (!payloads.isEmpty())
                        break;
                }
                db.close();
            }
        }
        QSqlDatabase::removeDatabase(cname);
    }
    if (payloads.isEmpty())
        return false;

    qInfo() << "[lyrics] cache local por titulo: filas =" << payloads.size()
            << "pista =" << m_trackKey;

    static const QHash<QString, int> rank{
        { QStringLiteral("Apple Music"), 0 }, { QStringLiteral("Musixmatch"), 1 },
        { QStringLiteral("NetEase"), 2 },     { QStringLiteral("Kugou"), 3 },
        { QStringLiteral("LrcLib"), 4 } };

    const QString wantTitle = norm(m_title);
    const QString wantArtist = norm(m_artist);

    QVector<LrcLine> best;
    int bestWorded = -1;
    int bestRank = 99;
    int bestDiff = 1 << 30;
    QString bestSource;
    for (const QByteArray &raw : payloads) {
        const QJsonObject entry =
            QJsonDocument::fromJson(raw).object();
        const QJsonArray hits = entry.value(QStringLiteral("hits")).toArray();
        for (const QJsonValue &hv : hits) {
            const QJsonObject h = hv.toObject();
            // Is this the track? Title and artist (the artist may come
            // with suffixes: "Artist - Theme").
            const QString hTitle = norm(h.value(QStringLiteral("title")).toString());
            const QString hArtist = norm(h.value(QStringLiteral("artist")).toString());
            if (!wantTitle.isEmpty() && !hTitle.isEmpty()
                && !hTitle.contains(wantTitle) && !wantTitle.contains(hTitle))
                continue;
            if (!wantArtist.isEmpty() && !hArtist.isEmpty()
                && !hArtist.contains(wantArtist) && !wantArtist.contains(hArtist))
                continue;

            const QJsonArray ls = h.value(QStringLiteral("lyrics")).toObject()
                                      .value(QStringLiteral("Synced")).toObject()
                                      .value(QStringLiteral("lines")).toArray();
            QVector<LrcLine> parsed;
            int worded = 0;
            for (const QJsonValue &lv : ls) {
                const QJsonObject lo = lv.toObject();
                const QString text =
                    lo.value(QStringLiteral("text")).toString().trimmed();
                if (text.isEmpty())
                    continue;
                LrcLine line;
                line.time = secsOf(lo.value(QStringLiteral("start")));
                line.text = stripMaskedTokens(text);
                const QJsonArray ws = lo.value(QStringLiteral("words")).toArray();
                // Word level format: the line is sung even when it has a
                // single word (the whispered name of the intro), so the
                // "Artist - Title" filter must keep it.
                line.sung = !ws.isEmpty();
                if (ws.size() > 1) {
                    ++worded;
                    for (const QJsonValue &wv : ws) {
                        const QJsonObject wo = wv.toObject();
                        const QString rawWord =
                            wo.value(QStringLiteral("text")).toString();
                        if (isMaskedToken(rawWord))
                            continue;
                        const QString wt = stripMask(rawWord);
                        QVariantMap wm;
                        wm.insert(QStringLiteral("t"),
                                  secsOf(wo.value(QStringLiteral("start"))));
                        wm.insert(QStringLiteral("e"),
                                  secsOf(wo.value(QStringLiteral("end"))));
                        wm.insert(QStringLiteral("text"), wt);
                        line.words.append(wm);
                    }
                    if (line.words.size() < 2)
                        line.words.clear();
                }
                parsed.append(line);
            }
            if (parsed.size() < 2)
                continue;
            const QString src = h.value(QStringLiteral("source")).toString();
            const int rk = rank.value(src, 9);
            // The track's duration in the cache, used to break ties.
            int diff = 0;
            const QJsonObject dur = h.value(QStringLiteral("duration")).toObject();
            if (m_duration > 0 && dur.contains(QStringLiteral("secs"))) {
                const int ds = dur.value(QStringLiteral("secs")).toInt();
                diff = qAbs(ds - m_duration);
            }
            // Order: first the one with word level timings, then the most
            // reliable source and then the one that fits the duration.
            const bool better = (worded > bestWorded)
                || (worded == bestWorded && rk < bestRank)
                || (worded == bestWorded && rk == bestRank && diff < bestDiff);
            if (better) {
                bestWorded = worded;
                bestRank = rk;
                bestDiff = diff;
                best = parsed;
                bestSource = src;
            }
        }
    }

    if (best.size() < 2)
        return false;

    const QString source = QStringLiteral("sonora · %1").arg(
        bestSource.isEmpty() ? QStringLiteral("cache") : bestSource);
    if (bestWorded <= 0) {
        // Same as the cache by id: without word timings it is only the last
        // resort.
        m_cacheLines = best;
        m_cacheSource = source;
        qInfo().noquote()
            << QString("[lyrics] cache local (por titulo) sin letra a letra: se sigue con la red");
        return false;
    }

    // The timings of Apple Music are the musical ones (the held note is
    // long, the rest of the syllables are short). Musixmatch richsync is
    // not always right inside a line: it can leave a word sounding for a
    // second and a half while the singer has already moved on, so when
    // both sources exist the Apple one wins.
    const bool musical = source.contains(QStringLiteral("Apple Music"));
    // The last word of a richsync is stretched to the end of the phrase;
    // a musical source does not need it, and its held note is real.
    if (!musical)
        clampStretchedWords(best);
    return adoptWorded(std::move(best), source, /*local=*/true, musical);
}

void Lyrics::settleOrFail()
{
    if (m_upgradable) {
        // The cache is the answer on screen. A line-level source finding
        // nothing better must not become a "no lyrics" state.
        finish();
        return;
    }
    if (m_hasLyrics || !m_plain.trimmed().isEmpty()) {
        finish();
        return;
    }
    // Last resort: the Sonora lyrics without word level timings (the
    // network had nothing better for this track).
    if (m_cacheLines.size() >= 2) {
        m_lines = m_cacheLines;
        // The timeline of the video may be here already: the lines are
        // aligned with it, and the stretched words and the lines that are
        // not sung are cleaned.
        if (m_refLines.size() >= 2)
            alignWords(m_lines, m_refLines);
        clampStretchedWords(m_lines);
        dropJunkLines(m_lines, m_title, m_artist);
        m_hasSynced = true;
        m_syncSource = m_cacheSource;
        qInfo().noquote()
            << QString("[lyrics] cache local por lineas (ultimo recurso): %1")
                   .arg(m_cacheSource);
        finish();
        return;
    }
    // Nothing at all: Musixmatch is tried (it also has the line timings)
    // and, if it does not know the song, NetEase. Each source is asked ONCE:
    // without this guard the NetEase "no match" reply called settleOrFail()
    // again, which launched the same search in a loop (one request every
    // ~300 ms until the app was closed).
    if (!m_mxmTried && kEnableMusixmatch) {
        startMusixmatch();
        return;
    }
    if (m_neteaseTried) {
        fail(QStringLiteral("Sin letra disponible"));
        return;
    }
    m_neteaseTried = true;
    startNetease();
}

void Lyrics::finish()
{
    m_loading = false;
    m_hasLyrics = m_hasSynced || !m_plain.trimmed().isEmpty();
    if (m_hasLyrics)
        m_error.clear();

    // The lyrics we have bring no word level timings: Musixmatch is asked for
    // its "klyric" (which does bring them) to get the word level karaoke,
    // like the shell widget. If it arrives, it replaces the lyrics.
    // It is also asked when the local cache brought the karaoke: the two
    // are compared with the timeline of the video and the best aligned
    // one wins.
    if (m_hasSynced && !m_mxmTried
        && !m_title.trimmed().isEmpty()
        && (!hasWordTimings() || m_localWorded)) {
        // The lyrics have no word level timings: Musixmatch is asked for
        // them (it is the catalogue YouTube Music uses) and, if it does not
        // have them either, NetEase.
        if (!m_mxmTried)
            startMusixmatch();
    }

    // The lines of a source without word timings did not go through
    // prepareWordedLines: a notes-only line would still reach the view as
    // text (a lone "♪" where the dots belong).
    if (m_published)
        return;
    m_publishFailed = false;
    schedulePublish();
}

void Lyrics::schedulePublish()
{
    if (!m_publishTimer)
        return;
    // Rearmed by every source that lands. LRCLIB, NetEase and Liriqo
    // answer in parallel; 900 ms after the last one the set is final.
    m_publishTimer->start(900);
}

static bool shouldJoinFragments(const QString &a, const QString &b,
                                const QSet<QString> &dict,
                                const QSet<QString> &dictPairs = {})
{
    static const QSet<QString> keep = {
        QStringLiteral("a"), QStringLiteral("an"), QStringLiteral("and"),
        QStringLiteral("are"), QStringLiteral("as"), QStringLiteral("at"),
        QStringLiteral("be"), QStringLiteral("but"), QStringLiteral("by"),
        QStringLiteral("can"), QStringLiteral("do"), QStringLiteral("for"),
        QStringLiteral("from"), QStringLiteral("get"), QStringLiteral("go"),
        QStringLiteral("had"), QStringLiteral("has"), QStringLiteral("have"),
        QStringLiteral("her"), QStringLiteral("his"), QStringLiteral("how"),
        QStringLiteral("i"), QStringLiteral("if"), QStringLiteral("in"),
        QStringLiteral("is"),
        QStringLiteral("it"), QStringLiteral("just"), QStringLiteral("know"),
        QStringLiteral("let"), QStringLiteral("like"), QStringLiteral("me"),
        QStringLiteral("my"), QStringLiteral("no"), QStringLiteral("not"),
        QStringLiteral("now"), QStringLiteral("of"), QStringLiteral("on"),
        QStringLiteral("one"), QStringLiteral("or"), QStringLiteral("our"),
        QStringLiteral("out"), QStringLiteral("say"), QStringLiteral("see"),
        QStringLiteral("she"), QStringLiteral("so"), QStringLiteral("that"),
        QStringLiteral("the"), QStringLiteral("they"), QStringLiteral("this"),
        QStringLiteral("to"), QStringLiteral("two"), QStringLiteral("up"),
        QStringLiteral("want"), QStringLiteral("was"), QStringLiteral("we"),
        QStringLiteral("what"), QStringLiteral("when"), QStringLiteral("where"),
        QStringLiteral("who"), QStringLiteral("why"), QStringLiteral("will"),
        QStringLiteral("with"), QStringLiteral("you"), QStringLiteral("your"),
    };
    static const QSet<QString> suffixes = {
        QStringLiteral("ing"), QStringLiteral("er"), QStringLiteral("ers"),
        QStringLiteral("ed"), QStringLiteral("ly"), QStringLiteral("ry"),
        QStringLiteral("ture"), QStringLiteral("dent"), QStringLiteral("dle"),
        QStringLiteral("tle"), QStringLiteral("ble"), QStringLiteral("gle"),
        QStringLiteral("ple"), QStringLiteral("ther"), QStringLiteral("ond"),
        QStringLiteral("nize"), QStringLiteral("come"), QStringLiteral("get"),
        QStringLiteral("prise"), QStringLiteral("ber"),
        QStringLiteral("bye"), QStringLiteral("zon"),
        QStringLiteral("ish"),
    };
    QString x = a.trimmed();
    QString y = b.trimmed();
    // A word stamp can carry its punctuation ("ing?"). It belongs to the
    // phrase, not to the fragment, so it must not stop a split from joining.
    while (!x.isEmpty() && !x.at(x.size() - 1).isLetter())
        x.chop(1);
    while (!y.isEmpty() && !y.at(y.size() - 1).isLetter())
        y.chop(1);
    static const QSet<QString> prefixes = {
        QStringLiteral("for"), QStringLiteral("per"), QStringLiteral("in"),
        QStringLiteral("de"), QStringLiteral("re"), QStringLiteral("co"),
        QStringLiteral("be"),
    };
    if (x.isEmpty() || y.isEmpty())
        return false;
    for (const QChar &c : x + y)
        if (!c.isLetter())
            return false;
    if (dict.contains(x.toLower() + y.toLower()))
        return true;
    // Both words exist side by side in the clean text: they are two words,
    // not fragments of one. Otherwise "us cry" is glued back to "uscry"
    // right after restoreSpacesFromPlain split it.
    if (dictPairs.contains(x.toLower() + QLatin1Char(' ') + y.toLower()))
        return false;
    // "for get", "per son" and "be come" are split words, not phrases.
    // Some tails are ordinary words on their own ("get"), so they need an
    // explicit exception here; a prefix before them is still a split word.
    static const QSet<QString> splitTails = {
        QStringLiteral("get"), QStringLiteral("son"),
        QStringLiteral("come"), QStringLiteral("prise"),
        QStringLiteral("ever"),
    };
    if (prefixes.contains(x.toLower()) && x.size() <= 3
        && (y.size() <= 4 || splitTails.contains(y.toLower()))
        && (!keep.contains(y.toLower()) || splitTails.contains(y.toLower())))
        return true;
    if (keep.contains(x.toLower()) || keep.contains(y.toLower()))
        return false;
    if (suffixes.contains(y.toLower()))
        return true;
    if (x.size() <= 2)
        return true;
    // Only short fragments are one split word. A pair like "None too" or
    // "glow don" is two real words and must stay apart: joining them was
    // producing "Nonetoo" and "glowdon" on screen.
    return x.size() <= 3 && y.size() <= 2;
}

// Removes spaces and accents so two spellings of the same sung line match
// even when one of them lost its spaces.
static QString lettersOnly(const QString &s)
{
    QString n = s.normalized(QString::NormalizationForm_KD);
    n.remove(QRegularExpression(QStringLiteral("\\p{M}+")));
    n.remove(QRegularExpression(QStringLiteral("[^\\p{L}\\p{N}]+")));
    return n.toLower();
}

// Comparison key that keeps apostrophes. Without them "bedoin'" and
// "be doin'" look identical, and "let'em" cannot be told apart from the
// clean "let 'em". Curly apostrophes fold into straight ones first.
static QString lettersWithApostrophes(const QString &s)
{
    QString n = s.normalized(QString::NormalizationForm_KD);
    n.remove(QRegularExpression(QStringLiteral("\\p{M}+")));
    n.replace(QStringLiteral("\u2019"), QStringLiteral("'"));
    // Keep punctuation: a provider that drops a space after a comma
    // ("pretty,baby") must still match the clean "pretty, baby".
    n.remove(QRegularExpression(QStringLiteral("[^\\p{L}\\p{N}',.!?;-]+")));
    return n.toLower();
}

// Edit distance over two short strings. Used to match a provider's mangled
// line to the clean one ("on lyfa tal" vs "only fatal", "'til" vs "till").
static int editDistance(const QString &a, const QString &b)
{
    const int n = a.size(), m = b.size();
    QVector<int> prev(m + 1), cur(m + 1);
    for (int j = 0; j <= m; ++j)
        prev[j] = j;
    for (int i = 1; i <= n; ++i) {
        cur[0] = i;
        for (int j = 1; j <= m; ++j)
            cur[j] = std::min(std::min(cur[j - 1] + 1, prev[j] + 1),
                              prev[j - 1] + (a.at(i - 1) == b.at(j - 1) ? 0 : 1));
        std::swap(prev, cur);
    }
    return prev[m];
}

void Lyrics::restoreSpacesFromPlain(QVector<LrcLine> &lines,
                                    const QString &plain)
{
    if (plain.trimmed().isEmpty())
        return;
    QStringList clean;
    for (const QString &row : plain.split(QLatin1Char('\n'))) {
        const QString key = lettersOnly(row);
        if (key.size() >= 4)
            clean.append(row.trimmed());
    }
    for (LrcLine &l : lines) {
        if (l.instrumental || l.text.trimmed().isEmpty())
            continue;
        QString key = lettersWithApostrophes(l.text);
        // Providers often decorate stylised lines with a leading/trailing
        // dot or dash (".iMMerse your soUL in LOVE."). Those decorations
        // made the edit distance exceed 2 and the clean line was never
        // matched, leaving the odd capitalisation on screen.
        while (key.startsWith(QLatin1Char('.')) || key.startsWith(QLatin1Char('-')))
            key.remove(0, 1);
        while (key.endsWith(QLatin1Char('.')) || key.endsWith(QLatin1Char('-')))
            key.chop(1);
        if (key.isEmpty())
            continue;
        // The closest clean line wins. Apostrophes take part in the key so
        // "bedoin'" is not mistaken for a different line. Two wrong letters
        // ("pret tylittle" vs "pretty little") are still tolerated.
        QString fixed;
        QString bestKey;
        double best = 0.0;
        int bestDist = 0;
        for (const QString &row : clean) {
            const QString ck = lettersWithApostrophes(row);
            // A provider can append a parenthetical not present in the
            // clean line ("... smile (you're so ...)"). Match the clean
            // line against the start of the sung text in that case.
            const int dist = (key.size() > ck.size())
                                 ? editDistance(key.left(ck.size()), ck)
                                 : editDistance(key, ck);
            if (dist > 2)
                continue;
            const double sim = 1.0 - double(dist) / qMax(key.size(), ck.size());
            if (sim > best) {
                best = sim;
                bestDist = dist;
                bestKey = ck;
                fixed = row;
            }
        }
        if (best < 0.85 || bestDist > 2 || fixed == l.text)
            continue;
        // If the provider appended words the plain line does not have,
        // keep that tail and replace only the matching prefix.
        QString repaired = fixed;
        const QStringList cleanWords = fixed.split(
            QRegularExpression(QStringLiteral("\\s+")), Qt::SkipEmptyParts);
        const QStringList sungWords = l.text.split(
            QRegularExpression(QStringLiteral("\\s+")), Qt::SkipEmptyParts);
        if (key.size() > bestKey.size() + 3
            && sungWords.size() > cleanWords.size()) {
            QStringList out = cleanWords;
            for (int i = cleanWords.size(); i < sungWords.size(); ++i)
                out.append(sungWords.at(i));
            repaired = out.join(QLatin1Char(' '));
        }
        // Rebuild the word stamps from the clean words, keeping the times.
        // A provider that dropped spaces often also dropped them inside a
        // word, so the counts usually match.
        const QStringList words = repaired.split(
            QRegularExpression(QStringLiteral("\\s+")), Qt::SkipEmptyParts);
        if (words.size() == l.words.size()) {
            for (int i = 0; i < words.size(); ++i) {
                QVariantMap w = l.words.at(i).toMap();
                w.insert(QStringLiteral("text"), words.at(i));
                l.words[i] = w;
            }
        } else if (words.size() > l.words.size() && !l.words.isEmpty()) {
            // A provider glued the last words into one stamp ("Let ",
            // "uscry"). Split that stamp and share its duration by
            // character count so karaoke still highlights every word.
            const int extra = words.size() - l.words.size();
            QVariantList rebuilt;
            for (int i = 0; i + 1 < l.words.size(); ++i) {
                QVariantMap w = l.words.at(i).toMap();
                w.insert(QStringLiteral("text"), words.at(i));
                rebuilt.append(w);
            }
            QVariantMap last = l.words.last().toMap();
            const double t = last.value(QStringLiteral("t")).toDouble();
            const double e = last.value(QStringLiteral("e")).toDouble();
            const int base = l.words.size() - 1;
            int total = 0;
            for (int k = 0; k <= extra; ++k)
                total += words.at(base + k).size();
            int used = 0;
            for (int k = 0; k <= extra; ++k) {
                QVariantMap part = last;
                part.insert(QStringLiteral("text"), words.at(base + k));
                const int len = words.at(base + k).size();
                part.insert(QStringLiteral("t"),
                            t + (e - t) * double(used) / total);
                used += len;
                part.insert(QStringLiteral("e"),
                            t + (e - t) * double(used) / total);
                part.insert(QStringLiteral("held"), k == extra);
                rebuilt.append(part);
            }
            l.words = rebuilt;
        }
        l.text = repaired;
    }
}

void Lyrics::joinSplitWords(QVector<LrcLine> &lines, const QString &plain)
{
    // A provider that dropped the spaces inside lines is repaired first,
    // using the clean text as the reference. The rest of this function
    // deals with the opposite case: fragments that must be JOINED.
    restoreSpacesFromPlain(lines, plain);
    // The plain text of the same track (from another source) is a clean
    // dictionary: when two fragments form one of its words, they are one
    // word here too. This avoids guessing from fragment length alone.
    QSet<QString> dict;
    for (const QString &w : plain.split(QRegularExpression(QStringLiteral("[^\\p{L}']+")),
                                         Qt::SkipEmptyParts))
        if (w.size() >= 2)
            dict.insert(w.toLower());
    // Adjacent words of the clean text: a generic length rule must not
    // glue them back together after the space restore.
    QSet<QString> dictPairs;
    const QStringList plainWords = plain.split(
        QRegularExpression(QStringLiteral("[^\\p{L}']+")), Qt::SkipEmptyParts);
    for (int i = 0; i + 1 < plainWords.size(); ++i)
        dictPairs.insert(plainWords.at(i).toLower() + QLatin1Char(' ')
                         + plainWords.at(i + 1).toLower());

    static const QRegularExpression split(
        QStringLiteral("(?<![\\p{L}'])([\\p{L}]+) ([\\p{L}]+)(?![\\p{L}'])"));
    // A few words arrive glued ("waittoo", "neverwin"). They are split
    // in both the line text and the word stamps, so karaoke and text agree.
    // A vector, not a hash: the order in which these replacements run is
    // deterministic (a QHash iterates in a random order per process).
    // Longer / more specific rules come first.
    const QVector<QPair<QString, QString>> glued = {
        // Spanish function words glued to the next one (seen in CACHÉ's
        // "MIAU"). Longer rules first so "ylos" is not eaten by "yl".
        {QStringLiteral("eldelincuente"), QStringLiteral("el delincuente")},
        {QStringLiteral("elpresidente"), QStringLiteral("el presidente")},
        {QStringLiteral("undescapotao"), QStringLiteral("un descapotao")},
        {QStringLiteral("delasiesta"), QStringLiteral("de la siesta")},
        {QStringLiteral("lasiesta"), QStringLiteral("la siesta")},
        {QStringLiteral("enla sexta"), QStringLiteral("en La Sexta")},
        {QStringLiteral("tuvecino"), QStringLiteral("tu vecino")},
        {QStringLiteral("elagua"), QStringLiteral("el agua")},
        {QStringLiteral("ycaer"), QStringLiteral("y caer")},
        {QStringLiteral("enla"), QStringLiteral("en la")},
        {QStringLiteral("betoo"), QStringLiteral("be too")},
        {QStringLiteral("infear"), QStringLiteral("in fear")},
        {QStringLiteral("elque"), QStringLiteral("el que")},
        {QStringLiteral("ysi"), QStringLiteral("y si")},
        {QStringLiteral("eldelincuente"), QStringLiteral("el delincuente")},
        {QStringLiteral("elpresidente"), QStringLiteral("el presidente")},
        {QStringLiteral("delasiesta"), QStringLiteral("de la siesta")},
        {QStringLiteral("lasiesta"), QStringLiteral("la siesta")},
        {QStringLiteral("enla sexta"), QStringLiteral("en La Sexta")},
        {QStringLiteral("tuvecino"), QStringLiteral("tu vecino")},
        {QStringLiteral("elque"), QStringLiteral("el que")},
        {QStringLiteral("ysi"), QStringLiteral("y si")},
        {QStringLiteral("hevisto"), QStringLiteral("he visto")},
        {QStringLiteral("lasexta"), QStringLiteral("la sexta")},
        {QStringLiteral("devenirse"), QStringLiteral("de venirse")},
        {QStringLiteral("deesas"), QStringLiteral("de esas")},
        {QStringLiteral("unjubilao"), QStringLiteral("un jubilao")},
        {QStringLiteral("decebra"), QStringLiteral("de cebra")},
        {QStringLiteral("decaché"), QStringLiteral("de caché")},
        {QStringLiteral("deron"), QStringLiteral("de ron")},
        {QStringLiteral("deun"), QStringLiteral("de un")},
        {QStringLiteral("dela"), QStringLiteral("de la")},
        {QStringLiteral("conla"), QStringLiteral("con la")},
        {QStringLiteral("ycon"), QStringLiteral("y con")},
        {QStringLiteral("yhoy"), QStringLiteral("y hoy")},
        {QStringLiteral("ylos"), QStringLiteral("y los")},
        {QStringLiteral("yal"), QStringLiteral("y al")},
        {QStringLiteral("losabe"), QStringLiteral("lo sabe")},
        {QStringLiteral("lagente"), QStringLiteral("la gente")},
        {QStringLiteral("sesiente"), QStringLiteral("se siente")},
        {QStringLiteral("sevino"), QStringLiteral("se vino")},
        {QStringLiteral("telo"), QStringLiteral("te lo")},
        {QStringLiteral("quees"), QStringLiteral("que es")},
        {QStringLiteral("inits"), QStringLiteral("in its")},
        {QStringLiteral("thisdream"), QStringLiteral("this dream")},
        {QStringLiteral("waittoo"), QStringLiteral("wait too")},
        {QStringLiteral("neverwin"), QStringLiteral("never win")},
        {QStringLiteral("alot"), QStringLiteral("a lot")},
        {QStringLiteral("nonetoo"), QStringLiteral("none too")},
        {QStringLiteral("glowdon"), QStringLiteral("glow don")},
        {QStringLiteral("inpharao"), QStringLiteral("in pharaoh")},
        {QStringLiteral("intime"), QStringLiteral("in time")},
        {QStringLiteral("forfar"), QStringLiteral("for far")},
        {QStringLiteral("intoo"), QStringLiteral("into")},
        {QStringLiteral("esnada"), QStringLiteral("es nada")},
        // Apostrophised tokens seen in provider synced text. The plain
        // line is not always available for them, so they live here too.
        {QStringLiteral("bedoin'"), QStringLiteral("be doin'")},
        {QStringLiteral("let'em"), QStringLiteral("let 'em")},
        {QStringLiteral("watch'em"), QStringLiteral("watch 'em")},
        {QStringLiteral("di'a"), QStringLiteral("di a")},
        {QStringLiteral("tylittle"), QStringLiteral("ty little")},
        {QStringLiteral("ty,ba"), QStringLiteral("ty, ba")},
        {QStringLiteral("pret ty"), QStringLiteral("pretty")},
        {QStringLiteral("ba by"), QStringLiteral("baby")},
        {QStringLiteral("pretty,ba by"), QStringLiteral("pretty, baby")},
        {QStringLiteral("di a monds"), QStringLiteral("diamonds")},
        // "Find me on my better days to lose it once again / I'm away":
        // the provider painted "inaway" as one token. "in" is a function
        // word, so no generic rule would ever split it.
        {QStringLiteral("inaway"), QStringLiteral("in away")},
        {QStringLiteral("imaway"), QStringLiteral("I'm away")},
        {QStringLiteral("imnaway"), QStringLiteral("I'm away")},
        {QStringLiteral("maway"), QStringLiteral("'m away")},
        // A short rule above can create these intermediate forms; repair
        // them last so the final text is never left half split.
        {QStringLiteral("lasiesta"), QStringLiteral("la siesta")},
        {QStringLiteral("enla sexta"), QStringLiteral("en La Sexta")},
        {QStringLiteral("decaché"), QStringLiteral("de caché")},
        {QStringLiteral("enla"), QStringLiteral("en la")},
    };
    // Two words that are one word in English. The provider splits them;
    // a generic length rule would also glue real phrases ("one thing").
    static const QHash<QString, QString> compounds = {
        {QStringLiteral("some thing"), QStringLiteral("something")},
        {QStringLiteral("any thing"), QStringLiteral("anything")},
        {QStringLiteral("every thing"), QStringLiteral("everything")},
        {QStringLiteral("no thing"), QStringLiteral("nothing")},
        {QStringLiteral("some one"), QStringLiteral("someone")},
        {QStringLiteral("any one"), QStringLiteral("anyone")},
        {QStringLiteral("every one"), QStringLiteral("everyone")},
        {QStringLiteral("some body"), QStringLiteral("somebody")},
        {QStringLiteral("any body"), QStringLiteral("anybody")},
        {QStringLiteral("every body"), QStringLiteral("everybody")},
    };
    const auto joinCompound = [](const QString &s) {
        QString out = s;
        for (auto it = compounds.cbegin(); it != compounds.cend(); ++it) {
            out.replace(QRegularExpression(QStringLiteral("(?i)(?<![A-Za-z])")
                                           + it.key()
                                           + QStringLiteral("(?![A-Za-z])")),
                        it.value());
        }
        return out;
    };
    // A provider that glued "for far" must not get it glued back by the
    // generic fragment joins below.
    const auto isKnownGlue = [&glued](const QString &a, const QString &b) {
        const QString pair = (a.trimmed() + b.trimmed()).toLower();
        for (const auto &rule : glued)
            if (rule.first == pair)
                return true;
        return false;
    };
    const auto unglue = [&glued](const QString &s) {
        QString out = s;
        for (const auto &rule : glued) {
            // QRegularExpression with (?i) does not handle every accented
            // character the same way across Qt builds. A rule with a non
            // ASCII letter is literal anyway, so replace it as text.
            bool ascii = true;
            for (const QChar &ch : rule.first)
                if (ch.unicode() > 127) { ascii = false; break; }
            if (!ascii) {
                out.replace(rule.first, rule.second, Qt::CaseInsensitive);
                continue;
            }
            out.replace(QRegularExpression(QStringLiteral("(?i)(?<![A-Za-z])")
                                           + rule.first
                                           + QStringLiteral("(?![A-Za-z])")),
                        rule.second);
        }
        return out;
    };
    for (LrcLine &l : lines) {
        QString text = joinCompound(unglue(l.text));
        // A provider sometimes glues the pronoun to the next word.
        static const QRegularExpression gluedI(
            QStringLiteral("\\bI(could|would|will|never|think|know|am|have|"
                           "was|said|saw|feel|remember|mean)\b"));
        text.replace(gluedI, QStringLiteral("I %1%2"));
        // Contractions split as "could n't" or "I will" glued above.
        static const QRegularExpression contraction(
            QStringLiteral("\\b([A-Za-z]+) (n't|'ll|'re|'ve|'s|'d|'m)\\b"));
        text.replace(contraction, QStringLiteral("\\1\\2"));
        // Liriqo splits a possessive as "pharao h's" instead of "pharaoh's".
        static const QRegularExpression possessive(
            QStringLiteral("\\b([A-Za-z]+) h's\\b"));
        text.replace(possessive, QStringLiteral("\\1h's"));
        // Three-piece splits such as "Never for get" and "The per son".
        static const QRegularExpression triple(
            QStringLiteral("\\b([A-Za-z]+) (for|per|in|de|re|co) "
                           "([A-Za-z]{2,5})\\b"));
        for (int pass = 0; pass < 2; ++pass) {
            QRegularExpressionMatchIterator it = triple.globalMatch(text);
            bool changed = false;
            while (it.hasNext()) {
                const QRegularExpressionMatch m = it.next();
                if (isKnownGlue(m.captured(2), m.captured(3)))
                    continue;
                if (!shouldJoinFragments(m.captured(2), m.captured(3), dict, dictPairs))
                    continue;
                text.replace(m.capturedStart(), m.capturedLength(),
                             m.captured(1) + QLatin1Char(' ')
                             + m.captured(2) + m.captured(3));
                changed = true;
                break;
            }
            if (!changed)
                break;
        }
        for (int pass = 0; pass < 3; ++pass) {
            QRegularExpressionMatchIterator it = split.globalMatch(text);
            bool changed = false;
            while (it.hasNext()) {
                const QRegularExpressionMatch m = it.next();
                if (isKnownGlue(m.captured(1), m.captured(2)))
                    continue;
                if (!shouldJoinFragments(m.captured(1), m.captured(2), dict, dictPairs))
                    continue;
                text.replace(m.capturedStart(), m.capturedLength(),
                             m.captured(1) + m.captured(2));
                changed = true;
                break;
            }
            if (!changed)
                break;
        }
        l.text = text;
        // The word stamps need the same glue fixes as the line text, or the
        // karaoke highlights "Icould" and "n't" as separate fragments.
        static const QRegularExpression gluedIWord(
            QStringLiteral("^I(could|would|will|never|think|know|am|have|"
                           "was|said|saw|feel|remember|mean)"
                           "(n't|'ll|'re|'ve|'s|'d|'m)?$"));
        for (int i = 0; i < l.words.size();) {
            QVariantMap w = l.words.at(i).toMap();
            const QString a = w.value(QStringLiteral("text")).toString().trimmed();
            const QRegularExpressionMatch gm = gluedIWord.match(a);
            if (!gm.hasMatch()) {
                ++i;
                continue;
            }
            const QString tail = gm.captured(1) + gm.captured(2);
            const QString lead = w.value(QStringLiteral("text")).toString();
            const QString before = lead.left(lead.indexOf(a));
            w.insert(QStringLiteral("text"), before + QStringLiteral("I "));
            QVariantMap rest = w;
            rest.insert(QStringLiteral("text"),
                        tail + (lead.endsWith(QLatin1Char(' '))
                                    ? QStringLiteral(" ") : QString()));
            l.words[i] = w;
            l.words.insert(i + 1, rest);
            i += 2;
        }
        // The join loops above can put back a word a provider had glued.
        // Run the split rules once more on the finished line.
        l.text = unglue(l.text);
        // A provider sometimes leaves a stray bracket at the start of a
        // line ("] Livin' with snakes"). It is not part of the lyric.
        l.text.replace(QRegularExpression(QStringLiteral("^\\s*[\\]\\[)]+\\s*")),
                       QString());
        for (QVariant &wv : l.words) {
            QVariantMap w = wv.toMap();
            w.insert(QStringLiteral("text"),
                     unglue(w.value(QStringLiteral("text")).toString()));
            wv = w;
        }
        for (int i = 0; i + 1 < l.words.size();) {
            QVariantMap wa = l.words.at(i).toMap();
            QVariantMap wb = l.words.at(i + 1).toMap();
            const QString a = wa.value(QStringLiteral("text")).toString();
            const QString b = wb.value(QStringLiteral("text")).toString();
            static const QRegularExpression wordContraction(
                QStringLiteral("^(n't|'ll|'re|'ve|'s|'d|'m)$"));
            const QString pair = a.trimmed() + QLatin1Char(' ') + b.trimmed();
            bool isCompound = false;
            for (auto it = compounds.cbegin(); it != compounds.cend(); ++it) {
                if (pair.compare(it.key(), Qt::CaseInsensitive) == 0) {
                    isCompound = true;
                    break;
                }
            }
            if (!isKnownGlue(a, b)
                && (wordContraction.match(b.trimmed()).hasMatch()
                    || b.trimmed() == QLatin1String("h's") || isCompound
                    || shouldJoinFragments(a, b, dict, dictPairs))) {
                wa.insert(QStringLiteral("text"),
                          a.trimmed() + b.trimmed()
                          + (b.endsWith(QLatin1Char(' '))
                                 ? QStringLiteral(" ") : QString()));
                wa.insert(QStringLiteral("e"), wb.value(QStringLiteral("e")));
                l.words[i] = wa;
                l.words.removeAt(i + 1);
                continue;
            }
            ++i;
        }
        // The line text and the word stamps can split the same words in
        // different places ("oth erdoor" vs "other door"). The word stamps
        // are the karaoke itself, so rebuild the visible text from them.
        // Only do it when no character is lost, to keep punctuation intact.
        if (!l.words.isEmpty()) {
            QString rebuilt;
            for (int i = 0; i < l.words.size(); ++i) {
                rebuilt += l.words.at(i).toMap()
                               .value(QStringLiteral("text")).toString().trimmed();
                if (i + 1 < l.words.size())
                    rebuilt += QLatin1Char(' ');
            }
            QString a = unglue(text);
            const QString b = unglue(rebuilt);
            a.remove(QLatin1Char(' '));
            if (!rebuilt.trimmed().isEmpty() && a == b)
                l.text = unglue(rebuilt).trimmed();
        }
    }
}

void Lyrics::publishFinal()
{
    if (m_published)
        return;
    m_published = true;
    for (LrcLine &l : m_lines) {
        if (isInstrumental(norm(l.text))) {
            l.instrumental = true;
            l.text = QStringLiteral("♪");
            l.words.clear();
            l.translation.clear();
        }
    }
    markNoteStretches(m_lines);
    joinSplitWords(m_lines, m_plain);
    // Splitting a glued word can leave slivers shorter than 20 ms. Fix them
    // before the view computes the sweep, or those words never light up.
    // This also stretches a phrase a provider compressed into a fraction
    // of a second, so the gap marker must be placed AFTER it.
    sanitizeWordStamps(m_lines);
    // Line-level lyrics do not go through prepareWordedLines(), so a long
    // instrumental break would leave the previous phrase lit until the
    // next one. Mark it here too.
    markLongGaps(m_lines);
    markChorus(m_lines);
    computeWordMeta(m_lines);
    collapseDuplicateLines(m_lines);
    // A merged duplicate can inherit the OTHER source's end: a four-word
    // phrase was left spanning 27 s, so its fill kept crawling after the
    // voice and the highlight jumped when the next line arrived. Recompute
    // the end from the winning word timings (or from the following line).
    for (int i = 0; i < m_lines.size(); ++i) {
        LrcLine &l = m_lines[i];
        if (l.instrumental || l.end <= l.time)
            continue;
        double end = 0.0;
        for (const QVariant &w : l.words) {
            const double e = w.toMap().value(QStringLiteral("e")).toDouble();
            if (e > end)
                end = e;
        }
        double next = m_duration > 0 ? m_duration : l.time + 8.0;
        if (i + 1 < m_lines.size() && m_lines.at(i + 1).time > l.time)
            next = m_lines.at(i + 1).time;
        // With word timings the voice is over at the last word: a provider
        // end 20 s later is wrong and made the highlight crawl after the
        // singing, then jump to the next line. Use the words as the truth.
        if (end > l.time) {
            // If the words end far before the stored end, the provider gave
            // the phrase the timing of another take: end it at the words.
            // The instrumental marker at 88 s is NOT another lyric: it must
            // not be used as an excuse to stretch this phrase to 88 s.
            if (l.end - end > 3.0)
                l.end = end + 0.15;
            else
                l.end = qMin(l.end, next);
        } else if (l.end > next) {
            l.end = qMin(l.time + 8.0, next);
        }
    }
    if (m_publishFailed)
        saveToDiskCache(/*found=*/false);
    else if (!m_lines.isEmpty())
        saveToDiskCache(/*found=*/true);
    const QString source = m_hasSynced
        ? (m_syncSource.isEmpty() ? QStringLiteral("?") : m_syncSource)
        : (m_publishFailed || m_plainSource.isEmpty()
               ? QStringLiteral("ninguna")
               : QStringLiteral("plana de ") + m_plainSource);
    const int count = m_hasSynced
        ? m_lines.size()
        : m_plain.split(QLatin1Char('\n'), Qt::SkipEmptyParts).size();
    qInfo().noquote()
        << QString("[lyrics] fuente: %1 | synced: %2 | lineas: %3 | pista=\"%4\"")
               .arg(source,
                    m_hasSynced ? QStringLiteral("sí") : QStringLiteral("no"),
                    QString::number(count),
                    m_trackKey);
    if (!m_prefetchOnly) {
        publishLines();
        startTranslate();
        emit changed();
    }
}

void Lyrics::fail(const QString &message)
{
    if (m_upgradable)
        return;   // the cache is already shown; a failed probe must not wipe it
    m_loading = false;
    m_hasLyrics = false;
    m_hasSynced = false;
    m_plain.clear();
    m_synced.clear();
    m_lines.clear();
    m_syncSource.clear();
    m_plainSource.clear();
    m_error = message;
    qInfo().noquote() << QString("[lyrics] sin letra: %1 (pista=\"%2\")")
                             .arg(message, m_trackKey);
    // Same format as in finish(): QA always expects the source line.
    qInfo().noquote() << QString("[lyrics] fuente: ninguna | synced: no | "
                                 "pista=\"%1\"").arg(m_trackKey);
    m_publishFailed = true;
    schedulePublish();
}

// The shell widget rebuilds the line from the word texts. Without a
// trailing space it glues them ("Someofthem..."). Keep the same shape for
// every provider: trimmed text, one space between words.
static QVariantList wordsForOutput(const QVariantList &words, double cap = 0.0)
{
    QVariantList out;
    for (int i = 0; i < words.size(); ++i) {
        QVariantMap w = words.at(i).toMap();
        // A provider may place the last word past the line end when the
        // track duration cuts the line short. Keep the word inside the
        // line so the karaoke fill cannot outlive its own row.
        if (cap > 0.0) {
            const double e = w.value(QStringLiteral("e")).toDouble();
            if (e > cap)
                w.insert(QStringLiteral("e"), cap);
        }
        QString text = w.value(QStringLiteral("text")).toString().trimmed();
        if (i + 1 < words.size())
            text += QLatin1Char(' ');
        w.insert(QStringLiteral("text"), text);
        out.append(w);
    }
    return out;
}

QString Lyrics::lyricsText() const
{
    QStringList out;
    for (const LrcLine &l : m_lines) {
        if (l.instrumental)
            continue;
        const QString t = l.text.trimmed();
        if (!t.isEmpty() && t != QStringLiteral("♪"))
            out.append(t);
    }
    return out.join(QLatin1Char('\n'));
}

QString Lyrics::translatedText() const
{
    QStringList out;
    for (const LrcLine &l : m_lines) {
        if (l.instrumental)
            continue;
        const QString text = l.text.trimmed();
        if (text.isEmpty() || text == QStringLiteral("♪"))
            continue;
        out.append(text);
        const QString tr = l.translation.trimmed();
        if (!tr.isEmpty())
            out.append(tr);
    }
    return out.join(QLatin1Char('\n'));
}

static QString lrcStamp(double secs, bool word)
{
    const int cs = qMax(0, qRound(secs * 100.0));
    const int mm = cs / 6000;
    const int ss = (cs / 100) % 60;
    const int cc = cs % 100;
    const QString body = QStringLiteral("%1:%2.%3")
        .arg(mm, 2, 10, QLatin1Char('0'))
        .arg(ss, 2, 10, QLatin1Char('0'))
        .arg(cc, 2, 10, QLatin1Char('0'));
    return word ? (QLatin1Char('<') + body + QLatin1Char('>'))
                : (QLatin1Char('[') + body + QLatin1Char(']'));
}

QString Lyrics::toLrc() const
{
    QStringList out;
    out.append(QStringLiteral("[ar:%1]").arg(m_artist));
    out.append(QStringLiteral("[ti:%1]").arg(m_title));
    out.append(QStringLiteral("[length:%1]")
                   .arg(QString::number(m_duration, 'f', 0)));
    for (const LrcLine &l : m_lines) {
        const QString text = l.instrumental ? QStringLiteral("♪") : l.text;
        // Plain LRC: portable, readable by any player. Word stamps are
        // kept out on purpose -- a re-import must not duplicate the line
        // start or invent stamps for a source that had none.
        out.append(lrcStamp(l.time, false) + text);
    }
    return out.join(QLatin1Char('\n')) + QLatin1Char('\n');
}

bool Lyrics::exportLyrics(const QString &path) const
{
    if (path.isEmpty() || m_lines.isEmpty())
        return false;
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate))
        return false;
    return f.write(toLrc().toUtf8()) > 0;
}

bool Lyrics::importLrc(const QString &path)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return false;
    const QString lrc = QString::fromUtf8(f.readAll());
    f.close();
    // Reject a random file: a real LRC has at least one [mm:ss.xx] stamp.
    static const QRegularExpression stamp(QStringLiteral("\\[\\d{1,3}:\\d{1,2}[.:]\\d{1,3}\\]"));
    if (!stamp.match(lrc).hasMatch())
        return false;
    // adoptSynced() keeps an already-worded track on screen, so a manual
    // import would report success while showing the old lyrics. Parse and
    // replace directly: an imported file is an explicit user choice.
    QVector<LrcLine> parsed = parseLrc(lrc, /*filterCredits=*/true);
    if (parsed.size() < 1)
        return false;
    m_lines = std::move(parsed);
    m_refLines = m_lines;
    m_candidates.clear();
    m_worded = false;
    m_hasSynced = true;
    m_hasLyrics = true;
    m_syncSource = QStringLiteral("lrc");
    m_loading = false;
    markNoteStretches(m_lines);
    markChorus(m_lines);
    computeWordMeta(m_lines);
    publishLines();
    if (!m_lines.isEmpty())
        saveToDiskCache(/*found=*/true);
    emit changed();
    return true;
}

QVariantList Lyrics::lines() const
{
    QVariantList out;
    out.reserve(m_lines.size());
    for (int i = 0; i < m_lines.size(); ++i) {
        const LrcLine &l = m_lines.at(i);
        QVariantMap m;
        m.insert(QStringLiteral("time"), l.time);
        // The end of the line: the phrase is not sung past its own
        // length. With word timings it is the end of the last word, so
        // an instrumental stretch in the middle does not make the
        // previous phrase longer.
        {
            double end = l.end;
            if (!(end > l.time) && !l.words.isEmpty()) {
                const QVariantMap last = l.words.last().toMap();
                end = last.value(QStringLiteral("e")).toDouble();
            }
            if (!(end > l.time)) {
                end = l.time + 4.0;
                for (int j = i + 1; j < m_lines.size(); ++j) {
                    if (m_lines.at(j).time > l.time) {
                        end = m_lines.at(j).time;
                        break;
                    }
                }
            }
            // The voice is over at the last timed word. A provider's end far
            // past that belongs to another take: using it here made the fill
            // crawl for 20 s after singing and then jump to the next line.
            if (!l.words.isEmpty()) {
                double lastWord = 0.0;
                for (const QVariant &w : l.words) {
                    const double e = w.toMap().value(QStringLiteral("e")).toDouble();
                    if (e > lastWord)
                        lastWord = e;
                }
                if (lastWord > l.time && end - lastWord > 3.0)
                    end = lastWord + 0.15;
            }
            if (m_duration > 0.0 && end > m_duration)
                end = m_duration;
            m.insert(QStringLiteral("end"), end);
        }
        m.insert(QStringLiteral("text"), l.text);
        if (l.secondary)
            m.insert(QStringLiteral("secondary"), true);
        if (l.chorus)
            m.insert(QStringLiteral("chorus"), true);
        if (!l.translation.isEmpty())
            m.insert(QStringLiteral("tr"), l.translation);
        if (!l.words.isEmpty())
            m.insert(QStringLiteral("words"),
                     wordsForOutput(l.words, m.value(QStringLiteral("end")).toDouble()));
        if (l.instrumental)
            m.insert(QStringLiteral("instrumental"), true);
        out.append(m);
    }
    return out;
}

// ---- LRC ------------------------------------------------------------------

// Converts the LRC into a sorted vector of {seconds, text}. It accepts
// several timestamps per line ("[00:12.00][01:20.00]chorus"), takes both
// the dot and the colon as the decimal separator and drops the lines
// without a time (metadata like [ar:...]) and, optionally, the credits.
// Reads the small YAML subset LRCLIB publishes in `lyricsfile`. A word-synced
// record has `lines:` with `- text:`, `start_ms:` and a nested `words:` list.
// Plain-only records have an empty `lines: []`, which simply yields nothing.
QVector<Lyrics::LrcLine> Lyrics::parseLyricsfile(const QString &yaml)
{
    QVector<LrcLine> out;
    const QStringList rows = yaml.split(QLatin1Char('\n'));
    enum Section { None, Lines, Words } section = None;
    LrcLine line;
    bool haveLine = false;
    QVariantList words;
    auto scalar = [](const QString &s) {
        int c = s.indexOf(QLatin1Char(':'));
        if (c < 0)
            return QString();
        QString v = s.mid(c + 1).trimmed();
        if (v.size() >= 2 && ((v.startsWith(QLatin1Char('"')) && v.endsWith(QLatin1Char('"')))
                             || (v.startsWith(QLatin1Char('\'')) && v.endsWith(QLatin1Char('\''))))) {
            v = v.mid(1, v.size() - 2);
            // YAML escapes an apostrophe inside single quotes by doubling it.
            v.replace(QStringLiteral("''"), QStringLiteral("'"));
        }
        return v;
    };
    auto finish = [&]() {
        if (!haveLine)
            return;
        if (!words.isEmpty()) {
            // LRCLIB word lists send only start_ms. The end of a word is
            // the start of the next one; the last one ends with the phrase.
            for (int i = 0; i < words.size(); ++i) {
                QVariantMap w = words.at(i).toMap();
                if (!(w.value(QStringLiteral("e")).toDouble() > 0))
                    w.insert(QStringLiteral("e"),
                             i + 1 < words.size()
                                 ? words.at(i + 1).toMap().value(QStringLiteral("t")).toDouble()
                                 : line.end);
                words[i] = w;
            }
            line.words = words;
        }
        out.append(line);
        line = LrcLine();
        haveLine = false;
        words.clear();
    };
    for (const QString &raw : rows) {
        const QString s = raw.trimmed();
        if (s.isEmpty() || s.startsWith(QLatin1Char('#')))
            continue;
        const int indent = raw.size() - raw.trimmed().size();
        if (s == QLatin1String("lines:") || s == QLatin1String("lines: []")) {
            finish();
            section = (s == QLatin1String("lines:")) ? Lines : None;
            continue;
        }
        if (indent <= 2 && s.startsWith(QLatin1String("metadata:")))
            section = None;
        if (indent <= 2 && (s.startsWith(QLatin1String("plain:"))
                            || s.startsWith(QLatin1String("version:"))))
            section = None;
        if (s == QLatin1String("words:")) { section = Words; continue; }
        if (section == None)
            continue;
        if (section == Lines) {
            if (indent <= 2 && s.startsWith(QLatin1String("- text:"))) {
                finish();
                haveLine = true;
                line.text = scalar(s.mid(2));
                continue;
            }
            if (!haveLine)
                continue;
            if (s.startsWith(QLatin1String("start_ms:")))
                line.time = scalar(s).toDouble() / 1000.0;
            else if (s.startsWith(QLatin1String("end_ms:")))
                line.end = scalar(s).toDouble() / 1000.0;
        } else if (section == Words) {
            // A top-level "- text:" starts the next line, not a word.
            if (indent == 0 && s.startsWith(QLatin1String("- text:"))) {
                finish();
                section = Lines;
                haveLine = true;
                line.text = scalar(s.mid(2));
                continue;
            }
            if (s.startsWith(QLatin1String("- text:"))) {
                QVariantMap w;
                w.insert(QStringLiteral("text"), scalar(s.mid(2)));
                w.insert(QStringLiteral("t"), 0.0);
                w.insert(QStringLiteral("e"), 0.0);
                words.append(w);
                continue;
            }
            if (words.isEmpty())
                continue;
            QVariantMap w = words.last().toMap();
            if (s.startsWith(QLatin1String("start_ms:")))
                w.insert(QStringLiteral("t"), scalar(s).toDouble() / 1000.0);
            else if (s.startsWith(QLatin1String("end_ms:")))
                w.insert(QStringLiteral("e"), scalar(s).toDouble() / 1000.0);
            else
                continue;
            words[words.size() - 1] = w;
        }
    }
    finish();
    for (LrcLine &l : out)
        if (!(l.end > l.time) && !l.words.isEmpty())
            l.end = l.words.last().toMap().value(QStringLiteral("e")).toDouble();
    return out;
}

QVector<Lyrics::LrcLine> Lyrics::parseLrc(const QString &text, bool filterCredits)
{
    static const QRegularExpression re(
        QStringLiteral("\\[(\\d{1,3}):(\\d{1,2}(?:[.:]\\d{1,3})?)\\]"));

    QVector<LrcLine> out;
    const QStringList raw = text.split(QLatin1Char('\n'));
    for (const QString &line : raw) {
        auto it = re.globalMatch(line);
        const int first = out.size();
        int lastEnd = -1;
        while (it.hasNext()) {
            const QRegularExpressionMatch m = it.next();
            const double ts = m.captured(1).toInt() * 60.0
                              + m.captured(2).replace(QLatin1Char(':'),
                                                      QLatin1Char('.')).toDouble();
            lastEnd = m.capturedEnd(0);
            out.append(LrcLine{ts, QString()});
        }
        if (lastEnd < 0)
            continue;   // no timestamp: metadata or empty line
        // The text is what follows the last timestamp of the line.
        const QString body = line.mid(lastEnd).trimmed();
        if (body.isEmpty() || (filterCredits && looksLikeCredit(body))) {
            // A timed line with no text is not a lyric: it marks the
            // instant the voice stops (the instrumental stretches are
            // written like that in many LRCs). It is kept as the end of
            // the phrase that comes before it, so the words of that phrase
            // are not stretched until the next lyric line.
            if (body.isEmpty() && first > 0 && first < out.size()) {
                LrcLine &prev = out[first - 1];
                if (!(prev.end > prev.time))
                    prev.end = out.at(first).time;
            }
            out.resize(first);
            continue;
        }
        for (int i = first; i < out.size(); ++i)
            out[i].text = body;
    }

    std::sort(out.begin(), out.end(),
              [](const LrcLine &a, const LrcLine &b) { return a.time < b.time; });
    return out;
}

// "Enriched" LRC: besides the line timing it has the timing of every
// word between angle brackets: [00:12.34]<00:12.34>Hello
// <00:12.80>world. That is what NetEase calls "klyric" and what allows
// the word level karaoke.
QVector<Lyrics::LrcLine> Lyrics::parseLrcWords(const QString &text)
{
    static const QRegularExpression lineRe(
        QStringLiteral("\\[(\\d{1,3}):(\\d{1,2}(?:[.:]\\d{1,3})?)\\]"));
    static const QRegularExpression wordRe(
        QStringLiteral("<(\\d{1,3}):(\\d{1,2}(?:[.:]\\d{1,3})?)>"));

    QVector<LrcLine> out;
    const QStringList raw = text.split(QLatin1Char('\n'));
    for (const QString &rawLine : raw) {
        const QRegularExpressionMatch lm = lineRe.match(rawLine);
        if (!lm.hasMatch())
            continue;
        const double lineTime = lm.captured(1).toInt() * 60.0
                              + lm.captured(2).replace(QLatin1Char(':'),
                                                      QLatin1Char('.')).toDouble();
        // Text and word marks: it is cut by the marks.
        const QString body = rawLine.mid(lm.capturedEnd(0));
        LrcLine line;
        line.time = lineTime;
        double prev = lineTime;
        int pos = 0;
        QRegularExpressionMatchIterator it = wordRe.globalMatch(body);
        while (it.hasNext()) {
            const QRegularExpressionMatch m = it.next();
            const double t = m.captured(1).toInt() * 60.0
                           + m.captured(2).replace(QLatin1Char(':'),
                                                   QLatin1Char('.')).toDouble();
            // The word's text goes until the next mark (or the end).
            const int start = m.capturedEnd(0);
            int end = body.size();
            const QRegularExpressionMatch nx = wordRe.match(body, start);
            if (nx.hasMatch())
                end = nx.capturedStart(0);
            const QString rawWord = body.mid(start, end - start);
            if (isMaskedToken(rawWord))
                continue;
            const QString w = stripMask(rawWord);
            if (!w.isEmpty()) {
                QVariantMap wm;
                wm.insert(QStringLiteral("t"), t);
                wm.insert(QStringLiteral("e"), qMax(t + 0.05, prev > t ? prev : t + 0.05));
                wm.insert(QStringLiteral("text"), w);
                line.words.append(wm);
                prev = t;
            }
            pos = end;
        }
        // The line's text: everything without the marks.
        QString plain = body;
        plain.remove(wordRe);
        plain = stripMaskedTokens(plain.simplified());
        if (plain.isEmpty() && !line.words.isEmpty()) {
            QStringList parts;
            for (const QVariant &wv : line.words)
                parts << wv.toMap().value(QStringLiteral("text")).toString();
            plain = parts.join(QLatin1Char(' '));
        }
        if (plain.isEmpty())
            continue;
        line.text = plain;
        // The format itself is a worded lyric: every line is sung.
        line.sung = true;
        if (line.words.size() < 2)
            line.words.clear();
        out.append(line);
    }
    std::sort(out.begin(), out.end(),
              [](const LrcLine &a, const LrcLine &b) { return a.time < b.time; });
    return out;
}

bool Lyrics::hasWordTimings() const
{
    for (const LrcLine &l : m_lines) {
        if (l.words.size() > 1)
            return true;
    }
    return false;
}

// Detects the credit lines that NetEase (and some other source) mixes in
// with the lyrics: "作词 : ..." / "Written by ...". They are not shown.
bool Lyrics::looksLikeCredit(const QString &line)
{
    static const QRegularExpression cjk(
        QStringLiteral("(作词|作曲|編曲|编曲|監制|监制|制作人|出品人|发行|录音|混音"
                       "|母带|和声|和聲|弦乐|弦樂|配唱|统筹|統籌|编写|编写|题字"
                       "|封面|特别鸣谢|特別鳴謝|词曲|歌曲)"));
    if (cjk.match(line).hasMatch())
        return true;

    static const QRegularExpression en(
        QStringLiteral("^\\s*(?:written|produced|composed|arranged|recorded"
                       "|mixed|mastered|directed)\\s+(?:by|:)"),
        QRegularExpression::CaseInsensitiveOption);
    return en.match(line).hasMatch();
}

int Lyrics::lineIndexAt(double seconds) const
{
    if (m_lines.isEmpty() || seconds < 0)
        return -1;
    // Last line whose time is <= seconds (binary search).
    int lo = 0;
    int hi = m_lines.size() - 1;
    int found = -1;
    while (lo <= hi) {
        const int mid = (lo + hi) / 2;
        if (m_lines.at(mid).time <= seconds) {
            found = mid;
            lo = mid + 1;
        } else {
            hi = mid - 1;
        }
    }
    return found;
}

int Lyrics::activeLineIndex() const
{
    if (m_engine && m_hasSynced)
        return lineIndexAt(m_engine->position() + m_offset);
    return -1;
}

bool Lyrics::replaceLineText(int index, const QString &text)
{
    if (index < 0 || index >= m_lines.size())
        return false;
    const QString clean = text.trimmed();
    if (clean.isEmpty())
        return false;

    LrcLine &line = m_lines[index];
    if (line.text == clean)
        return true;

    // Editing a marker (♪) must not turn an instrumental stretch into a
    // sung line: keep the flag and skip the karaoke stamps for it.
    const bool wasInstrumental = line.instrumental;
    line.text = clean;
    if (wasInstrumental) {
        line.words.clear();
        markChorus(m_lines);
        publishLines();
        emit changed();
        return true;
    }
    // The word stamps belong to the old text. Throw them away and spread
    // the line's [time, end] over the words of the new text. A one-line
    // vector would have no neighbour to take the end from, so pass the real
    // line context to distributeWordTimes().
    line.words.clear();
    line.end = 0.0;
    QVector<LrcLine> ctx;
    for (int i = qMax(0, index - 1); i < m_lines.size() && i <= index + 1; ++i)
        ctx.append(m_lines[i]);
    // ctx holds at most three consecutive lines; the edited one is at the
    // index matching its position in m_lines.
    int local = index - qMax(0, index - 1);
    if (local >= 0 && local < ctx.size())
        distributeWordTimes(ctx);
    m_lines[index].words = ctx.at(local).words;
    m_lines[index].end = ctx.at(local).end;
    computeWordMeta(m_lines);

    // Keep the clean reference text in step so the disk cache is not thrown
    // away on the next load: plainMatchesLines() checks it.
    QStringList plainLines = m_plain.split(QLatin1Char('\n'), Qt::KeepEmptyParts);
    if (plainLines.size() == m_lines.size())
        plainLines[index] = clean;
    m_plain = plainLines.join(QLatin1Char('\n'));
    m_synced = toLrc();

    saveToDiskCache(true);
    publishLines();
    emit changed();
    return true;
}

bool Lyrics::clearCacheFor(const QString &artist, const QString &title)
{
    const bool removed = QFile::remove(lyricCachePath(artist, title));
    ++m_gen;              // any answer still in flight is now stale
    m_loading = false;    // so a fresh fetch is not ignored as "already loading"
    m_hasLyrics = false;
    m_hasSynced = false;
    m_plain.clear();
    m_lines.clear();
    publishLines();   // publish the empty state at once
    emit changed();
    return removed;
}

void Lyrics::clear()
{
    if (m_publishTimer)
        m_publishTimer->stop();
    m_published = false;
    ++m_gen;              // it invalidates any answer still in flight
    m_upgradable = false;
    m_trackKey.clear();
    m_artist.clear();
    m_title.clear();
    m_duration = 0;
    m_ytmIds.clear();
    m_ytmIdx = 0;
    m_ytmBrowseId.clear();
    m_loading = false;
    m_hasLyrics = false;
    m_hasSynced = false;
    m_plain.clear();
    m_synced.clear();
    m_cacheLines.clear();
    m_cacheSource.clear();
    m_error.clear();
    m_syncSource.clear();
    m_plainSource.clear();
    m_lines.clear();
    removePublished();
    emit changed();
}

// ---- state published for the desktop (inir widgets) ---------------------
// See the note in lyrics.h. The files live in ~/.local/state/lotus-tune/
// and the shell (inir's LyricsService) reads them with FileView: that is
// why the format of `lines` is THE SAME one lyrics.py produces
// ({t,e,text,w,instrumental}), so the widget cannot tell the app's own
// lyrics from the ones inherited from it.

namespace {

QString stateDir()
{
    return AppPaths::stateDir();
}

bool writeJsonFile(const QString &path, const QJsonObject &obj)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    // ATOMIC write (temp file + rename): the desktop widgets read these
    // files as soon as they change and must never see half a JSON.
    QSaveFile f(path);
    if (!f.open(QIODevice::WriteOnly))
        return false;
    f.write(QJsonDocument(obj).toJson(QJsonDocument::Compact));
    return f.commit();
}

} // namespace

void Lyrics::setEngine(Player *player)
{
    m_engine = player;
    if (!player)
        return;
    if (!m_runtimeBeat) {
        m_runtimeBeat = new QTimer(this);
        // The widget reads the position from the published file; twice a
        // second was enough and cost two JSON writes per second while the
        // phone was playing (CPU and, with it, battery).
        m_runtimeBeat->setInterval(2000);
        m_runtimeBeat->setTimerType(Qt::CoarseTimer);
        connect(m_runtimeBeat, &QTimer::timeout, this, [this]() {
            publishRuntime();
            if (m_engine && m_engine->playing())
                m_runtimeBeat->start();   // the beat only while it sounds
        });
    }
    // Play/pause/state change: it is written right away (when paused there
    // is no beat, and the widget must know the clock is frozen here).
    connect(player, &Player::stateChanged, this, [this]() {
        if (m_engine && m_engine->playing()) {
            if (m_runtimeBeat && !m_runtimeBeat->isActive())
                m_runtimeBeat->start();
        } else if (m_runtimeBeat) {
            m_runtimeBeat->stop();
        }
        publishRuntime();
    });
    // Search with the pause on: positionChanged does not fire again until
    // resuming, so the seek is published apart.
    connect(player, &Player::seeked, this, [this]() { publishRuntime(); });
}

void Lyrics::setOffset(double v)
{
    // The same range as the view: a video may have a much longer intro
    // than the album (and the other way round).
    const double x = qBound(-180.0, v, 180.0);
    if (qAbs(x - m_offset) < 1e-9)
        return;
    m_offset = x;
    publishRuntime();
    emit changed();
}

void Lyrics::setKaraoke(bool on)
{
    if (m_karaoke == on)
        return;
    m_karaoke = on;
    publishLines();
    emit changed();
}

void Lyrics::setPublishedMeta(const QString &title, const QString &artist,
                             const QString &videoId)
{
    m_publishedTitle = title;
    m_publishedArtist = artist;
    m_publishedVideoId = videoId;
}

void Lyrics::setPublishedArt(const QString &url)
{
    if (m_publishedArt == url)
        return;
    m_publishedArt = url;
    // The cover can arrive after the lyrics were published (the metadata
    // update follows the fetch). Rewriting the "loading" state here would
    // hide lines that are already on screen, so keep them.
    if (m_hasSynced || !m_plain.isEmpty())
        publishLines();
    else
        publishTrack();
}

// New track (or a fetch() retry): the widget knows right away what is
// playing and that the lyrics are on the way, so it does not ask twice
// for the same thing.
void Lyrics::publishTrack()
{
    if (m_prefetchOnly)
        return;
    if (m_trackKey.isEmpty()) {
        removePublished();
        return;
    }
    QJsonObject obj;
    obj.insert(QStringLiteral("v"), 1);
    obj.insert(QStringLiteral("app"), QStringLiteral("lotus-tune"));
    obj.insert(QStringLiteral("trackKey"), m_trackKey);
    obj.insert(QStringLiteral("title"), m_title);
    obj.insert(QStringLiteral("artist"), m_artist);
    obj.insert(QStringLiteral("videoId"), m_videoId);
    obj.insert(QStringLiteral("art"), m_publishedArt);
    obj.insert(QStringLiteral("duration"), m_duration);
    obj.insert(QStringLiteral("karaoke"), m_karaoke);
    obj.insert(QStringLiteral("offset"), m_offset);
    obj.insert(QStringLiteral("status"), QStringLiteral("loading"));
    obj.insert(QStringLiteral("ts"), QDateTime::currentMSecsSinceEpoch());
    writeJsonFile(stateDir() + QStringLiteral("/lyrics.json"), obj);
    publishRuntime();
}

// Lyrics resolved (or dropped): the full lines are dumped with their
// words. The `e` of each line is the start of the next one (the lyrics.py
// contract), with a reasonable cap so no huge durations are announced.
void Lyrics::publishLines()
{
    if (m_prefetchOnly)
        return;
    if (m_trackKey.isEmpty())
        return;
    // The widget waits for the lyrics of a finished track; if the search
    // is still running (there was a publishTrack after), old lines are
    // not released into a file that already describes another track.
    QJsonArray lines;
    if (m_hasSynced) {
        for (int i = 0; i < m_lines.size(); ++i) {
            const LrcLine &l = m_lines.at(i);
            QJsonObject lo;
            lo.insert(QStringLiteral("t"), l.time);
            // Use the real end of the phrase (the end of its last word).
            // Deriving it from the NEXT line made a phrase span the whole
            // instrumental gap after it: its fill kept crawling and the
            // highlight jumped when the next line finally started.
            double e = l.end;
            if (!(e > l.time))
                e = (i + 1 < m_lines.size()) ? m_lines.at(i + 1).time
                                             : l.time + 12.0;
            e = qMin(e, l.time + 45.0);
            // A wrong duration (a video reporting 90 s for a 290 s song)
            // clipped every phrase to that second and left the instrumental
            // dots frozen. Only trust the cap when it covers the last line.
            const double lastLine = m_lines.isEmpty() ? 0.0 : m_lines.last().time;
            if (m_duration > 0.0 && e > m_duration && m_duration >= lastLine)
                e = m_duration;   // nothing lasts past the end of the track
            lo.insert(QStringLiteral("e"), e);
            lo.insert(QStringLiteral("text"), l.text);
            if (l.chorus)
                lo.insert(QStringLiteral("chorus"), true);
            if (!l.translation.isEmpty())
                lo.insert(QStringLiteral("tr"), l.translation);
            if (l.secondary)
                lo.insert(QStringLiteral("voice"), QStringLiteral("counter"));
            if (!l.words.isEmpty()) {
                // LrcLine::words are QVariantMap {t,e,text}: they pass as
                // they are to the widget's contract, but as real JSON.
                QJsonArray ws;
                for (const QVariant &wv : wordsForOutput(l.words))
                    ws.append(QJsonValue::fromVariant(wv));
                lo.insert(QStringLiteral("w"), ws);
            }
            if (l.instrumental) {
                lo.insert(QStringLiteral("instrumental"), true);
                if (!lo.contains(QStringLiteral("w"))) {
                    // A provider marker without word stamps leaves the dots
                    // full for the whole stretch. Give them an even sweep
                    // over the real duration of the marker.
                    QJsonArray ws;
                    const double step = (e - l.time) / 3.0;
                    for (int k = 0; k < 3; ++k) {
                        QJsonObject wo;
                        wo.insert(QStringLiteral("t"), l.time + k * step);
                        wo.insert(QStringLiteral("e"), l.time + (k + 1) * step);
                        wo.insert(QStringLiteral("text"), QStringLiteral("♪"));
                        ws.append(wo);
                    }
                    lo.insert(QStringLiteral("w"), ws);
                }
            }
            lines.append(lo);
        }
    }
    QJsonObject obj;
    obj.insert(QStringLiteral("v"), 1);
    obj.insert(QStringLiteral("app"), QStringLiteral("lotus-tune"));
    obj.insert(QStringLiteral("trackKey"), m_trackKey);
    obj.insert(QStringLiteral("title"), m_title);
    obj.insert(QStringLiteral("artist"), m_artist);
    obj.insert(QStringLiteral("videoId"), m_videoId);
    obj.insert(QStringLiteral("art"), m_publishedArt);
    obj.insert(QStringLiteral("duration"), m_duration);
    obj.insert(QStringLiteral("karaoke"), m_karaoke);
    obj.insert(QStringLiteral("offset"), m_offset);
    obj.insert(QStringLiteral("status"),
               m_hasSynced ? QStringLiteral("ok") : QStringLiteral("none"));
    // Plain lyrics: the app shows their first two lines and the mobile
    // widget does the same with this same text.
    if (!m_plain.isEmpty())
        obj.insert(QStringLiteral("plain"), m_plain);
    obj.insert(QStringLiteral("lines"), lines);
    if (m_hasSynced && m_worded && m_refLines.size() >= 2) {
        const WordCheck check = checkWords(m_lines, m_refLines, m_offset);
        if (check.usable) {
            QJsonObject co;
            co.insert(QStringLiteral("words"), check.words);
            co.insert(QStringLiteral("matched"), check.matched);
            co.insert(QStringLiteral("medianDelta"), check.medianDelta);
            co.insert(QStringLiteral("maxDelta"), check.maxDelta);
            co.insert(QStringLiteral("within200"), check.within200);
            co.insert(QStringLiteral("within350"), check.within350);
            obj.insert(QStringLiteral("wordCheck"), co);
        }
    }
    obj.insert(QStringLiteral("ts"), QDateTime::currentMSecsSinceEpoch());
    writeJsonFile(stateDir() + QStringLiteral("/lyrics.json"), obj);
    publishRuntime();
}

// Engine position/state: a small file so the widget can read it without
// cost. The position is the raw one from the engine; the adjustment
// (`offset`) travels apart and the widget adds it, just like the app.
void Lyrics::publishRuntime()
{
    if (m_trackKey.isEmpty())
        return;
    double pos = 0.0;
    bool playing = false;
    if (m_engine) {
        pos = m_engine->position();
        playing = m_engine->playing();
    }
    QJsonObject obj;
    obj.insert(QStringLiteral("v"), 1);
    obj.insert(QStringLiteral("trackKey"), m_trackKey);
    obj.insert(QStringLiteral("title"), m_title);
    obj.insert(QStringLiteral("artist"), m_artist);
    obj.insert(QStringLiteral("videoId"), m_videoId);
    obj.insert(QStringLiteral("art"), m_publishedArt);
    obj.insert(QStringLiteral("pos"), pos);
    obj.insert(QStringLiteral("playing"), playing);
    obj.insert(QStringLiteral("offset"), m_offset);
    obj.insert(QStringLiteral("karaoke"), m_karaoke);
    obj.insert(QStringLiteral("ts"), QDateTime::currentMSecsSinceEpoch());
    writeJsonFile(stateDir() + QStringLiteral("/lyrics-runtime.json"), obj);
}

void Lyrics::removePublished()
{
    // Instead of deleting the published files, they are overwritten
    // empty. A FileView in the shell does not always notice the `remove`
    // and the widget kept painting the previous track's lyrics - the
    // eternal "Creep" of the widget.
    QJsonObject obj;
    obj.insert(QStringLiteral("v"), 1);
    obj.insert(QStringLiteral("app"), QStringLiteral("lotus-tune"));
    obj.insert(QStringLiteral("trackKey"), QString());
    obj.insert(QStringLiteral("title"), QString());
    obj.insert(QStringLiteral("artist"), QString());
    obj.insert(QStringLiteral("videoId"), QString());
    obj.insert(QStringLiteral("art"), QString());
    obj.insert(QStringLiteral("status"), QStringLiteral("none"));
    obj.insert(QStringLiteral("lines"), QJsonArray());
    obj.insert(QStringLiteral("ts"), QDateTime::currentMSecsSinceEpoch());
    writeJsonFile(stateDir() + QStringLiteral("/lyrics.json"), obj);

    QJsonObject rt;
    rt.insert(QStringLiteral("v"), 1);
    rt.insert(QStringLiteral("trackKey"), QString());
    rt.insert(QStringLiteral("title"), QString());
    rt.insert(QStringLiteral("artist"), QString());
    rt.insert(QStringLiteral("videoId"), QString());
    rt.insert(QStringLiteral("art"), QString());
    rt.insert(QStringLiteral("pos"), 0.0);
    rt.insert(QStringLiteral("playing"), false);
    rt.insert(QStringLiteral("ts"), QDateTime::currentMSecsSinceEpoch());
    writeJsonFile(stateDir() + QStringLiteral("/lyrics-runtime.json"), rt);
}


// ---------------------------------------------------------------------------
// Musixmatch: word level timings (the "richsync" of the macro call).
//
// It is the same catalogue YouTube Music uses for its lyrics, but the
// answer carries the timing of every word, so the karaoke is real. The
// token is asked only once every ten minutes and it is kept on disk, so
// neither the app nor the API are hammered.
// ---------------------------------------------------------------------------
static QString mxmTokenPath()
{
    return AppPaths::cacheDir() + QStringLiteral("/mxm_token.json");
}

// The titles that come from YouTube Music carry the uploader and the
// marketing noise ("xi - Topic - Freedom Dive", "Savior (Official Music
// Video)"). Musixmatch knows the song without them.
// Helpers used by the title/artist cleaning (defined below).
static QString spaceCamel(const QString &s);
static QString normMatch(const QString &s);

QString Lyrics::cleanTrackTitle(const QString &in, const QString &artist)
{
    QString t = in;
    // Some catalogues put the artist in front of the title ("Rise Against -
    // Savior"): the search needs the title alone.
    if (!artist.isEmpty()) {
        // The prefix can be repeated ("Rise Against - Rise Against -
        // Savior") and the artist is written in any way (with or without
        // spaces), so it is removed until there is none left.
        for (int guard = 0; guard < 3; ++guard) {
            const QString raw = artist.simplified();
            bool cut = false;
            for (const QString &a : {raw, spaceCamel(raw)}) {
                const QString an = normMatch(a);
                const QString tn = normMatch(t);
                if (an.isEmpty() || !tn.startsWith(an + QLatin1Char(' ')))
                    continue;
                const int pos = t.indexOf(QLatin1Char('-'), a.size());
                if (pos > 0) {
                    t = t.mid(pos + 1).trimmed();
                    cut = true;
                    break;
                }
            }
            if (!cut)
                break;
        }
    }
    const QStringList junk = {
        QStringLiteral("official music video"), QStringLiteral("official video"),
        QStringLiteral("official audio"), QStringLiteral("official lyric video"),
        QStringLiteral("official lyrics"), QStringLiteral("lyric video"),
        QStringLiteral("lyrics"), QStringLiteral("audio"), QStringLiteral("video"),
        QStringLiteral("music video"), QStringLiteral("mv"), QStringLiteral("hd"),
        QStringLiteral("hq"), QStringLiteral("4k"), QStringLiteral("remastered"),
        QStringLiteral("topic")
    };
    // Only the marketing noise is removed: a real suffix ("(Nowhere
    // Sessions)", "(Live)") is kept, because it tells the songs apart and
    // the match is checked against it later.
    t.remove(QRegularExpression(QStringLiteral("\\s*-\\s*Topic\\s*$"),
                                QRegularExpression::CaseInsensitiveOption));
    for (const QString &j : junk) {
        const QRegularExpression re(
            QStringLiteral("\\s*\\(?\\b%1\\b\\)?\\s*").arg(j),
            QRegularExpression::CaseInsensitiveOption);
        t.remove(re);
    }
    t.remove(QRegularExpression(QStringLiteral("\\s*\\[[^\\]]*\\]")));
    // Only a trailing parenthetical is marketing noise. A leading one can
    // be part of the name: cleanTrackTitle("(D)eath") must stay "(D)eath",
    // not become "eath", or the source that has the real title is rejected.
    t.remove(QRegularExpression(QStringLiteral("\\s*\\([^)]*\\)\\s*$")));
    t = t.simplified();
    return t;
}

// Normalises a title or an artist to compare two of them: lower case,
// without accents and with single spaces. The parentheses are kept.
static QString normMatch(const QString &s)
{
    QString t = s.toLower().normalized(QString::NormalizationForm_D);
    // The comment promised "without accents" but toLower() alone left them:
    // "Thick And Thin" vs "Thick and Thín" did not match and Musixmatch's
    // word-level karaoke was discarded as "another song".
    t.remove(QRegularExpression(QStringLiteral("\\p{Mn}")));
    t.remove(QRegularExpression(QStringLiteral("[^\\p{L}\\p{N}()'\\- ]")));
    return t.simplified();
}

// "RiseAgainst" -> "Rise Against": some catalogues drop the spaces of
// the artist, and with them the search matches another version of the
// song.
static QString spaceCamel(const QString &s)
{
    QString out;
    for (int i = 0; i < s.size(); ++i) {
        const QChar c = s.at(i);
        if (i > 0 && c.isUpper() && !s.at(i - 1).isUpper()
            && (i + 1 >= s.size() || !s.at(i + 1).isUpper())) {
            out += QLatin1Char(' ');
        }
        out += c;
    }
    return out;
}

static QString cleanTrackArtist(const QString &in)
{
    QString a = in;
    a.remove(QRegularExpression(QStringLiteral("\\s*-\\s*Topic\\s*$"),
                                QRegularExpression::CaseInsensitiveOption));
    a.remove(QRegularExpression(QStringLiteral("\\s*\\(.*\\)\\s*$")));
    a = spaceCamel(a.simplified());
    return a;
}

void Lyrics::startMusixmatch(int candidate)
{
    if (!kEnableMusixmatch)
        return;
    if (m_mxmTried)
        return;   // it is already on its way
    m_mxmTried = true;
    // A token in memory that is still fresh?
    if (!m_mxmToken.isEmpty() && m_mxmTokenAt.isValid()
        && m_mxmTokenAt.secsTo(QDateTime::currentDateTimeUtc()) < 540) {
        requestMusixmatchRichsync(candidate);
        return;
    }
    // ... or one on disk?
    QFile f(mxmTokenPath());
    if (f.open(QIODevice::ReadOnly)) {
        const QJsonObject o = QJsonDocument::fromJson(f.readAll()).object();
        f.close();
        const QString tok = o.value(QStringLiteral("token")).toString();
        const qint64 exp =
            static_cast<qint64>(o.value(QStringLiteral("exp")).toDouble());
        if (!tok.isEmpty()
            && exp > QDateTime::currentDateTimeUtc().toSecsSinceEpoch()) {
            m_mxmToken = tok;
            m_mxmTokenAt = QDateTime::currentDateTimeUtc();
            requestMusixmatchRichsync(candidate);
            return;
        }
    }
    QUrl url(QStringLiteral("https://apic.musixmatch.com/ws/1.1/token.get"));
    QUrlQuery q;
    q.addQueryItem(QStringLiteral("app_id"),
                   QStringLiteral("android-player-v1.0"));
    q.addQueryItem(QStringLiteral("user_language"), QStringLiteral("en"));
    url.setQuery(q);
    request(url, Stage::MxmToken, m_trackKey, nullptr, nullptr, candidate);
}

void Lyrics::requestMusixmatchRichsync(int candidate)
{
    if (m_mxmToken.isEmpty() || m_title.trimmed().isEmpty())
        return;
    const SearchCandidate &c = searchCandidate(candidate);
    const QString title = cleanTrackTitle(c.title, c.artist);
    QString artist = cleanTrackArtist(c.artist);
    if (title.isEmpty())
        return;
    // The second try writes the artist in lower case and without the
    // duration: with the first form Musixmatch sometimes answers with
    // another version of the song.
    if (m_mxmVariant > 0)
        artist = artist.toLower();

    QUrl url(QStringLiteral("https://apic.musixmatch.com/ws/1.1/macro.subtitles.get"));
    QUrlQuery q;
    q.addQueryItem(QStringLiteral("format"), QStringLiteral("json"));
    q.addQueryItem(QStringLiteral("namespace"),
                   QStringLiteral("lyrics_richsynched"));
    q.addQueryItem(QStringLiteral("subtitle_format"), QStringLiteral("mxm"));
    q.addQueryItem(QStringLiteral("app_id"),
                   QStringLiteral("android-player-v1.0"));
    q.addQueryItem(QStringLiteral("usertoken"), m_mxmToken);
    q.addQueryItem(QStringLiteral("q_track"), title);
    q.addQueryItem(QStringLiteral("q_artist"), artist);
    // The duration is NOT sent: with it Musixmatch matches a different
    // song (the same title of another artist), without it the match is
    // the right one.
    // The word timings come as an extra sub call of the same request.
    q.addQueryItem(QStringLiteral("optional_calls"),
                   QStringLiteral("track.richsync"));
    q.addQueryItem(QStringLiteral("richsync_compact_type"),
                   QStringLiteral("words"));
    url.setQuery(q);
    request(url, Stage::MxmRichsync, m_trackKey, nullptr, nullptr, candidate);
}

// An instrumental stretch is marked with as many "♪" as it lasts: one
// for a short gap, two for a middle one and three for a long one (the
// silence is not left empty on the screen).
static bool isNoteOnly(const QString &text)
{
    static const QRegularExpression notesOnly(
        QStringLiteral("^[\\s\\x{266A}-\\x{266C}]+$"));
    return !text.isEmpty() && notesOnly.match(text).hasMatch();
}

void Lyrics::markNoteStretches(QVector<LrcLine> &lines)
{
    for (LrcLine &l : lines) {
        if (l.instrumental || !isNoteOnly(l.text))
            continue;
        l.instrumental = true;
        l.words.clear();
        l.text = QStringLiteral("♪");
    }
    // Two markers in a row are one stretch: the video marks the same
    // silence twice, or a marker falls right after the gap of the phrase.
    for (int i = 0; i + 1 < lines.size(); ) {
        if (lines.at(i).instrumental && lines.at(i + 1).instrumental) {
            lines.removeAt(i + 1);
            continue;
        }
        ++i;
    }
}

void Lyrics::markLongGaps(QVector<LrcLine> &lines)
{
    // A gap is an instrumental stretch when it is much longer than the
    // phrases of the song: short pauses between phrases are not marked.
    QVector<double> durations;
    for (int i = 0; i + 1 < lines.size(); ++i) {
        const double d = lines.at(i + 1).time - lines.at(i).time;
        if (d > 0.0 && d < 12.0)
            durations.append(d);
    }
    std::sort(durations.begin(), durations.end());
    const double typical = durations.isEmpty()
        ? 4.0 : durations.at(durations.size() / 2);
    const double threshold = qMax(10.0, typical * 2.5);

    // An instrumental intro: the first phrase arrives late and the first
    // line would otherwise sit dim while nothing is shown.
    if (!lines.isEmpty() && lines.first().time >= threshold) {
        bool marked = false;
        for (const LrcLine &l : lines) {
            if (l.instrumental && l.time <= lines.first().time) {
                marked = true;
                break;
            }
        }
        if (!marked) {
            LrcLine m;
            m.time = 0.0;
            m.text = QStringLiteral("♪");
            m.end = lines.first().time;
            m.instrumental = true;
            const double step = m.end / 3.0;
            for (int k = 0; k < 3; ++k) {
                QVariantMap w;
                w.insert(QStringLiteral("t"), k * step);
                w.insert(QStringLiteral("e"), (k + 1) * step);
                w.insert(QStringLiteral("text"), QStringLiteral("♪"));
                m.words.append(w);
            }
            lines.prepend(m);
        }
    }

    QVector<LrcLine> withGaps;
    for (int i = 0; i < lines.size(); ++i) {
        withGaps.append(lines.at(i));
        if (i + 1 >= lines.size())
            break;
        const double gap = lines.at(i + 1).time - lines.at(i).time;
        bool marked = false;
        for (const LrcLine &o : lines) {
            if (o.instrumental && o.time >= lines.at(i).time
                && o.time <= lines.at(i + 1).time) {
                marked = true;
                break;
            }
        }
        if (marked)
            continue;
        // The notes cannot start while the previous phrase is still being
        // sung: a marker at time + 0.5 cut its last words.
        double lineEnd = lines.at(i).end;
        if (!(lineEnd > lines.at(i).time + 0.05) && !lines.at(i).words.isEmpty()) {
            const QVariantMap last = lines.at(i).words.last().toMap();
            lineEnd = last.value(QStringLiteral("e")).toDouble();
        }
        // A provider that stores `end` as the NEXT line's start makes every
        // gap look already filled. That end is not the end of the voice.
        const double nextTime = lines.at(i + 1).time;
        const bool endKnown = lineEnd > lines.at(i).time + 0.05
                              && lineEnd < nextTime - 0.1;
        const double start = endKnown ? lineEnd + 0.15 : lines.at(i).time + 0.5;
        const double silence = lines.at(i + 1).time - start;
        const double minSilence = endKnown ? 4.0 : threshold;
        if (endKnown ? (silence < minSilence) : (gap < threshold))
            continue;
        LrcLine m;
        m.time = start;
        m.text = QStringLiteral("♪");
        m.end = nextTime;
        m.instrumental = true;
        // The view sweeps the dots with their own word stamps. Without them
        // the marker has no timing and the dots stay full until the next
        // lyric arrives, even when the instrumental is much shorter.
        const double step = (m.end - start) / 3.0;
        for (int k = 0; k < 3; ++k) {
            QVariantMap w;
            w.insert(QStringLiteral("t"), start + k * step);
            w.insert(QStringLiteral("e"), start + (k + 1) * step);
            w.insert(QStringLiteral("text"), QStringLiteral("♪"));
            m.words.append(w);
        }
        withGaps.append(m);
    }
    lines = withGaps;
}

void Lyrics::expandInstrumentals(QVector<LrcLine> &lines)
{
    for (int i = 0; i < lines.size(); ++i) {
        if (!lines[i].instrumental)
            continue;
        const double end = (i + 1 < lines.size()) ? lines.at(i + 1).time
                                                  : lines.at(i).time + 4.0;
        const double len = end - lines.at(i).time;
        int marks = 1;
        if (len >= 8.0)
            marks = 3;
        else if (len >= 4.0)
            marks = 2;
        QStringList parts;
        for (int k = 0; k < marks; ++k)
            parts << QStringLiteral("♪");
        lines[i].text = parts.join(QLatin1Char(' '));
    }
}

void Lyrics::onMxmTokenReply(QNetworkReply *reply, const QString &key)
{
    reply->deleteLater();
    if (finishedOrStale(reply, key))
        return;
    const int candidate = reply->property("candidate").toInt();
    const QByteArray body = reply->readAll();
    const QJsonObject root = QJsonDocument::fromJson(body).object();
    const QJsonObject msg = root.value(QStringLiteral("message")).toObject();
    const int code =
        msg.value(QStringLiteral("header")).toObject()
            .value(QStringLiteral("status_code")).toInt();
    const QString tok =
        msg.value(QStringLiteral("body")).toObject()
            .value(QStringLiteral("user_token")).toString();
    if (code != 200 || tok.isEmpty()) {
        qInfo() << "[lyrics] musixmatch: token no válido (" << code << ")";
        if (m_neteaseTried)
            fail(QStringLiteral("Sin letra disponible"));
        else {
            m_neteaseTried = true;
            startNetease(candidate);
        }
        return;
    }
    m_mxmToken = tok;
    m_mxmTokenAt = QDateTime::currentDateTimeUtc();
    // It is kept on disk: a new token is not asked for on every track.
    QDir().mkpath(AppPaths::cacheDir());
    QSaveFile f(mxmTokenPath());
    if (f.open(QIODevice::WriteOnly)) {
        QJsonObject o;
        o.insert(QStringLiteral("token"), tok);
        o.insert(QStringLiteral("exp"),
                 QDateTime::currentDateTimeUtc().addSecs(540)
                     .toSecsSinceEpoch());
        f.write(QJsonDocument(o).toJson());
        if (f.commit())
            QFile::setPermissions(mxmTokenPath(),
                                  QFile::ReadOwner | QFile::WriteOwner);
    }
    requestMusixmatchRichsync(candidate);
}

// Normalises a line of text so two of them can be compared: lower case,
// without punctuation and with single spaces.
static QString normLine(const QString &t)
{
    QString s = t.toLower();
    // The musical notes are kept: they are the markers of the instrumental
    // parts.
    s.remove(QRegularExpression(QStringLiteral("[^\\p{L}\\p{N} ♪♫♬ ]")));
    return s.simplified();
}

// The instrumental markers ("♪") are not a line of the song: they do not
// say anything about when the words are sung.
static bool isInstrumental(const QString &norm)
{
    // Providers label non-sung stretches with text such as "Guitar Intro"
    // or "Introducción de guitarra". They are dots, not lyrics.
    static const QSet<QString> labels = {
        QStringLiteral("♪"), QStringLiteral("♫"), QStringLiteral("♬"),
        QStringLiteral("music"), QStringLiteral("instrumental"),
        QStringLiteral("intro"), QStringLiteral("introduccion"),
        QStringLiteral("guitarintro"), QStringLiteral("introducciondeguitarra"),
        QStringLiteral("pianointro"), QStringLiteral("drumintro"),
        QStringLiteral("bassintro"), QStringLiteral("violinintro"),
    };
    return labels.contains(norm);
}

// The last word of a line usually inherits the end of the line: the
// sources mark the end of the phrase, not the end of the word. When the
// line is long the karaoke front stays on that last word for seconds and
// the phrase looks like it is still being sung (the user noticed it: "the
// lines stretch longer than they should"). The word is cut to what the
// other words of the line take.
void Lyrics::clampStretchedWord(LrcLine &line)
{
    if (line.words.size() < 2)
        return;
    // The typical word of the line: the median of the words BEFORE the
    // last one (the last one is the suspect, so it must not be part of
    // the reference).
    QVector<double> durations;
    durations.reserve(line.words.size() - 1);
    for (int i = 0; i + 1 < line.words.size(); ++i) {
        const QVariantMap w = line.words.at(i).toMap();
        durations.append(qMax(0.0, w.value(QStringLiteral("e")).toDouble()
                                    - w.value(QStringLiteral("t")).toDouble()));
    }
    if (durations.isEmpty())
        return;
    std::sort(durations.begin(), durations.end());
    const double typical = durations.at(durations.size() / 2);
    if (typical <= 0.0)
        return;
    QVariantMap last = line.words.last().toMap();
    const double t0 = last.value(QStringLiteral("t")).toDouble();
    const double e0 = last.value(QStringLiteral("e")).toDouble();
    const double cap = t0 + typical * 2.0;
    if (e0 <= cap)
        return;   // the word is not stretched
    last.insert(QStringLiteral("e"), cap);
    line.words.last() = last;
}

void Lyrics::clampStretchedWords(QVector<LrcLine> &lines)
{
    for (LrcLine &line : lines)
        clampStretchedWord(line);
}

// The lines that are not sung (the title of the song with the artist, a
// line of credits...) are removed: their words are not real timings (they
// cover half of the song) and they spoil the karaoke.
void Lyrics::dropJunkLines(QVector<LrcLine> &lines, const QString &title,
                           const QString &artist)
{
    const QString t = norm(title);
    const QString a = norm(artist);
    // Only the HEADER of the lyrics carries the title/artist ("Title -
    // Artist", "Artist: Title", the credits of the video...). Applying this
    // rule to the whole song deleted the chorus of any track whose title
    // is sung in it: "I Hate Everything About You" lost 6 lines out of 34
    // and the same happened with every repeated hook.
    const int headerLines = 4;
    // Some sources cut the artist ("...-Avenged"): the first word identifies
    // the header too. `a` has no spaces (norm removes them), so the word
    // is taken from the raw name.
    QString aFirst;
    for (const QString &w : artist.split(QRegularExpression(QStringLiteral("\\s+")),
                                        Qt::SkipEmptyParts)) {
        const QString nw = norm(w);
        if (nw.size() >= 3) { aFirst = nw; break; }
    }
    QVector<LrcLine> out;
    out.reserve(lines.size());
    int index = -1;
    for (LrcLine &line : lines) {
        const QString key = norm(line.text);
        // The instrumental markers ("♪") normalise to an empty key: they
        // are not junk, they are the stretches without voice.
        if (key.isEmpty() && !line.instrumental)
            continue;
        ++index;
        const bool inHeader = index < headerLines;
        // The header of the lyrics ("Artist - Title", "Title - Artist") is
        // not a sung line. The artist name is the key: a chorus that
        // repeats the TITLE is sung and must stay.
        const bool hasArtist =
            (!a.isEmpty() && key.contains(a) && key.size() <= a.size() + 40)
            || (!aFirst.isEmpty() && key.contains(aFirst)
                && key.size() <= aFirst.size() + t.size() + 40);
        if (inHeader && hasArtist && !line.sung)
            continue;
        // The words of the line cover a stretch that is not sung: the text
        // is real, but the timings are not, so the line is kept without
        // them (it falls back to the line level karaoke).
        if (line.words.size() > 1) {
            const QVariantMap first = line.words.first().toMap();
            const QVariantMap last = line.words.last().toMap();
            const double span = last.value(QStringLiteral("e")).toDouble()
                              - first.value(QStringLiteral("t")).toDouble();
            if (span > 20.0)
                line.words.clear();
        }
        out.append(line);
    }
    lines = out;
}

// ---- lrc.red (the TTML of Apple Music) -----------------------------------

// The catalogue answers with the candidates of the song. The one with the
// word level timings is the one that serves the karaoke: the timings of
// the other ones are per line.
void Lyrics::startLrcRed(int candidate)
{

    if (m_title.trimmed().isEmpty())
        return;
    const SearchCandidate &c = searchCandidate(candidate);
    QUrl url(QString::fromLatin1(kLrcRedSearch));
    QUrlQuery q;
    q.addQueryItem(QStringLiteral("track"), c.title);
    q.addQueryItem(QStringLiteral("artist"), c.artist);
    if (m_duration > 0)
        q.addQueryItem(QStringLiteral("duration"), QString::number(m_duration));
    url.setQuery(q);
    qInfo().noquote() << QString("[lyrics] lrc.red: buscar \"%1\" - \"%2\"")
                             .arg(c.title, c.artist);
    request(url, Stage::LrcRedSearch, m_trackKey, kLrcRedAgent, nullptr, candidate);
}

void Lyrics::onLrcRedSearchReply(QNetworkReply *reply, const QString &key)
{
    reply->deleteLater();
    if (finishedOrStale(reply, key))
        return;
    const int candidate = reply->property("candidate").toInt();
    // Only retry the next (title, artist) pair when this one gave no word
    // level result. The index rides on the reply, so this search does not
    // interfere with the other sources' first attempts.
    const auto retryOrReturn = [this, candidate]() {
        if (candidate + 1 < m_searchCandidates.size())
            startLrcRed(candidate + 1);
    };
    if (reply->error() != QNetworkReply::NoError) {
        qInfo() << "[lyrics] lrc.red: no contestó:" << reply->errorString();
        return;
    }
    const QJsonObject root =
        QJsonDocument::fromJson(reply->readAll()).object();
    const QJsonArray results = root.value(QStringLiteral("results")).toArray();
    if (results.isEmpty()) {
        qInfo() << "[lyrics] lrc.red: sin resultado para esta canción";
        retryOrReturn();
        return;
    }
    // The candidate with the word level timings wins; between two of them
    // the one whose length fits the track is the one.
    QJsonObject best;
    bool bestWorded = false;
    int bestDiff = 1 << 30;
    const SearchCandidate &wanted = searchCandidate(candidate);
    const QString wantTitle = norm(wanted.title);
    const QString wantArtist = norm(wanted.artist);
    int matched = 0;
    for (const QJsonValue &rv : results) {
        const QJsonObject r = rv.toObject();
        // Apple's index sometimes answers with a completely different song
        // ("Nobody" for an instrumental track). Never trust a hit whose
        // title (and artist, when given) is not the one we searched for.
        const QString gotTitle = norm(r.value(QStringLiteral("track_name")).toString());
        const QString gotArtist = norm(r.value(QStringLiteral("artist_name")).toString());
        const bool titleOk = gotTitle.isEmpty()
            || gotTitle == wantTitle
            || gotTitle.contains(wantTitle) || wantTitle.contains(gotTitle);
        const bool artistOk = gotArtist.isEmpty() || wantArtist.isEmpty()
            || gotArtist == wantArtist
            || gotArtist.contains(wantArtist) || wantArtist.contains(gotArtist);
        if (!titleOk || !artistOk)
            continue;
        ++matched;
        const QString timing = r.value(QStringLiteral("timing_type")).toString();
        const bool worded = (timing == QLatin1String("word")
                             || timing == QLatin1String("syllable"));
        int diff = 0;
        const int dur = r.value(QStringLiteral("duration")).toInt();
        if (m_duration > 0 && dur > 0)
            diff = qAbs(dur - m_duration);
        if (best.isEmpty() || (worded && !bestWorded)
            || (worded == bestWorded && diff < bestDiff)) {
            if (bestWorded && !worded)
                continue;   // a worded one is never replaced by a plain one
            best = r;
            bestWorded = worded;
            bestDiff = diff;
        }
    }
    if (matched == 0) {
        qInfo().noquote() << QStringLiteral("[lyrics] lrc.red: ningun resultado coincide con \"%1\": se descarta").arg(wanted.title);
        retryOrReturn();
        return;
    }
    const QString sheet = best.value(QStringLiteral("lyricsUrl")).toString();
    if (sheet.isEmpty() || !sheet.startsWith(QLatin1String("https://"))
        || !bestWorded) {
        // A line-level hit is not a karaoke: try the split pair instead.
        qInfo() << "[lyrics] lrc.red: sin letra a letra para esta canción";
        retryOrReturn();
        return;
    }
    qInfo().noquote()
        << QString("[lyrics] lrc.red: \"%1\" (%2)")
               .arg(best.value(QStringLiteral("track_name")).toString(),
                    best.value(QStringLiteral("timing_type")).toString());
    request(QUrl(sheet), Stage::LrcRedSheet, m_trackKey, kLrcRedAgent,
            "text/xml", candidate);
}

void Lyrics::onLrcRedSheetReply(QNetworkReply *reply, const QString &key)
{
    reply->deleteLater();
    if (finishedOrStale(reply, key))
        return;
    if (reply->error() != QNetworkReply::NoError) {
        qInfo() << "[lyrics] lrc.red: la hoja no llegó:" << reply->errorString();
        return;
    }
    const QString xml = QString::fromUtf8(reply->readAll());
    QVector<LrcLine> lines = parseTtml(xml);
    if (lines.size() < 2) {
        qInfo() << "[lyrics] lrc.red: la hoja no tiene letra";
        return;
    }
    int worded = 0;
    int secondary = 0;
    for (const LrcLine &l : lines) {
        if (l.words.size() > 1)
            ++worded;
        if (l.secondary)
            ++secondary;
    }
    qInfo().noquote()
        << QString("[lyrics] lrc.red: %1 líneas, %2 con letra a letra, %3 de la otra voz")
               .arg(lines.size()).arg(worded).arg(secondary);
    if (worded < 1)
        return;   // without word timings it is not a karaoke
    if (adoptWorded(std::move(lines), QStringLiteral("lrc.red · apple music"),
                    /*local=*/false, /*musical=*/true))
        finish();
}

// A stamp of the TTML: "26.090" (seconds) or "2:42.007" (minutes).
static double ttmlStamp(const QString &raw)
{
    const QString stamp = raw.trimmed();
    if (stamp.isEmpty())
        return 0.0;
    double seconds = 0.0;
    const QStringList parts = stamp.split(QLatin1Char(':'));
    for (const QString &part : parts) {
        bool ok = false;
        const double value = part.toDouble(&ok);
        if (!ok)
            return 0.0;
        seconds = seconds * 60.0 + value;
    }
    return seconds;
}

// The TTML of Apple Music: one <p> per line (with the voice that sings
// it) and one <span> per word (with its own begin and end). The voice
// comes from the agent of the line: the first agent that sings is the
// main one and the rest are the second voice of the song.
QVector<Lyrics::LrcLine> Lyrics::parseTtml(const QString &xml)
{
    QVector<LrcLine> out;
    QStringList agents;               // the agent of every line
    QHash<QString, bool> sings;       // agent id -> it sings (type="person")

    QXmlStreamReader reader(xml);
    while (!reader.atEnd()) {
        reader.readNext();
        if (!reader.isStartElement())
            continue;
        if (reader.name() == QLatin1String("agent")) {
            const QString id = reader.attributes().value(
                QLatin1String("http://www.w3.org/XML/1998/namespace"),
                QLatin1String("id")).toString();
            const bool person = reader.attributes().value(
                QLatin1String("type")).toString() == QLatin1String("person");
            if (!id.isEmpty())
                sings.insert(id, person);
            continue;
        }
        if (reader.name() != QLatin1String("p"))
            continue;

        // A line: its own instant and the voice that sings it.
        LrcLine line;
        line.time = ttmlStamp(reader.attributes().value(
            QLatin1String("begin")).toString());
        const QString agent = reader.attributes().value(
            QLatin1String("http://www.w3.org/ns/ttml#metadata"),
            QLatin1String("agent")).toString();
        QStringList wordTexts;
        QVector<double> starts;
        QVector<double> ends;
        QString plain;
        // The words of the line: each one is a <span> with its own instant.
        while (!reader.atEnd()) {
            reader.readNext();
            if (reader.isStartElement()
                && reader.name() == QLatin1String("span")) {
                const QString role = reader.attributes().value(
                    QLatin1String("http://www.w3.org/ns/ttml#metadata"),
                    QLatin1String("role")).toString();
                // The background text ("x-bg"), the translation
                // ("x-translation") and the romanization ("x-roman") are not
                // words: they are skipped whole (they carry words of their
                // own inside, so they cannot be read as a text).
                if (!role.isEmpty()
                    || !reader.attributes().hasAttribute(
                        QLatin1String("begin"))) {
                    reader.skipCurrentElement();
                    continue;
                }
                const double begin = ttmlStamp(reader.attributes().value(
                    QLatin1String("begin")).toString());
                double end = ttmlStamp(reader.attributes().value(
                    QLatin1String("end")).toString());
                if (end < begin)
                    end = begin;
                const QString text = reader.readElementText();
                if (!text.trimmed().isEmpty()) {
                    wordTexts.append(text);
                    starts.append(begin);
                    ends.append(end);
                }
                continue;
            }
            if (reader.isCharacters()) {
                if (!wordTexts.isEmpty()) {
                    // The spaces between the words belong to the word
                    // before.
                    wordTexts.last() += reader.text().toString();
                } else {
                    // A line without word timings: the text is all there is.
                    plain += reader.text().toString();
                }
                continue;
            }
            if (reader.isEndElement() && reader.name() == QLatin1String("p"))
                break;
        }
        QString text;
        for (int i = 0; i < wordTexts.size(); ++i) {
            text += wordTexts.at(i);
            QVariantMap word;
            word.insert(QStringLiteral("t"), starts.at(i));
            word.insert(QStringLiteral("e"), ends.at(i));
            word.insert(QStringLiteral("text"), wordTexts.at(i));
            line.words.append(word);
        }
        line.text = text.trimmed();
        if (line.text.isEmpty())
            line.text = plain.trimmed();
        if (line.text.isEmpty())
            continue;
        // A line with word marks is sung (even a single word): the
        // credit filter must keep it.
        line.sung = !wordTexts.isEmpty();
        if (line.words.size() < 2)
            line.words.clear();
        agents.append(agent);
        out.append(line);
    }

    // The main voice: the agent of the first line that somebody sings.
    QString lead;
    for (int i = 0; i < agents.size() && i < out.size(); ++i) {
        const QString agent = agents.at(i);
        if (agent.isEmpty())
            continue;
        if (sings.value(agent, false)) {
            lead = agent;
            break;
        }
    }
    // The other voices are the second one of the song.
    if (!lead.isEmpty()) {
        for (int i = 0; i < agents.size() && i < out.size(); ++i) {
            const QString agent = agents.at(i);
            if (agent.isEmpty() || agent == lead)
                continue;
            if (sings.value(agent, false))
                out[i].secondary = true;
        }
    }
    return out;
}

QVector<Lyrics::LrcLine> Lyrics::parseRichsync(const QJsonArray &arr)
{
    QVector<LrcLine> out;
    for (const QJsonValue &lv : arr) {
        const QJsonObject e = lv.toObject();
        const double ts = e.value(QStringLiteral("ts")).toDouble();
        const double te = e.value(QStringLiteral("te")).toDouble(ts + 4.0);
        // The end of the phrase is the `te` of the richsync: it says when
        // the voice stops, and that is NOT the start of the next line. The
        // instrumental stretches live in between, and stretching the words
        // of a phrase until the next lyric made the karaoke front crawl
        // through the whole instrumental (and hid the ♪ markers).
        const bool hasEnd = e.contains(QStringLiteral("te"))
                            && te > ts + 0.02 && te < ts + 30.0;
        const QJsonArray chunks = e.value(QStringLiteral("l")).toArray();
        LrcLine line;
        line.time = ts;
        line.end = hasEnd ? te : 0.0;
        // A richsync only carries sung lines: the "Artist - Title" of the
        // header is not one of them, so the credit filter must not remove
        // it (the whispered "Poppy" of the intro is part of the song).
        line.sung = true;
        QString text;
        int i = 0;
        while (i < chunks.size()) {
            const QJsonObject c = chunks.at(i).toObject();
            const QString ct = c.value(QStringLiteral("c")).toString();
            if (ct.trimmed().isEmpty()) {   // a space on its own
                text += ct;
                ++i;
                continue;
            }
            // The word takes the spaces that follow it.
            QString wtext = ct;
            int j = i + 1;
            while (j < chunks.size()
                   && chunks.at(j).toObject().value(QStringLiteral("c"))
                          .toString().trimmed().isEmpty()) {
                wtext += chunks.at(j).toObject().value(QStringLiteral("c")).toString();
                ++j;
            }
            const double t0 = ts + c.value(QStringLiteral("o")).toDouble();
            const double t1 = (j < chunks.size())
                ? ts + chunks.at(j).toObject().value(QStringLiteral("o")).toDouble()
                : te;
            QVariantMap wm;
            wm.insert(QStringLiteral("t"), t0);
            double wEnd = qMax(t1, t0 + 0.05);
            if (hasEnd && t0 < te)
                wEnd = qMin(wEnd, te);
            wm.insert(QStringLiteral("e"), wEnd);
            wm.insert(QStringLiteral("text"), wtext);
            line.words.append(wm);
            text += wtext;
            i = j;
        }
        if (line.words.isEmpty())
            continue;
        // A phrase of one word ("Ah", "Yeah", "Go!") is a real lyric line:
        // it is kept (the line level highlight is enough for it). Only the
        // word timings are dropped, like in the other parsers.
        if (line.words.size() < 2)
            line.words.clear();
        // Without a real `te` the last word would inherit the guessed end:
        // it is cut to what the other words of the line take. With `te` the
        // timings are kept just as Musixmatch sends them (they are real:
        // the duration of a word is until the next word starts).
        if (!hasEnd)
            clampStretchedWord(line);
        line.text = text.trimmed();
        if (line.text.isEmpty())
            continue;
        // The instrumental markers ("♪") are kept: they are shown as they
        // are, without being sung.
        line.instrumental = isInstrumental(normLine(line.text));
        out.append(line);
    }

    return out;
}

// The status code of the matcher sub call (0 when there is none).
static int mxmMatcherStatus(const QJsonObject &calls)
{
    const QJsonObject mt =
        calls.value(QStringLiteral("matcher.track.get")).toObject()
            .value(QStringLiteral("message")).toObject();
    return mt.value(QStringLiteral("header")).toObject()
        .value(QStringLiteral("status_code")).toInt();
}

void Lyrics::onMxmRichsyncReply(QNetworkReply *reply, const QString &key)
{
    reply->deleteLater();
    if (finishedOrStale(reply, key))
        return;
    const int candidate = reply->property("candidate").toInt();
    const QByteArray body = reply->readAll();
    if (reply->error() != QNetworkReply::NoError || body.isEmpty()) {
        qInfo() << "[lyrics] musixmatch: richsync falló:" << reply->errorString();
        if (m_neteaseTried)
            fail(QStringLiteral("Sin letra disponible"));
        else {
            m_neteaseTried = true;
            startNetease(candidate);
        }
        return;
    }
    const QJsonObject root = QJsonDocument::fromJson(body).object();
    const QJsonObject calls =
        root.value(QStringLiteral("message")).toObject()
            .value(QStringLiteral("body")).toObject()
            .value(QStringLiteral("macro_calls")).toObject();

    // The token can be rejected (Musixmatch answers 401 with a captcha
    // when it has been used too much): it is thrown away and asked again.
    if (mxmMatcherStatus(calls) == 401) {
        qInfo() << "[lyrics] musixmatch: el token ha caducado, se pide otro";
        m_mxmToken.clear();
        QFile::remove(AppPaths::cacheDir() + QStringLiteral("/mxm_token.json"));
        m_mxmTried = false;
        if (!m_mxmTokenRetried) {
            // The token is gone: ask for a new one first. Calling the
            // richsync request here just returned early (empty token) and
            // killed the Musixmatch branch of the cascade.
            m_mxmTokenRetried = true;
            startMusixmatch(candidate);
        } else if (m_neteaseTried) {
            fail(QStringLiteral("Sin letra disponible"));
        } else {
            m_neteaseTried = true;
            startNetease(candidate);
        }
        return;
    }

    // The match has to be checked before using the lyrics: Musixmatch
    // answers with a song that is close enough (the same title of another
    // version, like "Savior" -> "Savior (Nowhere Sessions)") and its
    // lyrics belong to a different recording.
    const QJsonObject mt =
        calls.value(QStringLiteral("matcher.track.get")).toObject()
            .value(QStringLiteral("message")).toObject();
    const bool matched = mt.value(QStringLiteral("header")).toObject()
                             .value(QStringLiteral("status_code")).toInt() == 200;
    const QJsonObject track = mt.value(QStringLiteral("body")).toObject()
                                  .value(QStringLiteral("track")).toObject();
    const QString foundTitle = track.value(QStringLiteral("track_name")).toString();
    const QString foundArtist = track.value(QStringLiteral("artist_name")).toString();
    const int foundLength = track.value(QStringLiteral("track_length")).toInt();
    const SearchCandidate &c = searchCandidate(candidate);
    const QString wantTitle = normMatch(cleanTrackTitle(c.title, c.artist));
    const QString wantArtist = normMatch(cleanTrackArtist(c.artist));
    const bool titleOk = !foundTitle.isEmpty()
        && (normMatch(foundTitle) == wantTitle
            || normMatch(foundTitle).startsWith(wantTitle + QLatin1Char(' '))
            || wantTitle.startsWith(normMatch(foundTitle) + QLatin1Char(' ')));
    // "The Cold Stares y Brutus Backlash" (YTM) vs "The Cold Stares,
    // Brutus Backlash" (Musixmatch) are the same artists: compare the word
    // sets, ignoring the conjunction/separator used to join them. An exact
    // string compare discarded the real karaoke as "otra canción".
    const auto artistWords = [](const QString &a) {
        QString t = normMatch(a);
        for (const QString &sep : { QStringLiteral(" y "), QStringLiteral(" & "),
                                    QStringLiteral(" , "), QStringLiteral(" / "),
                                    QStringLiteral(" feat "), QStringLiteral(" con ") })
            t.replace(sep, QStringLiteral(" "));
        t.replace(QLatin1Char(','), QLatin1Char(' '));
        t.replace(QLatin1Char('/'), QLatin1Char(' '));
        t.replace(QLatin1Char('&'), QLatin1Char(' '));
        // A lone "y"/"&" between names is a separator too.
        QStringList out;
        for (const QString &w : t.split(QLatin1Char(' '), Qt::SkipEmptyParts))
            if (w != QStringLiteral("y") && w != QStringLiteral("&")
                && w != QStringLiteral("feat") && w != QStringLiteral("con"))
                out.append(w);
        out.sort();
        return out;
    };
    const bool artistOk = wantArtist.isEmpty() || foundArtist.isEmpty()
        || artistWords(foundArtist) == artistWords(c.artist);
    const bool lengthOk = foundLength <= 0 || m_duration <= 0
        || qAbs(foundLength - m_duration) <= 10;
    if (!matched || !titleOk || !artistOk || !lengthOk) {
        qInfo().noquote()
            << QString("[lyrics] musixmatch: la letra es de otra canción (\"%1\" / \"%2\"), se descarta")
                   .arg(foundTitle, foundArtist);
        if (candidate + 1 < m_searchCandidates.size()) {
            // A video title that repeats the artist misleads the matcher:
            // try the split (title, artist) pair before other spellings.
            const SearchCandidate &next = searchCandidate(candidate + 1);
            qInfo().noquote() << QString("[lyrics] musixmatch: probando \"%1\" / \"%2\"")
                                     .arg(next.title, next.artist);
            m_mxmVariant = 0;
            requestMusixmatchRichsync(candidate + 1);
            return;
        }
        if (m_mxmVariant == 0) {
            // The same song with the artist written in lower case: with
            // the first form Musixmatch sometimes answers with another
            // version of it.
            ++m_mxmVariant;
            requestMusixmatchRichsync(candidate);
            return;
        }
        if (m_neteaseTried)
            fail(QStringLiteral("Sin letra disponible"));
        else {
            m_neteaseTried = true;
            startNetease(candidate);
        }
        return;
    }

    // The word level timings.
    const QJsonObject rs =
        calls.value(QStringLiteral("track.richsync.get")).toObject()
            .value(QStringLiteral("message")).toObject();
    if (rs.value(QStringLiteral("header")).toObject()
            .value(QStringLiteral("status_code")).toInt() == 200) {
        const QString raw =
            rs.value(QStringLiteral("body")).toObject()
                .value(QStringLiteral("richsync")).toObject()
                .value(QStringLiteral("richsync_body")).toString();
        if (!raw.isEmpty()) {
            const QJsonArray arr =
                QJsonDocument::fromJson(raw.toUtf8()).array();
            QVector<LrcLine> worded = parseRichsync(arr);
            if (worded.size() >= 2) {
                qInfo() << "[lyrics] musixmatch: karaoke con tiempos por palabra ("
                        << worded.size() << " líneas)";
                if (adoptWorded(std::move(worded),
                                QStringLiteral("musixmatch"))) {
                    finish();
                    return;
                }
            }
        }
    }

    // No word timings: the line timings of the same answer are used.
    const QJsonObject subs =
        calls.value(QStringLiteral("track.subtitles.get")).toObject()
            .value(QStringLiteral("message")).toObject();
    if (subs.value(QStringLiteral("header")).toObject()
            .value(QStringLiteral("status_code")).toInt() == 200) {
        const QJsonArray list =
            subs.value(QStringLiteral("body")).toObject()
                .value(QStringLiteral("subtitle_list")).toArray();
        if (!list.isEmpty()) {
            const QString lrc = list.at(0).toObject()
                    .value(QStringLiteral("subtitle")).toObject()
                    .value(QStringLiteral("subtitle_body")).toString();
            // Sometimes the body is not an LRC text but a JSON array with
            // the line and its time: [{"text":...,"time":{"total":...}}].
            if (lrc.trimmed().startsWith(QLatin1Char('['))) {
                QVector<LrcLine> lines;
                const QJsonArray arr =
                    QJsonDocument::fromJson(lrc.toUtf8()).array();
                for (const QJsonValue &v : arr) {
                    const QJsonObject o = v.toObject();
                    const QString text =
                        o.value(QStringLiteral("text")).toString().trimmed();
                    if (text.isEmpty())
                        continue;
                    LrcLine line;
                    line.time = o.value(QStringLiteral("time")).toObject()
                                    .value(QStringLiteral("total")).toDouble();
                    line.text = text;
                    lines.append(line);
                }
                if (lines.size() >= 2) {
                    if (!referenceFitsDuration(lines)) {
                        qInfo() << "[lyrics] musixmatch: la letra por línea no "
                                   "es de esta version: se descarta";
                    } else {
                        qInfo() << "[lyrics] musixmatch: letra con tiempos por línea ("
                                << lines.size() << " líneas)";
                        if (!m_worded && !m_upgradable) {
                            m_synced = lrc;
                            m_lines = lines;
                            m_hasSynced = true;
                            m_syncSource = QStringLiteral("musixmatch");
                        } else {
                            // A word-level source is already on screen, or
                            // a cache hit is waiting for one: a late line-
                            // level answer must not replace it. Its timings
                            // are the video timeline, so they still serve as
                            // the alignment reference.
                            m_refLines = lines;
                            if (m_worded)
                                pickWorded();
                            maybeUpgradeWorded();
                        }
                        finish();
                        return;
                    }
                }
            }
            if (!lrc.trimmed().isEmpty()) {
                QVector<LrcLine> worded = parseLrcWords(lrc);
                if (worded.size() >= 2) {
                    qInfo() << "[lyrics] musixmatch: karaoke con tiempos por palabra ("
                            << worded.size() << " líneas)";
                    if (adoptWorded(std::move(worded),
                                    QStringLiteral("musixmatch"))) {
                        finish();
                        return;
                    }
                }
                if (adoptSynced(lrc, QStringLiteral("musixmatch"),
                                /*filterCredits=*/true)) {
                    finish();
                    return;
                }
            }
        }
    }

    // Nothing here: try the split pair before leaving Musixmatch.
    if (candidate + 1 < m_searchCandidates.size()) {
        m_mxmVariant = 0;
        requestMusixmatchRichsync(candidate + 1);
        return;
    }
    qInfo() << "[lyrics] musixmatch: sin karaoke para esta canción";
    if (m_neteaseTried)
        fail(QStringLiteral("Sin letra disponible"));
    else {
        m_neteaseTried = true;
        startNetease(candidate);
    }
}


// It returns false when the reference and the words do not match at all:
// the lyrics are not used then.
bool Lyrics::referenceFitsDuration(const QVector<LrcLine> &lines) const
{
    if (m_duration <= 0 || lines.isEmpty())
        return true;   // without the real length there is nothing to check
    double last = 0.0;
    for (const LrcLine &l : lines)
        last = qMax(last, l.time);
    // The last sung line cannot start after the track ends. The margin
    // covers the sources that round the times up.
    return last <= m_duration + 5;
}

Lyrics::WordCheck Lyrics::checkWords(const QVector<LrcLine> &lines,
                                     const QVector<LrcLine> &reference,
                                     double offset)
{
    WordCheck out;
    struct Entry { double time; QString text; };
    auto collect = [offset](const QVector<LrcLine> &src, bool wordsOnly) {
        QVector<Entry> res;
        for (const LrcLine &l : src) {
            if (l.instrumental || isInstrumental(normLine(l.text)))
                continue;
            if (wordsOnly) {
                for (const QVariant &v : l.words) {
                    const QVariantMap w = v.toMap();
                    const QStringList parts = wordsOf(w.value(QStringLiteral("text")).toString());
                    for (const QString &p : parts)
                        res.append({w.value(QStringLiteral("t")).toDouble() - offset, p});
                }
            } else {
                const QStringList parts = wordsOf(l.text);
                for (const QString &p : parts)
                    res.append({l.time, p});
            }
        }
        std::sort(res.begin(), res.end(),
                  [](const Entry &a, const Entry &b) { return a.time < b.time; });
        return res;
    };
    const QVector<Entry> a = collect(lines, true);
    const QVector<Entry> b = collect(reference, false);
    out.words = a.size();
    if (a.isEmpty() || b.isEmpty())
        return out;

    // Only nearby words can pair. The band keeps this quadratic in the
    // length of the song instead of the square of it.
    const int n = a.size(), m = b.size();
    const int band = 60;
    // Only cells within `band` of the diagonal are ever written or read by
    // the recurrence below. A full (n+1)*(m+1) matrix allocated ~82.000
    // ints for a 287-word song, several times per track change, on the GUI
    // thread. Store just the band: row i, column j lives at
    // dp[i][j - (i - band)] and out-of-band cells are 0.
    const int width = 2 * band + 2;
    QVector<QVector<int>> dp(n + 1, QVector<int>(width, 0));
    auto cell = [&dp, band, n, m](int row, int col) -> int {
        if (row < 0 || row > n || col < 0 || col >= m)
            return 0;
        const int offset = row - band;
        if (col < offset || col - offset >= dp[row].size())
            return 0;
        return dp[row][col - offset];
    };
    for (int i = n - 1; i >= 0; --i) {
        const int lo = qMax(0, i - band);
        const int hi = qMin(m - 1, i + band);
        for (int j = lo; j <= hi; ++j) {
            const bool same = a.at(i).text == b.at(j).text
                              && qAbs(a.at(i).time - b.at(j).time) <= 1.2;
            const int v = same ? cell(i + 1, j + 1) + 1
                               : qMax(cell(i + 1, j), cell(i, j + 1));
            dp[i][j - (i - band)] = v;
        }
    }
    QVector<double> deltas;
    int i = 0, j = 0;
    while (i < n && j < m) {
        if (a.at(i).text == b.at(j).text
            && qAbs(a.at(i).time - b.at(j).time) <= 1.2
            && cell(i, j) == cell(i + 1, j + 1) + 1) {
            deltas.append(a.at(i).time - b.at(j).time);
            ++i;
            ++j;
        } else if (cell(i + 1, j) >= cell(i, j + 1)) {
            ++i;
        } else {
            ++j;
        }
    }
    out.matched = deltas.size();
    if (deltas.isEmpty())
        return out;
    std::sort(deltas.begin(), deltas.end());
    out.medianDelta = deltas.at(deltas.size() / 2);
    out.maxDelta = qMax(qAbs(deltas.first()), qAbs(deltas.last()));
    for (double d : deltas) {
        if (qAbs(d) <= 0.2)
            ++out.within200;
        if (qAbs(d) <= 0.35)
            ++out.within350;
    }
    out.usable = out.matched >= 10
                 && out.matched * 10 >= out.words * 4;
    qInfo() << "[lyrics] comprobacion palabra a palabra:" << out.matched
            << "de" << out.words << "palabras, desfase mediano"
            << QString::number(out.medianDelta, 'f', 2) << "s,"
            << out.within200 << "dentro de 0.2 s";
    return out;
}

bool Lyrics::alignWords(QVector<LrcLine> &lines,
                        const QVector<LrcLine> &reference,
                        WordedScore *score, bool musical)
{
    if (score) {
        *score = WordedScore();
        score->total = lines.size();
        for (const LrcLine &l : lines)
            if (l.words.size() > 1)
                ++score->worded;
    }
    if (lines.size() < 2)
        return false;
    if (reference.size() < 2)
        return true;   // there is no reference to align with

    // The reference lines by normalised text (the same phrase can be
    // repeated in a song, so they are kept in order).
    QStringList refKeys;
    for (const LrcLine &l : reference)
        refKeys.append(normLine(l.text));
    if (refKeys.isEmpty())
        return true;

    // The two lists are paired with the longest common subsequence: the
    // lines are matched in order even when some of them are only in one
    // of the two (and a phrase that is repeated is paired with its own
    // repetition, not with the first one).
    const int n = lines.size();
    const int m = reference.size();
    QStringList lineKeys;
    for (const LrcLine &l : lines)
        lineKeys.append(normLine(l.text));
    QVector<QVector<int>> dp(n + 1, QVector<int>(m + 1, 0));
    for (int a = n - 1; a >= 0; --a) {
        const bool singable = !lineKeys.at(a).isEmpty()
                              && !isInstrumental(lineKeys.at(a));
        for (int b = m - 1; b >= 0; --b) {
            dp[a][b] = (singable && refKeys.at(b) == lineKeys.at(a))
                ? dp[a + 1][b + 1] + 1
                : qMax(dp[a + 1][b], dp[a][b + 1]);
        }
    }

    // The pairs are taken from the table: the index of the line of the
    // video that each line of the karaoke is paired with (-1 when there is
    // none).
    QVector<int> pairOf(n);
    pairOf.fill(-1);
    int a = 0, b = 0;
    while (a < n && b < m) {
        const QString k = lineKeys.at(a);
        const bool singable = !k.isEmpty() && !isInstrumental(k);
        if (singable && refKeys.at(b) == k && dp[a][b] == dp[a + 1][b + 1] + 1) {
            pairOf[a] = b;
            ++a;
            ++b;
        } else if (dp[a + 1][b] >= dp[a][b + 1]) {
            ++a;   // this line of the karaoke has no pair
        } else {
            ++b;   // this line of the video has no pair
        }
    }

    QVector<double> deltas;
    QVector<LrcLine> out;
    out.reserve(lines.size());
    int matched = 0;
    for (int i = 0; i < n; ++i) {
        LrcLine aligned = lines.at(i);
        const int j = pairOf.at(i);
        if (j >= 0) {
            // The line is in the video: the difference of times is a
            // sample for the offset. The text is NOT changed: the words
            // that are filled in the karaoke belong to this very text.
            deltas.append(reference.at(j).time - aligned.time);
            ++matched;
            // The video may mark where the phrase stops (a timed line
            // without text) and the karaoke source may not: that boundary
            // is taken so the phrase does not last until the next lyric.
            // When the karaoke source DOES bring an end (the `te` of the
            // richsync) it usually stops at the onset of the last word and
            // not at the end of its tail: the video's mark is the real one
            // ("out" was still sounding while the view had already jumped
            // to the ♪). A mark that lands absurdly far is not believed.
            // A musical source already knows where the last word ends
            // (the held note): the mark of the video is the silence that
            // comes after, and stretching the word to it would leave it
            // lit over the instrumental ("Get up" lasted 2 s more).
            const double refEnd = musical ? 0.0 : reference.at(j).end;
            if (refEnd > aligned.time) {
                const bool noEnd = !(aligned.end > aligned.time);
                if (noEnd || (refEnd > aligned.end + 0.05
                              && refEnd - aligned.time <= 10.0)) {
                    aligned.end = refEnd;
                    // The last word is held until the phrase stops: its
                    // highlight has to last as long as the voice.
                    if (!noEnd && !aligned.words.isEmpty()) {
                        QVariantMap last = aligned.words.last().toMap();
                        if (last.value(QStringLiteral("t")).toDouble() < refEnd) {
                            last.insert(QStringLiteral("e"), refEnd);
                            aligned.words.last() = last;
                        }
                    }
                }
            }
        }
        // The instrumental lines (and the ones the video does not have) are
        // kept: they are shown as they are.
        out.append(aligned);
    }
    if (out.size() < 2)
        return false;
    qInfo() << "[lyrics] alineacion: " << matched << " de " << lines.size()
            << " lineas emparejadas con el video";
    if (matched * 10 < lines.size() * 3) {
        if (score) {
            score->matched = matched;
            score->usable = false;
        }
        return false;  // it is another version of the song
    }

    std::sort(deltas.begin(), deltas.end());
    double shift = deltas.at(deltas.size() / 2);
    // The offset is the one that most of the lines share: a few lines of
    // another take (or an instrumental marker) must not move the karaoke
    // several seconds away. The group of lines that agree with the median
    // is the one that counts, and if it is too small the timings are left
    // as they are.
    QVector<double> agree;
    for (double d : deltas)
        if (qAbs(d - shift) <= 1.5)
            agree.append(d);
    if (agree.size() * 10 < deltas.size() * 4) {
        // The times do not agree with the video: the karaoke is left as it
        // is (the manual offset of the track can still move it).
        qInfo() << "[lyrics] karaoke sin alinear: los tiempos no coinciden"
                << deltas.size() << "muestras";
        lines = out;
        if (score) {
            score->matched = matched;
            score->shift = shift;
            score->usable = true;
        }
        return true;
    }
    std::sort(agree.begin(), agree.end());
    shift = agree.at(agree.size() / 2);
    if (qAbs(shift) >= 0.02) {
        for (LrcLine &l : out) {
            l.time += shift;
            if (l.end > 0.0)
                l.end += shift;
            for (QVariant &wv : l.words) {
                QVariantMap w = wv.toMap();
                w.insert(QStringLiteral("t"),
                         w.value(QStringLiteral("t")).toDouble() + shift);
                w.insert(QStringLiteral("e"),
                         w.value(QStringLiteral("e")).toDouble() + shift);
                wv = w;
            }
        }
        qInfo() << "[lyrics] karaoke alineada com o vídeo: desfase"
                << QString::number(shift, 'f', 2) << "s"
                << "(" << deltas.size() << " lineas)";
    }
    lines = out;
    if (score) {
        score->matched = matched;
        score->shift = shift;
        score->usable = true;
    }
    return true;
}
