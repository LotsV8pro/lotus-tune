#pragma once

// Where the app keeps its files.
//
// On the desktop the paths are the usual XDG ones (and they do not change,
// so the existing configuration and library are kept). On Windows they are
// the ones of the system (%APPDATA% and %LOCALAPPDATA%) and on Android
// they are the private directory of the app, because there is no HOME
// there (and the home of an app is erased when it is uninstalled).

#include <QDir>
#include <QFile>
#include <QStandardPaths>
#include <QString>
#ifdef Q_OS_WIN
#include <QCoreApplication>
#endif
#ifdef Q_OS_ANDROID
#include <QJniObject>
#endif

namespace AppPaths
{

// The configuration (the config.ini and the cookies).
inline QString configDir()
{
#ifdef Q_OS_ANDROID
    return QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
#elif defined(Q_OS_WIN)
    return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation)
           + QStringLiteral("/LotusTune");
#else
    return QDir::homePath() + QStringLiteral("/.config/lotus-tune");
#endif
}

// The state (the library, the published lyrics...).
inline QString stateDir()
{
#ifdef Q_OS_ANDROID
    return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
#elif defined(Q_OS_WIN)
    return QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation)
           + QStringLiteral("/LotusTune");
#else
    return QDir::homePath() + QStringLiteral("/.local/state/lotus-tune");
#endif
}

// The cache (the resolved stream URLs, the Musixmatch token...).
inline QString cacheDir()
{
#ifdef Q_OS_ANDROID
    return QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
#elif defined(Q_OS_WIN)
    return QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation)
           + QStringLiteral("/LotusTune/cache");
#else
    return QDir::homePath() + QStringLiteral("/.cache/lotus-tune");
#endif
}

// The downloaded music.
inline QString downloadDir()
{
#ifdef Q_OS_ANDROID
    return QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
#elif defined(Q_OS_WIN)
    return QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation)
           + QStringLiteral("/LotusTune");
#else
    return QDir::homePath() + QStringLiteral("/.local/share/lotus-tune/descargas");
#endif
}

// The file of the YouTube Music cookies.
inline QString cookiesFile()
{
    return configDir() + QStringLiteral("/cookies.txt");
}

// The file of the configuration.
inline QString configFile()
{
    return configDir() + QStringLiteral("/config.ini");
}

// The file of the library.
inline QString libraryFile()
{
    return stateDir() + QStringLiteral("/library.json");
}

// The Python interpreter that runs the helpers (the catalogue, the login
// and "mis listas"). On Linux it is "python3"; on Windows it is usually
// "python" (or "py -3"). It can be forced with LOTUS_TUNE_PYTHON.
#ifdef Q_OS_ANDROID
// On the phone there is neither python nor yt-dlp: Catalog gets answered by
// the native CLI "libytmcli.so" (src/ytmcli_main.cpp), which behaves the
// same as "python3 ytm_api.py <cmd>" and accepts the yt-dlp flags of the
// list fallbacks. It travels inside the APK's lib directory.
// The directory with the packaged native libs (the CLI is launched as its
// own process: the dynamic linker needs it in LD_LIBRARY_PATH to find the
// Qt libs, which the system would otherwise not search for).
inline QString cliLibDir()
{
    const QJniObject dir = QJniObject::callStaticObjectMethod(
        QStringLiteral("com/lotustuneremote/app/MainActivity")
            .toUtf8().constData(),
        "nativeLibDir",
        "()Ljava/lang/String;");
    if (!dir.isValid())
        return QString();
    return dir.toString();
}

inline QString cliProgram()
{
    const QString d = cliLibDir();
    if (d.isEmpty())
        return QString();
    const QString cli = d + QStringLiteral("/libytmcli.so");
    if (!QFile::exists(cli))
        return QString();
    return cli;
}
#endif

inline QString pythonProgram()
{
#ifdef Q_OS_ANDROID
    const QString cli = cliProgram();
    if (!cli.isEmpty() && QFile::exists(cli))
        return cli;
    // Without the helper the spawn fails exactly like an absent helper:
    // the UI reports the operation as unsupported.
    return QStringLiteral("libytmcli.so");
#endif
    const QString forced = qEnvironmentVariable("LOTUS_TUNE_PYTHON");
    if (!forced.isEmpty())
        return forced;
#ifdef Q_OS_WIN
    // The installer carries its own Python (the embedded package) in a
    // "python" folder next to the .exe: it goes first so the app works on a
    // machine without Python, and with the same version the helpers were
    // tested on.
    const QString bundled =
        QCoreApplication::applicationDirPath()
        + QStringLiteral("/python/python.exe");
    if (QFile::exists(bundled))
        return bundled;
#endif
    for (const QString &name : { QStringLiteral("python3"),
                                QStringLiteral("python"),
                                QStringLiteral("python3.12"),
                                QStringLiteral("python3.11") }) {
        if (!QStandardPaths::findExecutable(name).isEmpty())
            return name;
    }
    return QStringLiteral("python3");
}

// yt-dlp travels next to the .exe in the Windows installer. Using the
// absolute path means playback works even when the installer folder is not
// on PATH (for example after a manual update/copy), instead of leaving the
// resolver hanging before mpv ever gets a stream.
inline QString ytdlpProgram()
{
#ifdef Q_OS_WIN
    const QString bundled =
        QCoreApplication::applicationDirPath() + QStringLiteral("/yt-dlp.exe");
    if (QFile::exists(bundled))
        return bundled;
#endif
    const QString found = QStandardPaths::findExecutable(QStringLiteral("yt-dlp"));
    return found.isEmpty() ? QStringLiteral("yt-dlp") : found;
}

// The arguments that go with it ("py -3" needs the flag).
inline QStringList pythonArgs(const QString &program)
{
    if (program.compare(QStringLiteral("py"), Qt::CaseInsensitive) == 0)
        return { QStringLiteral("-3") };
    return {};
}

// YouTube now signs streams with SABR/PO tokens: yt-dlp needs a JavaScript
// runtime to solve those challenges when there is a signed-in session.
// Windows carries a portable node.exe next to the app so it works on a
// machine with nothing else installed. Linux keeps using the system runtime.
#ifdef Q_OS_WIN
inline QString ytdlpJsRuntime()
{
    const QString node = QDir(QCoreApplication::applicationDirPath())
                             .filePath(QStringLiteral("node.exe"));
    if (!QFile::exists(node))
        return QString();
    return QStringLiteral("node:") + node;
}
#endif

inline QStringList ytdlpJsRuntimeArgs()
{
#ifdef Q_OS_WIN
    const QString runtime = ytdlpJsRuntime();
    if (!runtime.isEmpty())
        return { QStringLiteral("--js-runtimes=") + runtime };
#endif
    return {};
}

// mpv forwards --ytdl-raw-options values to its own yt-dlp, so it needs the
// same switch without the leading dashes.
inline QStringList ytdlpJsRuntimeRawOptions()
{
#ifdef Q_OS_WIN
    const QString runtime = ytdlpJsRuntime();
    if (!runtime.isEmpty())
        return { QStringLiteral("--ytdl-raw-options-append=js-runtimes=") + runtime };
#endif
    return {};
}

} // namespace AppPaths
