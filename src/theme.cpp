#include "theme.h"
#include "paths.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QJsonDocument>
#include <QJsonObject>
#include <QScreen>
#include <QSettings>
#include <QStandardPaths>
#include <QTextStream>
#include <QTimer>

#include <QDebug>

#ifdef Q_OS_ANDROID
#include <QJniObject>
#endif

static const char *kDefaults[][2] = {
    { "bg", "#0a0a0d" },
    { "surface", "#101014" },
    { "surfaceAlt", "#17171c" },
    { "border", "#26262e" },
    { "borderSubtle", "#1e1e25" },
    { "accent", "#C4A8E2" },
    { "onAccent", "#0a0a0d" },
    { "text", "#f4f4f6" },
    { "textDim", "#8e8e99" },
    { "danger", "#e81123" },
};

#ifdef Q_OS_ANDROID
// Android has no quickshell or CDE palette to mirror: the system accent
// (Material You, tinted from the wallpaper) is read from Java. Returns
// "#rrggbb" or an empty string when the system does not offer one.
static QString androidSystemAccent()
{
    const QJniObject jName = QJniObject::callStaticObjectMethod(
        QStringLiteral("com/lotustuneremote/app/MainActivity")
            .toUtf8().constData(),
        "systemAccentColor",
        "()Ljava/lang/String;");
    if (!jName.isValid())
        return {};
    const QString hex = jName.toString();
    if (hex.size() != 7 || !hex.startsWith('#') || !QColor(hex).isValid())
        return {};
    return hex;
}
#endif

#ifdef Q_OS_ANDROID
// System bar heights in device pixels, straight from the window insets.
static int androidInsetPx(const char *method)
{
    return int(QJniObject::callStaticMethod<jint>(
        "com/lotustuneremote/app/MainActivity", method, "()I"));
}
#endif

AppTheme::AppTheme(QObject *parent) : QObject(parent)
{
    // The visual interface is an app setting, not a palette override: it
    // lives in the same QSettings store AppConfig uses and defaults to
    // "classic" so existing installs keep the interface they had.
    {
        QSettings s(QStringLiteral("lotus-tune"), QStringLiteral("lotus-tune"));
        // Phones start in the Lotus interface: the classic layout felt like
        // a desktop window shrunk to the screen. A style the user already
        // picked is always respected.
#ifdef Q_OS_ANDROID
        const QString defaultStyle = s.contains(QStringLiteral("interfaceStyle"))
                                     ? QStringLiteral("classic")
                                     : QStringLiteral("lotus");
#else
        const QString defaultStyle = QStringLiteral("classic");
#endif
        m_interfaceStyle = s.value(QStringLiteral("interfaceStyle"),
                                   defaultStyle).toString();
        if (m_interfaceStyle != QStringLiteral("lotus"))
            m_interfaceStyle = QStringLiteral("classic");

        m_lotusAccent = s.value(QStringLiteral("lotusAccent"),
                                QStringLiteral("violet")).toString();
        if (m_lotusAccent != QStringLiteral("rose")
            && m_lotusAccent != QStringLiteral("gold")
            && m_lotusAccent != QStringLiteral("blue"))
            m_lotusAccent = QStringLiteral("violet");
    }

    // Only watch EXTERNAL palette files. The app writes its own config.ini
    // on every cfgSet (volume, offset, session...); watching it reloaded the
    // palette on each write, which re-evaluated every QML binding and made
    // the interface lag badly. In-app theme changes already call
    // setInterfaceStyle()/setLotusAccent() directly.
    m_watchFiles = {
        QDir::homePath() + "/.local/state/quickshell/user/generated/app-palette.json",
        QDir::homePath() + "/.local/state/quickshell/user/generated/colors.json",
    };

    // Coalesce the burst of file/directory events a palette regeneration
    // produces (delete + rename + create) into a single reload so we never
    // read a half-written file or reload repeatedly.
    m_debounce = new QTimer(this);
    m_debounce->setSingleShot(true);
    m_debounce->setInterval(80);
    connect(m_debounce, &QTimer::timeout, this, &AppTheme::reload);

    reload();

    // Watch palette + config. If a file does not exist yet, watch its parent
    // directory so creation is picked up too.
    rearmWatch();

    connect(&m_watcher, &QFileSystemWatcher::fileChanged, this, [this](const QString &path) {
        // Atomic replaces (rename, typical of quickshell/matugen) silently drop
        // the inotify watch, so re-establish it before reloading.
        rearmWatch(path);
        scheduleReload();
    });
    connect(&m_watcher, &QFileSystemWatcher::directoryChanged, this, [this](const QString &path) {
        rearmWatch(path);
        scheduleReload();
    });

#ifdef Q_OS_ANDROID
    // The insets do not exist yet when the app starts (the activity is
    // still in onCreate), so they are read again once the window is
    // laid out.
    QTimer::singleShot(400, this, &AppTheme::refreshInsets);
    QTimer::singleShot(1600, this, &AppTheme::refreshInsets);
#endif
}

// Reads the system bars and publishes them in dp (QML works in dp). QML
// gets 0 until the window exists; insetsChanged repaints the layout.
void AppTheme::refreshInsets()
{
    int top = 0;
    int bottom = 0;
#ifdef Q_OS_ANDROID
    const QScreen *scr = QGuiApplication::primaryScreen();
    const qreal dpr = scr ? scr->devicePixelRatio() : 1.0;
    const int topPx = androidInsetPx("insetTopPx");
    const int bottomPx = androidInsetPx("insetBottomPx");
    if (dpr > 0.0) {
        top = qRound(topPx / dpr);
        bottom = qRound(bottomPx / dpr);
    }
#endif
    if (top == m_safeTop && bottom == m_safeBottom)
        return;
    m_safeTop = top;
    m_safeBottom = bottom;
    qInfo() << "[theme] system bars:" << m_safeTop << "/" << m_safeBottom << "dp";
    emit insetsChanged();
}

void AppTheme::setInterfaceStyle(const QString &style)
{
    const QString next = (style == QStringLiteral("lotus"))
                             ? QStringLiteral("lotus")
                             : QStringLiteral("classic");
    if (m_interfaceStyle == next)
        return;
    m_interfaceStyle = next;
    QSettings s(QStringLiteral("lotus-tune"), QStringLiteral("lotus-tune"));
    s.setValue(QStringLiteral("interfaceStyle"), next);
    s.sync();
    // Recompute the palette: the Lotus style uses a violet accent, so the
    // whole interface (not just a few cards) has to be repainted.
    reload();
}

void AppTheme::setLotusAccent(const QString &accent)
{
    const QString next = (accent == QStringLiteral("rose")
                          || accent == QStringLiteral("gold")
                          || accent == QStringLiteral("blue"))
                             ? accent
                             : QStringLiteral("violet");
    if (m_lotusAccent == next)
        return;
    m_lotusAccent = next;
    QSettings s(QStringLiteral("lotus-tune"), QStringLiteral("lotus-tune"));
    s.setValue(QStringLiteral("lotusAccent"), next);
    s.sync();
    reload();
}

void AppTheme::scheduleReload()
{
    // Restart the timer on every event so a burst is handled only once.
    if (m_debounce)
        m_debounce->start();
}

void AppTheme::rearmWatch(const QString &path)
{
    // No path: (re)establish every target watch.
    if (path.isEmpty()) {
        for (const QString &f : m_watchFiles)
            rearmWatch(f);
        return;
    }

    const QFileInfo info(path);

    // A watched directory changed: re-arm every target that lives inside it.
    if (info.isDir()) {
        for (const QString &f : m_watchFiles) {
            if (QFileInfo(f).absolutePath() == path)
                rearmWatch(f);
        }
        if (!m_watcher.directories().contains(path) && QFileInfo::exists(path))
            m_watcher.addPath(path);
        return;
    }

    // The target file itself: drop any stale watch and re-establish it. When
    // the file is momentarily gone during a rename, watch its directory so we
    // notice when it reappears.
    m_watcher.removePath(path);
    if (QFileInfo::exists(path)) {
        m_watcher.addPath(path);
    } else {
        const QString dir = info.absolutePath();
        if (QFileInfo::exists(dir) && !m_watcher.directories().contains(dir))
            m_watcher.addPath(dir);
    }
}

QString AppTheme::pick(const QVariantMap &map, const QStringList &keys,
                       const QString &fallback)
{
    for (const QString &k : keys) {
        const QString v = map.value(k).toString().trimmed();
        if (!v.isEmpty())
            return v;
    }
    return fallback;
}

static void loadJsonFile(const QString &path, QVariantMap &out)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return;
    const QJsonObject obj = QJsonDocument::fromJson(f.readAll()).object();
    for (auto it = obj.begin(); it != obj.end(); ++it)
        out.insert(it.key().toLower(), it.value().toVariant());
}

void AppTheme::loadSystemPalette()
{
    m_sys.clear();
    const QString base = QDir::homePath()
        + "/.local/state/quickshell/user/generated";
    const QString appPal = base + "/app-palette.json";
    const QString matPal = base + "/colors.json";

    if (QFileInfo::exists(appPal)) {
        loadJsonFile(appPal, m_sys);
        m_source = appPal;
    }
    if (m_sys.isEmpty() && QFileInfo::exists(matPal)) {
        loadJsonFile(matPal, m_sys);
        m_source = matPal;
    }
#ifdef Q_OS_ANDROID
    if (m_sys.isEmpty()) {
        // No generated palette on the phone: take the system accent
        // (wallpaper / theme color) from Java so "follow system" is real.
        const QString hex = androidSystemAccent();
        if (!hex.isEmpty()) {
            m_sys.insert(QStringLiteral("app_accent"), hex);
            m_source = QStringLiteral("android system");
        }
    }
#endif
    if (m_sys.isEmpty())
        m_source = QStringLiteral("built-in defaults");
}

void AppTheme::loadOverrides()
{
    m_over.clear();
    m_followSystem = true;

    // config.ini: explicit overrides (the desktop shell writes here).
    QFile f(AppPaths::configFile());
    if (f.open(QIODevice::ReadOnly | QIODevice::Text)) {
        QTextStream in(&f);
        while (!in.atEnd()) {
            const QString line = in.readLine().trimmed();
            if (line.isEmpty() || line.startsWith('#') || line.startsWith(';'))
                continue;
            const int eq = line.indexOf('=');
            if (eq <= 0)
                continue;
            const QString key = line.left(eq).trimmed().toLower();
            const QString val = line.mid(eq + 1).trimmed();
            m_over.insert(key, val);
        }
        f.close();
    }

    // The Settings UI writes the accent through AppConfig (lotus-tune.conf),
    // not config.ini. Read it too, so "Apply" really changes the palette.
    QFile ui(AppPaths::configDir() + QStringLiteral("/lotus-tune.conf"));
    if (ui.open(QIODevice::ReadOnly | QIODevice::Text)) {
        QTextStream ts(&ui);
        while (!ts.atEnd()) {
            const QString line = ts.readLine().trimmed();
            const int eq = line.indexOf(QLatin1Char('='));
            if (eq <= 0)
                continue;
            if (line.left(eq).trimmed().compare(QLatin1String("accent"),
                                                Qt::CaseInsensitive) == 0) {
                const QString accent = line.mid(eq + 1).trimmed();
                if (QColor(accent).isValid())
                    m_over.insert(QStringLiteral("accent"), accent);
                break;
            }
        }
        ui.close();
    }

    // The Lotus interface has its own accent theme. An explicit accent in
    // Settings still wins, so the user can override it. On a light system
    // background the accent must be darker to stay readable.
    if (m_interfaceStyle == QStringLiteral("lotus")
        && !m_over.contains(QStringLiteral("accent"))) {
        const QString sysBg = pick(m_sys,
                                   { QStringLiteral("app_window_bg"),
                                     QStringLiteral("app_background"),
                                     QStringLiteral("background") },
                                   QString());
        const bool light = QColor(sysBg).isValid()
                           && QColor(sysBg).lightness() > 128;
        QString dark, bright;
        if (m_lotusAccent == QStringLiteral("rose")) {
            dark = QStringLiteral("#be185d");
            bright = QStringLiteral("#f472b6");
        } else if (m_lotusAccent == QStringLiteral("gold")) {
            dark = QStringLiteral("#b45309");
            bright = QStringLiteral("#fbbf24");
        } else if (m_lotusAccent == QStringLiteral("blue")) {
            dark = QStringLiteral("#1d4ed8");
            bright = QStringLiteral("#60a5fa");
        } else {
            dark = QStringLiteral("#6d28d9");
            bright = QStringLiteral("#9d7bff");
        }
        m_over.insert(QStringLiteral("accent"), light ? dark : bright);
    }

    m_followSystem = m_over.value(QStringLiteral("followsystem"), QStringLiteral("true"))
                         .toString().compare(QLatin1String("false"), Qt::CaseInsensitive) != 0;
}

void AppTheme::reload()
{
    loadSystemPalette();
    loadOverrides();

    // Comparacion SIN distinguir mayusculas: la tabla esta en camelCase
    // ("surfaceAlt") y resolve() pregunta en minusculas ("surfacealt").
    // Al no encontrarlas, esos cuatro colores salian invalidos (negros) en
    // toda la interfaz: texto secundario ilegible y pildoras negras.
    auto def = [](const char *key) -> QString {
        const QLatin1String want(key);
        for (const auto &kv : kDefaults)
            if (QLatin1String(kv[0]).compare(want, Qt::CaseInsensitive) == 0)
                return QString::fromLatin1(kv[1]);
        return {};
    };
    auto resolve = [&](const char *key, const QStringList &sysKeys) -> QColor {
        const QString over = m_over.value(QString::fromLatin1(key)).toString();
        if (!over.isEmpty())
            return QColor(over);
        if (m_followSystem) {
            const QString v = pick(m_sys, sysKeys, QString());
            if (!v.isEmpty())
                return QColor(v);
        }
        return QColor(def(key));
    };

    m_bg           = resolve("bg",           { "app_window_bg", "app_background", "background" });
    m_surface      = resolve("surface",      { "app_card_bg", "surface_container_low", "surface" });
    m_surfaceAlt   = resolve("surfacealt",   { "app_surface_elevated", "surface_container", "surface_bright" });
    m_border       = resolve("border",       { "app_border", "outline", "outline_variant" });
    m_borderSubtle = resolve("bordersubtle", { "app_border_subtle", "outline_variant" });
    m_accent       = resolve("accent",       { "app_accent", "primary", "surface_tint" });
    m_onAccent     = resolve("onaccent",     { "app_on_accent", "on_primary" });
    m_text         = resolve("text",         { "app_foreground", "on_background", "on_surface" });
    m_textDim      = resolve("textdim",      { "app_subtext", "on_surface_variant" });
    m_danger       = resolve("danger",       { "error", "error_container" });

    m_accentDim = m_accent;
    m_accentDim.setAlpha(0x55);

    qInfo("[theme] style=%s palette loaded: source=%s accent=%s bg=%s followingSystem=%d",
          qPrintable(m_interfaceStyle),
          qPrintable(m_source), qPrintable(m_accent.name(QColor::HexRgb)),
          qPrintable(m_bg.name(QColor::HexRgb)), m_followSystem ? 1 : 0);

    emit paletteChanged();
}
