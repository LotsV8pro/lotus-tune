#pragma once

#include <QDateTime>
#include <QHash>
#include <QList>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QUrl>
#include <QVariantList>
#include <QVariantMap>
#include <QVector>

class QJsonArray;
class QJsonObject;
class QNetworkAccessManager;
class QNetworkReply;
class Player;
class QTimer;

// Song lyrics (YouTube Music -> LRCLIB -> NetEase, no API key), exposed
// to QML as the `lyrics` context property.
//
// The flow is:
//   1. YouTube Music (first option, lyrics *with timings*, karaoke style):
//      POST /youtubei/v1/search (WEB_REMIX client) finds the videos of the
//      song; POST /next returns the "Lyrics" tab with its browseId
//      MPLYt_*; POST /browse with the ANDROID_MUSIC client returns
//      timedLyricsModel.lyricsData with startTimeMilliseconds per line.
//      From there an LRC is generated and parsed with the same code as the
//      other sources. Songs whose tab comes `unselectable` (or with no
//      lyrics) try the next video candidate and, if none works, they carry
//      on with the classic sources.
//   2. LRCLIB /api/get and, if it brings no synced lyrics, /api/search.
//   3. NetEase Cloud Music (search + /song/lyric).
// The plain text (or an error) is only shown when no source gives
// timestamps.
//
// YouTube Music is ALWAYS queried anonymously: with the account cookies the
// browse returns "Lyrics not available" (or 400), and without them it
// works. No sign in is needed to read lyrics.
//
// The replies are tagged with the current trackKey to drop the ones from
// old requests (the user may have changed the song before the network
// answered). The LRC is cached already parsed so lineIndexAt(seconds) is a
// simple binary search over the vector.
class Lyrics : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool loading READ loading NOTIFY changed)
    Q_PROPERTY(bool hasLyrics READ hasLyrics NOTIFY changed)
    Q_PROPERTY(bool hasSynced READ hasSynced NOTIFY changed)
    Q_PROPERTY(QString plain READ plain NOTIFY changed)
    Q_PROPERTY(QString synced READ synced NOTIFY changed)   // raw LRC
    Q_PROPERTY(QVariantList lines READ lines NOTIFY changed) // [{time, text}]
    Q_PROPERTY(QString error READ error NOTIFY changed)
    Q_PROPERTY(QString trackKey READ trackKey NOTIFY changed)
    // Duration (rounded seconds) that was used to look the lyrics up. 0
    // means they were searched without knowing it, so the version of the
    // song may not be the one that is playing.
    Q_PROPERTY(int duration READ duration NOTIFY changed)
    // Sync adjustment in seconds (positive = moves the front forward). It
    // lives here and not in the view so it also travels in the published
    // state.
    Q_PROPERTY(double offset READ offset WRITE setOffset NOTIFY changed)
    // "Word level karaoke": with word level timings the active line lights
    // up letter by letter. If it is off, the whole line lights up when it
    // is sung.
    Q_PROPERTY(bool karaoke READ karaoke WRITE setKaraoke NOTIFY changed)
    // Index of the line being sung at the engine's current position. The
    // inline editor uses it to prefill the text of the active line.
    Q_PROPERTY(int activeLineIndex READ activeLineIndex NOTIFY changed)

public:
    explicit Lyrics(QObject *parent = nullptr);

    // The playback engine: it is only used to publish the position in the
    // lyrics state (the desktop widgets sync with it).
    void setEngine(Player *player);

    bool loading() const { return m_loading; }
    bool hasLyrics() const { return m_hasLyrics; }
    bool hasSynced() const { return m_hasSynced; }
    QString plain() const { return m_plain; }
    QString synced() const { return m_synced; }
    // The text shown on screen, one line per row, ready to copy.
    Q_INVOKABLE QString lyricsText() const;
    // Original and translation together, one pair per block, for copying.
    Q_INVOKABLE QString translatedText() const;
    // Export the current lyrics as LRC (word timings when available), and
    // load an LRC file back. Portable and readable by other players.
    Q_INVOKABLE QString toLrc() const;
    Q_INVOKABLE bool exportLyrics(const QString &path) const;
    Q_INVOKABLE bool importLrc(const QString &path);
    QString error() const { return m_error; }
    QString trackKey() const { return m_trackKey; }
    int duration() const { return m_duration; }
    double offset() const { return m_offset; }
    void setOffset(double v);
    bool karaoke() const { return m_karaoke; }
    void setKaraoke(bool on);
    int activeLineIndex() const;
    // Replace the text of line `index`, rebuild its word stamps for the new
    // text and persist the edited lyrics. Returns false for a bad index.
    Q_INVOKABLE bool replaceLineText(int index, const QString &text);
    // A second engine can warm the disk cache for upcoming tracks without
    // touching the published state of the song that is playing.
    Q_INVOKABLE void setPrefetchOnly(bool on) { m_prefetchOnly = on; }
    // Title used to match a source against the track. A leading
    // parenthetical is part of the name ("(D)eath"), not marketing noise.
    static QString cleanTrackTitle(const QString &in,
                                    const QString &artist = QString());
    // Lines already parsed (with their seconds). It is the single source
    // of truth for painting and for lineIndexAt(), so the index and the
    // highlighted row can never drift apart.
    QVariantList lines() const;

    // Looks for the lyrics of a track. durationSeconds is rounded for
    // /api/get. If videoId brings the exact video being played, YouTube
    // Music is asked directly for that video (the timings match that
    // recording); if it has no lyrics, the normal search works as a
    // fallback.
    Q_INVOKABLE void fetch(const QString &artist, const QString &title,
                           double durationSeconds, const QString &videoId = QString());
#ifdef Q_OS_ANDROID
    void startSourcesSerial(int gen);
#endif
    Q_INVOKABLE void clear();
    // Drop the disk cache of one track and clear the on-screen state, so
    // a new fetch() has to look it up again.
    Q_INVOKABLE bool clearCacheFor(const QString &artist, const QString &title);
    // Drop every cached lyrics JSON whose trackKey starts with
    // "<artist> - " (case-insensitive). The published files in stateDir and
    // the on-screen state are left alone. Returns the number removed.
    Q_INVOKABLE int clearCacheForArtist(const QString &artist);
    // Drop cached lyrics JSONs whose videoId matches any of `urls`.
    // Returns the number of files removed.
    Q_INVOKABLE int clearCacheForUrls(const QStringList &urls);
    // Number of cached lyrics JSON files, and bulk removal of all of them.
    // The published state files live in stateDir, not in this cache dir.
    Q_INVOKABLE int cachedLyricsCount() const;
    Q_INVOKABLE int clearAllCachedLyrics();
    // True when the disk cache already holds resolved lyrics for a YouTube
    // URL (used to skip tracks without lyrics at end of file).
    Q_INVOKABLE bool isCached(const QString &url) const;
    // Index of the active LRC line at `seconds`, -1 if it has not started
    // yet or there is none.
    Q_INVOKABLE int lineIndexAt(double seconds) const;
    // Main.qml publishes the sync adjustment here (same value as the
    // `offset` property, so there is a single source of truth). QML sees
    // it because it is Q_INVOKABLE and PUBLIC: the private ones are not
    // exposed.
    Q_INVOKABLE void setPublishedOffset(double v) { setOffset(v); }
    // Art URL of the playing track. Main.qml sets it before fetch(), so the
    // published state carries the new cover even while the lyrics load.
    Q_INVOKABLE void setPublishedArt(const QString &url);
    // Display metadata for the desktop widget (clean title / artist), kept
    // separate from the raw values used to search the lyric sources.
    Q_INVOKABLE void setPublishedMeta(const QString &title,
                                      const QString &artist,
                                      const QString &videoId);
    // Optional sources. Both are off/on from the settings; the app calls
    // these before the first search.
    Q_INVOKABLE void setLiriqoEnabled(bool on) { m_liriqoEnabled = on; }
    // Offline mode: fetch() only reads the saved lyrics and never starts a
    // network source. Without a cache hit it reports a specific message.
    Q_INVOKABLE void setOfflineOnly(bool on) { m_offlineOnly = on; }
    Q_INVOKABLE void setTranslateTo(const QString &language) {
        m_translateTo = language.trimmed();
    }

signals:
    void changed();

private:
    // The tests (tests/test_all.cpp) exercise the LRC parsing and the
    // active line search - pure logic - without depending on the network.
    friend class TestLotusTune;

    struct LrcLine {
        double time;    // seconds from the start
        QString text;
        // WORD level timings (only if the source brings them): [{t,e,text}].
        // Empty in the line level sources (YTM/LRCLIB/NetEase).
        QVariantList words;
        bool instrumental = false;   // stretch without voice (only Sonora marks it)
        // True when the line is sung by the SECOND voice: the song has two
        // (a dialogue, a duet) and this one is not the main singer.
        bool secondary = false;
        // When the phrase stops sounding (0 = the source does not say it).
        // A richsync line brings it (`te`) and a plain LRC says it with an
        // empty timed line; without it the phrase would last until the next
        // lyric, swallowing the instrumental stretches in between.
        double end = 0.0;
        // True when the line comes from a word level source: it is sung
        // (a credit line of the header is not), so the "Artist - Title"
        // filter must not throw it away.
        bool sung = false;
        // The same phrase sung more than once: the chorus is shown bigger.
        bool chorus = false;
        // Translation of this line, when the option is on.
        QString translation;
    };

    // How well a word level source fits the song, once it is aligned with
    // the timeline of the video being played. The sources are compared
    // with this: the one that matches more lines is the same take of the
    // song, and the one with more word level timings has the richer
    // karaoke.
    struct WordedScore {
        int matched = 0;      // lines that matched the timeline of the video
        int total = 0;        // lines of the source
        int worded = 0;       // lines with word level timings
        double shift = 0.0;   // how much the source had to be moved
        bool usable = false;  // it is the same take of the song
        // The timings are the musical ones: the note that is held is
        // long and the rest of the words are short (the other sources
        // spread the held note over the other words and the front goes
        // half speed).
        bool musical = false;

        // True when this source fits the song better than `o`.
        bool betterThan(const WordedScore &o) const {
            if (!usable)
                return false;
            if (!o.usable)
                return true;
            // The musical timings first: with the other ones the front
            // goes half speed and the lyrics fall behind the voice.
            if (musical != o.musical)
                return musical;
            // The ratio of matched lines (the sources have different
            // amounts of lines, so the counts are not comparable).
            const int lhs = matched * o.total;
            const int rhs = o.matched * total;
            if (lhs != rhs)
                return lhs > rhs;
            if (worded != o.worded)
                return worded > o.worded;
            return qAbs(shift) < qAbs(o.shift);
        }
    };

    // Result of checking the word stamps of the chosen source against the
    // timeline of the video. It is filled by checkWords() and published with
    // the lyrics so other programs can see how much of the karaoke really
    // follows the song.
    struct WordCheck {
        int words = 0;         // word stamps of the source
        int matched = 0;       // words paired with the same word in the video
        double medianDelta = 0.0; // most common difference, in seconds
        double maxDelta = 0.0;    // largest difference still counted
        int within200 = 0;     // pairs at most 0.2 s apart
        int within350 = 0;     // pairs at most 0.35 s apart
        bool usable = false;   // enough pairs to trust the numbers
    };

    // A word level source that can be shown: the lines as they came (not
    // moved yet) and where they came from.
    struct WordedCandidate {
        QVector<LrcLine> lines;
        QString source;
        bool local = false;   // it comes from the local Sonora cache
        bool musical = false; // the timings are the musical ones
    };

    // Stage of the sources cascade; it travels attached to the reply to
    // know which handler has to process the answer.
    enum class Stage {
        YtmSearch,        // POST /youtubei/v1/search  (candidates)
        YtmNext,          // POST /youtubei/v1/next    ("Lyrics" tab)
        YtmBrowse,        // POST /youtubei/v1/browse  (lyrics with timings)
        LrclibGet,        // GET /api/get
        LrclibSearch,     // GET /api/search
        NeteaseSearch,    // GET music.163.com/api/search/get
        NeteaseLyric,     // GET music.163.com/api/song/lyric
        MxmToken,         // GET apic.musixmatch.com/ws/1.1/token.get
        MxmRichsync,      // GET apic.musixmatch.com/ws/1.1/macro.subtitles.get
        LrcRedSearch,     // GET lyrics-api.binimum.org
        LrcRedSheet,      // GET the TTML of the sheet
        LiriqoGet,        // GET the aggregated word-level lyrics
        Translate,        // POST the lines to translate
        TranslateFallback // MyMemory, one line per request
    };

    // `candidate` travels with the reply so its handler can retry with the
    // next (title, artist) pair if this one yields nothing usable.
    void request(const QUrl &url, Stage stage, const QString &key,
                 const char *agent = nullptr, const char *accept = nullptr,
                 int candidate = 0);
    // True when a reply belongs to an older fetch. A late source may still
    // replace the lines on screen.
    bool finishedOrStale(QNetworkReply *reply, const QString &key) const;
    // The word level timings come from the ALBUM while the reference
    // timeline is the video being played: the text of the reference wins
    // (it is the version that is being sung) and the offset is the median
    // of the difference between the lines that match by text.
    // `musical`: the source brings the real end of each word (the held
    // note included), so the silence marks of the video must not stretch
    // it. A source that only knows where the words start needs them.
    bool alignWords(QVector<LrcLine> &lines,
                    const QVector<LrcLine> &reference,
                    WordedScore *score = nullptr, bool musical = false);
    // Checks the word stamps one by one against the words of the reference
    // timeline. Pairs are made with a longest common subsequence of the
    // normalised words, within 1.2 s of each other. It reports the median
    // and the spread of the differences, so a karaoke that only matches at
    // line level can be told from one that really follows every word.
    static WordCheck checkWords(const QVector<LrcLine> &lines,
                                const QVector<LrcLine> &reference,
                                double offset = 0.0);
    // True when the timed lines can be the timeline of the video being
    // played: a reference that runs past the end of the track belongs to
    // a longer version (the studio take of an acoustic video), and using
    // it moves the karaoke of the other take.
    bool referenceFitsDuration(const QVector<LrcLine> &lines) const;
    // The last word of a line usually inherits the end of the line: the
    // sources mark the end of the phrase, not the end of the word. When
    // the line is long the karaoke front stays on that word for seconds
    // and the phrase looks like it is still being sung. The word is cut
    // to what the other words of the line take.
    static void clampStretchedWord(LrcLine &line);
    static void clampStretchedWords(QVector<LrcLine> &lines);
    // Adds a marker for a long stretch without voice so the previous phrase
    // is not held until the next one. Used for line-level lyrics too, which
    // do not go through prepareWordedLines().
    static void markLongGaps(QVector<LrcLine> &lines);
    // The lines that are not sung (the title of the song with the artist,
    // a line of credits...) are removed: their words are not real timings
    // (they cover half of the song) and they spoil the karaoke.
    static void dropJunkLines(QVector<LrcLine> &lines, const QString &title,
                              const QString &artist);
    static void collapseDuplicateLines(QVector<LrcLine> &lines);
    // Prepares the lines that are going to be shown: the instrumental
    // markers of the video are added, the long gaps are marked, the
    // stretched words are cut and the lines that are not sung are
    // removed.
    void prepareWordedLines(QVector<LrcLine> &lines) const;
    // Picks the word level source that fits the song best and shows it.
    // The sources are compared with the timeline of the video being
    // played; without it they cannot be compared and the first one (the
    // local cache, which is instant) is used.
    void pickWorded();
    // An instrumental stretch is marked with as many "♪" as it lasts.
    static void expandInstrumentals(QVector<LrcLine> &lines);
    // A line that only carries notes is a stretch without voice, and two
    // stretches in a row are one: the view draws dots there, never a note
    // as if it were a sung word.
    static void markNoteStretches(QVector<LrcLine> &lines);
    // Musixmatch: the word level timings ("richsync") of the very same
    // catalogue YouTube Music uses, but with the timing of every word.
    void startMusixmatch(int candidate = 0);
    void requestMusixmatchRichsync(int candidate);
    void onMxmTokenReply(QNetworkReply *reply, const QString &key);
    void onMxmRichsyncReply(QNetworkReply *reply, const QString &key);
    // The richsync body: one entry per line, with the words and their
    // offsets inside the line.
    static QVector<LrcLine> parseRichsync(const QJsonArray &arr);
    // lrc.red: a public catalogue that answers with the TTML of Apple
    // Music: the timing of every word (the musical one: the note that is
    // held is long and the rest are short) and the agent of every line
    // (the voice). It is what the desktop player uses and it needs no key
    // and no account.
    void startLrcRed(int candidate = 0);
    void onLrcRedSearchReply(QNetworkReply *reply, const QString &key);
    void onLrcRedSheetReply(QNetworkReply *reply, const QString &key);
    // The TTML: one <p> per line (with the voice that sings it) and one
    // <span> per word (with its own begin and end).
    static QVector<LrcLine> parseTtml(const QString &xml);
    // Like request() but sending a JSON body (YouTube Music).
    void postJson(const QUrl &url, const QJsonObject &body, Stage stage,
                  const QString &key, int candidate = 0);
    void onGetReply(QNetworkReply *reply, const QString &key);
    void onSearchReply(QNetworkReply *reply, const QString &key);
    void onNeteaseSearchReply(QNetworkReply *reply, const QString &key);
    void onNeteaseLyricReply(QNetworkReply *reply, const QString &key);
    // Liriqo: one GET with the title/artist/duration; the answer can
    // carry syllable or word timings for the whole song.
    void startLiriqo(int candidate = 0);
    void onLiriqoReply(QNetworkReply *reply, const QString &key);
    // Translation: one batch request with all the distinct lines, mapped
    // back by text (the same phrase is translated once).
    void startTranslate();
    void onTranslateReply(QNetworkReply *reply, const QString &key);
    void applyTranslatedText(const QString &all);
    void applyTranslationMap(const QHash<QString, QString> &byText);
    void startTranslateFallback();
    void pumpTranslateFallback();
    void onTranslateFallbackReply(QNetworkReply *reply, const QString &key);
    void requestJinaBatch();
    void requestJinaChunk(const QList<int> &indices);
    void applyFallbackResults();
    // Visual emphasis taken from the timings themselves (no audio work).
    static void markChorus(QVector<LrcLine> &lines);
    static void computeWordMeta(QVector<LrcLine> &lines);
    // Rejoin words that a provider split ("blur ry", "lov ing").
    static void joinSplitWords(QVector<LrcLine> &lines,
                               const QString &plain);

    // ---- YouTube Music cascade -------------------------------------
    void startYtm(int candidate = 0);
    // Classic plan (LRCLIB -> NetEase), used when YouTube Music has no
    // lyrics for the track.
    void startLrclib(int candidate = 0);
    // Asks for /next for the candidate video number `index` of m_ytmIds.
    void ytmNextFor(int index);
    // Asks for /browse with the browseId of the lyrics found in /next.
    void ytmBrowseFor(const QString &browseId);
    // No video works: it carries on with LRCLIB.
    void ytmGiveUp(const QString &why);
    void onYtmSearchReply(QNetworkReply *reply, const QString &key);
    void onYtmNextReply(QNetworkReply *reply, const QString &key);
    void onYtmBrowseReply(QNetworkReply *reply, const QString &key);

    void startSearch(int candidate = 0);
    void startNetease(int candidate = 0);
    // Closes the search and emits `changed` with the accumulated result.
    void finish();
    void schedulePublish();
    void publishFinal();
    void fail(const QString &message);
    // No synced lyrics in any source: it keeps the plain one if there is
    void settleOrFail();

    // Dumps a LRCLIB JSON object (get or search) into the state. A result
    // with "syncedLyrics" always wins; the plain one is only stored if
    // there is none yet.
    void applyPayload(const QJsonObject &obj);
    void rememberPlain(const QString &plain, const char *source);
    // Adopts an LRC as synced lyrics. `filterCredits` removes the credit
    // lines (typical in NetEase: 作词/作曲/...). It returns false if the LRC
    // is not usable (e.g. only credits), leaving the state untouched.
    bool adoptSynced(const QString &lrc, const QString &source,
                     bool filterCredits);
    // Scores the NetEase search results and picks the best one.
    int scoreNetease(const QJsonObject &song) const;
    int scoreLrcRecord(const QJsonObject &obj) const;

    static QVector<LrcLine> parseLrc(const QString &text, bool filterCredits);
    // LRCLIB's `lyricsfile` YAML: when it carries lines[].words it is the
    // only real word-level timing LRCLIB offers.
    static QVector<LrcLine> parseLyricsfile(const QString &yaml);
    static bool looksLikeCredit(const QString &line);

    // ---- local Sonora cache (lyrics with WORD level timings) ------------
    // The Sonora desktop player caches in ~/.cache/sonora/cache.sqlite the
    // lyrics it already downloaded, indexed by YouTube video, with the
    // word level timings of Apple Music/Musixmatch. It is the SAME source
    // the desktop widget uses, so reading it gives word level karaoke
    // without asking the network for anything. It is only used if the
    // track has a video and it is in the cache; otherwise the normal
    // cascade carries on.
    bool trySonoraCache();
    // Fallback: the same Sonora cache searched by TITLE and ARTIST (not
    // only by videoId), like the shell widget does. It covers the tracks
    // whose videoId is not the one Sonora cached: without this they were
    // left with line level timings and the word level karaoke did not
    // show up.
    bool trySonoraByTitle();
    // Reject a cached or network source whose words do not match the plain
    // lyric of this track (it belongs to another recording).
    static bool plainMatchesLines(const QString &plain,
                                  const QVector<LrcLine> &lines);
    // A line-timed source has no word stamps. Spread its [time, end] over
    // the words by character weight so the karaoke still advances.
    static void distributeWordTimes(QVector<LrcLine> &lines);
    // Repairs corrupt word stamps loaded from disk/cache: drops bad entries,
    // sorts by start, removes overlaps and caps the end at the line duration.
    static void sanitizeWordStamps(QVector<LrcLine> &lines);
    // Some providers drop spaces inside lines ("esnada", "tuvoz"). When the
    // clean text of the track is known, rebuild each line from it: matching
    // by letters-without-spaces is exact and language independent.
    static void restoreSpacesFromPlain(QVector<LrcLine> &lines,
                                       const QString &plain);
    // A line-level disk-cache hit stays open to ONE late upgrade: a word
    // level network candidate that aligns with the video reference replaces
    // the shown lines. Every other late source keeps the anti-flicker rule.
    void maybeUpgradeWorded();
    // Enriched LRC: besides the line timing it has the timing of every
    // word between angle brackets ("<mm:ss.xx>word"). That is what allows
    // the word level karaoke.
    static QVector<LrcLine> parseLrcWords(const QString &text);
    // Does the current lyrics bring word level timings?
    bool hasWordTimings() const;
    // Adopts already built lines (with words) as synced lyrics. The
    // source is kept as a candidate: the ones that arrive later are
    // compared with it and the best aligned one is shown.
    bool adoptWorded(QVector<LrcLine> lines, const QString &source,
                     bool local = false, bool musical = false);
    // Answers kept between listens, keyed by artist and title. A "not
    // found" answer is kept too (for a week), so a song without lyrics
    // does not make the app ask every provider again on every play.
    bool loadFromDiskCache();
    void saveToDiskCache(bool found);
    // True when the current lyrics carry word level timings.
    bool m_worded = false;
    // The word level sources that are on the table (the local cache, the
    // network...) and the one that is being shown.
    QVector<WordedCandidate> m_candidates;
    int m_current = -1;
    // The source that is on screen, as it came (before the alignment
    // moved it) and where it came from.
    QVector<LrcLine> m_wordedRaw;
    QString m_wordedSource;
    bool m_localWorded = false;   // the one on screen is the local cache
    WordedScore m_wordedScore;

    // ---- state published for the desktop (inir widgets) ---------------
    // The app dumps its lyrics state in ~/.local/state/lotus-tune/ so the
    // lock screen and desktop widgets paint EXACTLY the same lyrics, with
    // the same clock and the same sync adjustment:
    //   lyrics.json          -> lines (with words), track meta, offset and
    //                          karaoke mode; it is written on a track, lyrics
    //                          or adjustment change.
    //   lyrics-runtime.json  -> engine position/state with a timestamp;
    //                          every ~1 s while playing and on pause or
    //                          seek.
    // The clock travels here and not through MPRIS because mpv's position
    // is real (microseconds) while the bus one arrives rounded for other
    // cases.
private:
    void publishTrack();          // new track: rewrite both files
    void publishLines();          // resolved lyrics (or discarded): lyrics + meta
    void publishRuntime();        // position/offset/playing on the fly (light)
    void removePublished();       // no lyrics or app gone: delete the files
    // The engine and the publishing beat (position every ~1 s while playing).
    Player *m_engine = nullptr;
    QTimer *m_runtimeBeat = nullptr;
    double m_offset = 0.0;
    bool m_karaoke = true;

    QNetworkAccessManager *m_net = nullptr;
    QString m_trackKey;
    QString m_artist;
    QString m_title;
    QString m_publishedArt;
    QString m_publishedTitle, m_publishedArtist, m_publishedVideoId;
    // (title, artist) pairs tried by the search sources, in order.
    // Candidate 0 keeps the cleaned title and the original artist. A video
    // title that repeats the artist before " - " ("MK - 17 (Lyric Video)")
    // gets a second candidate with the artist from that prefix as the artist
    // and the part after it as the title ("17", "MK"): that is what the
    // word-timing catalogues know.
    struct SearchCandidate {
        QString title;
        QString artist;
    };
    // Variants of (title, artist) tried by the search sources, in order.
    // Extracted so the tests can check them without launching the cascade.
    static QVector<SearchCandidate> buildSearchCandidates(const QString &artist,
                                                          const QString &title);
    // Drops signs that most catalogues do not index ("Nosebleed!" -> "Nosebleed").
    static QString queryText(const QString &s);
    // Test hook: bare title without the "Artist - " prefix or video suffixes.
    static QString cleanTitleForSearch(const QString &title,
                                        const QString &artist = QString());
    QVector<SearchCandidate> m_searchCandidates;
    const SearchCandidate &searchCandidate(int i) const {
        return m_searchCandidates.at(i >= 0 && i < m_searchCandidates.size()
                                        ? i : 0);
    }
    // The exact video being played is tried first; remember which candidate
    // its title-search fallback used so the cascade can continue with it.
    int m_ytmCandidate = 0;
    int m_duration = 0;         // rounded seconds
    // Number of fetch() in flight. Together with m_trackKey it drops any
    // reply from an old request even if the key repeats (e.g. two
    // fetch() in a row for the same track while the duration loaded).
    int m_gen = 0;
    QStringList m_ytmIds;       // candidate videos from YouTube Music
    int m_ytmIdx = 0;           // candidate in progress
    QString m_ytmBrowseId;      // browseId `MPLYt_*` of the current lyrics
    // True when the exact video m_videoId has already been tried and had
    // no lyrics: the title search then works as a fallback (once).
    bool m_exactTried = false;
    // Has NetEase already been asked for the word level timings? (it
    // avoids the loop: NetEase without "klyric" lands here again).
    bool m_neteaseTried = false;
    // Musixmatch: the token lasts ten minutes and it is kept on disk.
    bool m_mxmTried = false;
    bool m_mxmTokenRetried = false;   // one fresh token per fetch, no loop
    bool m_liriqoEnabled = true;
    bool m_offlineOnly = false;
    bool m_translated = false;
    bool m_prefetchOnly = false;
    bool m_partialTranslation = false;
    QString m_translateTo;
    // Bumped when a publish changes the lines, so a translation reply built
    // for the old lines drops itself (notably after a word-level upgrade).
    int m_translationGen = 0;
    QStringList m_fallbackTexts;
    QList<int> m_jinaIndices;
    int m_jinaPending = 0;
    QHash<int, QString> m_fallbackResults;
    int m_fallbackIndex = 0;
    int m_fallbackGen = 0;
    // Which variant of the query is being tried: Musixmatch matches a
    // different song depending on how the artist is written.
    int m_mxmVariant = 0;
    QString m_mxmToken;
    QDateTime m_mxmTokenAt;
    bool m_loading = false;
    // A line-level cache hit sets m_upgradable so one aligned word-level
    // source may still replace the shown lines. Once it does, the flag clears.
    bool m_upgradable = false;
    // On Android, starting all sources at once for every track change made
    // the UI thread stutter (6 searches + alignment + translation in one
    // burst). When true, startSourcesSerial() spreads them over short
    // event-loop turns; each callback also checks the search generation.
    bool m_serialSources = false;
    // Sources answer in parallel. Publish once, after the last one has
    // landed, so the view does not flip from a first answer to a better
    // one a second later.
    QTimer *m_publishTimer = nullptr;
    bool m_publishFailed = false;
    bool m_published = false;
    bool m_hasLyrics = false;
    bool m_hasSynced = false;
    QString m_plain;
    QString m_synced;
    // Body of the LRCLIB `get` answer while the search is compared: its
    // record is one more candidate for the best lyrics.
    QByteArray m_lrclibGet;
    QString m_error;
    QString m_syncSource;       // "ytmusic" | "lrclib" | "netease"
    QString m_plainSource;      // "ytmusic" | "lrclib"
    QVector<LrcLine> m_lines;   // cached and sorted LRC
    // The timed lines of the video being played: the reference the word
    // level timings are aligned with.
    QVector<LrcLine> m_refLines;
    // Sonora lyrics without word level timings: they are only used when
    // the network has nothing better (the network may bring the real
    // karaoke, the local cache usually does not).
    QVector<LrcLine> m_cacheLines;
    QString m_cacheSource;
    // Exact video being played (if the track came from YouTube): it is
    // tried first, before searching again by title.
    QString m_videoId;
};
