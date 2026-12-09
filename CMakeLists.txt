cmake_minimum_required(VERSION 3.19)

# No builds inside the source tree. `cmake .` leaves a binary called
# lotus-tune next to the sources, and that copy is the one that ends up being
# opened by mistake (it is what happened with the lyrics: the app that was
# running was a week old). To build:
#   cmake -S . -B build      (or tools/install.sh, which does the same)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_BINARY_DIR)
    message(FATAL_ERROR
        "Compila fuera del arbol de fuentes: cmake -S . -B build\n"
        "Un binario suelto junto al codigo se confunde con el instalado.")
endif()

project(lotus-tune
    VERSION 2.3.10
    DESCRIPTION "Reproductor de música para YouTube Music (Qt 6 / QML)"
    HOMEPAGE_URL "https://github.com/LotsV8pro/lotus-tune"
    LANGUAGES CXX
)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)

# ---------------------------------------------------------------------------
# Platform
#
# The app is a desktop application (Linux, Windows) and the same sources are
# built for Android. The pieces that need the desktop are guarded with
# Q_OS_ANDROID in the code: mpv (the playback engine), yt-dlp (the stream
# resolver), the D-Bus service (MPRIS) and the Discord rich presence.
# ---------------------------------------------------------------------------
option(LOTUS_ANDROID "Build the Android (APK) flavour" OFF)
if(LOTUS_ANDROID)
    set(ANDROID TRUE)
endif()

if(ANDROID)
    # The Android NDK build: no D-Bus and no desktop integrations.
    find_package(Qt6 6.5 REQUIRED COMPONENTS Quick Network Sql Multimedia)
    set(LOTUS_DESKTOP OFF)
else()
    find_package(Qt6 6.5 REQUIRED COMPONENTS Quick Network DBus Sql Multimedia Test)
    set(LOTUS_DESKTOP ON)
endif()

qt_standard_project_setup()


set(LOTUS_SOURCES
    src/main.cpp
    src/roundedart.cpp
    src/roundedart.h
    src/theme.h
    src/theme.cpp
    src/player.h
    src/player.cpp
    src/audiocache.h
    src/errortext.h
    src/audiocache.cpp
    src/catalog.h
    src/catalog.cpp
    src/sources.h
    src/sources.cpp
    src/appconfig.h
    src/appconfig.cpp
    src/lyrics.h
    src/lyrics.cpp
    src/lastfm.h
    src/lastfm.cpp
    src/stubs.h
    src/downloads.h
    src/downloads.cpp
    src/sfx.h
    src/sfx.cpp
    src/perf.h
    src/wash.h
    src/wash.cpp
    src/updates.h
    src/updates.cpp
    src/translator.h
    src/translator.cpp
)

qt_add_executable(lotus-tune ${LOTUS_SOURCES})

if(WIN32)
    # A GUI app, not a console one: without this MSVC links the console
    # subsystem and a black window opens behind the player. The .rc gives the
    # .exe its icon and the version the installer and the user read.
    set_target_properties(lotus-tune PROPERTIES WIN32_EXECUTABLE TRUE)
    set(LOTUS_WIN_FILEVERSION
        "${PROJECT_VERSION_MAJOR},${PROJECT_VERSION_MINOR},${PROJECT_VERSION_PATCH},0")
    set(LOTUS_WIN_ICON
        "${CMAKE_CURRENT_SOURCE_DIR}/packaging/icons/lotus-tune.ico")
    configure_file(
        "${CMAKE_CURRENT_SOURCE_DIR}/packaging/windows/lotus-tune.rc.in"
        "${CMAKE_CURRENT_BINARY_DIR}/lotus-tune.rc"
        @ONLY)
    target_sources(lotus-tune PRIVATE
        "${CMAKE_CURRENT_BINARY_DIR}/lotus-tune.rc")
endif()

# The native catalogue helper for the phone: on Android Catalog runs this
# binary instead of "python3 ytm_api.py" / "yt-dlp" (there is no Python and
# no yt-dlp in an APK). Its name must start with lib…so so the Android
# packaging includes it as an extra native library; it stays a PIE
# EXECUTABLE (Android launches it through QProcess like the python one).
option(LOTUS_TMCLI "Build the ytmcli helper" OFF)
if(ANDROID)
    set(LOTUS_TMCLI ON)
endif()
if(LOTUS_TMCLI)
    add_executable(lotus-ytmcli src/ytmcli_main.cpp)
    target_link_libraries(lotus-ytmcli PRIVATE Qt6::Core Qt6::Network)
    if(ANDROID)
        set_target_properties(lotus-ytmcli PROPERTIES
            OUTPUT_NAME "ytmcli" PREFIX "lib" SUFFIX ".so")
        # The NDK toolchain links executables with -static-libstdc++ (two
        # std-lib entities: the static copy in this binary and the shared
        # libc++_shared.so of the Qt libs) -> at start the locale facets
        # resolve to the wrong copy and libc++ throws std::bad_cast inside
        # std::ios_base::Init. -nostdlib++ (later than the toolchain flag,
        # so it wins) plus an explicit libc++_shared.so make the executable
        # a member of the same std library the Qt libs use.
        target_link_options(lotus-ytmcli PRIVATE -nostdlib++)
        target_include_directories(lotus-ytmcli SYSTEM PRIVATE
            ${CMAKE_SOURCE_DIR}/third_party/openssl)
        # OpenSSL transport. tools/build-android.sh downloads the arm64
        # libraries into the build tree: the helper needs them to link, and
        # Qt needs them at runtime for any HTTPS connection.
        set(OPENSSL_ANDROID_DIR "${CMAKE_BINARY_DIR}/openssl/arm64-v8a"
            CACHE PATH "OpenSSL 3 for Android arm64 (libssl_3.so, libcrypto_3.so)")
        if(NOT EXISTS "${OPENSSL_ANDROID_DIR}/libssl_3.so"
           OR NOT EXISTS "${OPENSSL_ANDROID_DIR}/libcrypto_3.so")
            message(FATAL_ERROR
                "OpenSSL para Android no esta en ${OPENSSL_ANDROID_DIR}.\n"
                "Construye el APK con tools/build-android.sh (lo descarga) o pasa "
                "-DOPENSSL_ANDROID_DIR=<carpeta con libssl_3.so y libcrypto_3.so>.")
        endif()
        target_link_libraries(lotus-ytmcli PRIVATE
            ${OPENSSL_ANDROID_DIR}/libssl_3.so
            ${OPENSSL_ANDROID_DIR}/libcrypto_3.so)
        # Derive the absolute libc++_shared.so path from the toolchain's
        # own bin directory (ANDROID_NDK_ROOT is not always exported).
        get_filename_component(_lotus_ndk_bin "${CMAKE_AR}" DIRECTORY)
        target_link_libraries(lotus-ytmcli PRIVATE
            ${_lotus_ndk_bin}/../sysroot/usr/lib/aarch64-linux-android/libc++_shared.so)
    else()
        set_target_properties(lotus-ytmcli PROPERTIES OUTPUT_NAME "ytmcli")
        # TEMP: force the OpenSSL transport on the host as well for the
        # parity debugging of this build iteration.
        target_compile_definitions(lotus-ytmcli PRIVATE LTM_OSSL)
        target_include_directories(lotus-ytmcli SYSTEM PRIVATE
            ${CMAKE_SOURCE_DIR}/third_party/openssl)
        target_link_libraries(lotus-ytmcli PRIVATE ssl crypto)
    endif()
endif()

# The QML module is the same for desktop and Android: qt_add_qml_module
# embeds it in the binary resources (qmldir + types) and the finalizer
# links the static plugin so loadFromModule("LotusTune", "Main") works
# on both desktop and Android.
qt_add_qml_module(lotus-tune
    URI LotusTune
    VERSION 1.0
    QML_FILES
        qml/Main.qml
        qml/Panel.qml
        qml/Sidebar.qml
        qml/BottomNav.qml
        qml/TopBar.qml
        qml/PlayerBar.qml
        qml/RightPanel.qml
        qml/QueueView.qml
        qml/Glyph.qml
        qml/LikeButton.qml
        qml/LotusMark.qml
        qml/LockedPanel.qml
        qml/theme.js
        qml/HomePage.qml
        qml/ArtImage.qml
        qml/HomeCard.qml
        qml/CoverCard.qml
        qml/RoundedArt.qml
        qml/SearchPage.qml
        qml/ArtistPage.qml
        qml/LibraryPage.qml
        qml/CoverTile.qml
        qml/ContextMenu.qml
        qml/PlaylistEditor.qml
        qml/LyricsView.qml
        qml/FullscreenLyrics.qml
        qml/CinemaLeft.qml
        qml/CinemaTransport.qml
    RESOURCES
        packaging/icons/lotus-tune.svg
)

# ---------------------------------------------------------------------------
# Translations
#
# The strings of the source are Spanish ("es", built in). The rest come from
# i18n/*.ts, compiled to .qm by tools/update-translations.sh and embedded
# here: compiling the app needs no Linguist host tools (the Android and the
# Windows builds get the same files). If a .ts is newer than its .qm the
# build stops: an app that silently shows the old translation is worse than
# one that does not build.
# ---------------------------------------------------------------------------
file(GLOB LOTUS_TS_FILES "${CMAKE_CURRENT_SOURCE_DIR}/i18n/*.ts")
set(LOTUS_QM_FILES)
foreach(ts IN LISTS LOTUS_TS_FILES)
    string(REPLACE ".ts" ".qm" qm "${ts}")
    if(NOT EXISTS "${qm}")
        message(FATAL_ERROR
            "Falta la traduccion compilada de ${ts}.\n"
            "Genera los .qm con:  bash tools/update-translations.sh")
    endif()
    # IS_NEWER_THAN also says yes when the two stamps are the same, and a
    # fresh clone gives every file the same one: the guard then stopped every
    # CI build. A couple of seconds of margin keeps the real case (a .ts
    # edited after its .qm) failing and leaves a checkout alone.
    file(TIMESTAMP "${ts}" ts_time "%s")
    file(TIMESTAMP "${qm}" qm_time "%s")
    math(EXPR qm_lag "${ts_time} - ${qm_time}")
    if(qm_lag GREATER 2)
        message(FATAL_ERROR
            "${qm} es anterior a ${ts}.\n"
            "Genera los .qm con:  bash tools/update-translations.sh")
    endif()
    list(APPEND LOTUS_QM_FILES "${qm}")
endforeach()
if(LOTUS_QM_FILES)
    qt_add_resources(lotus-tune "translations"
        PREFIX "/i18n"
        BASE "${CMAKE_CURRENT_SOURCE_DIR}/i18n"
        FILES ${LOTUS_QM_FILES})
endif()

qt_add_resources(lotus-tune "ui_sounds"
    PREFIX "/sounds"
    BASE "${CMAKE_CURRENT_SOURCE_DIR}/sounds"
    FILES
        sounds/click.wav
        sounds/click_toggle.wav
        sounds/click_play.wav
        sounds/click_like.wav
        sounds/silence.wav
)

# Ship the embedded YT Music login helper and the "mis listas" API helper
# next to the executable.
add_custom_command(TARGET lotus-tune POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_CURRENT_SOURCE_DIR}/tools/ytm_login.py"
        "$<TARGET_FILE_DIR:lotus-tune>/ytm_login.py"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_CURRENT_SOURCE_DIR}/tools/ytm_api.py"
        "$<TARGET_FILE_DIR:lotus-tune>/ytm_api.py"
)

# The Discord rich presence works on Android too (the socket is in the
# abstract namespace there), so it is always built. MPRIS needs D-Bus and
# stays for the desktop only.
target_sources(lotus-tune PRIVATE
    src/discordrpc.h
    src/discordrpc.cpp
    src/discordgateway.h
    src/discordgateway.cpp
)
if(LOTUS_DESKTOP)
    target_sources(lotus-tune PRIVATE
        src/mpris.h
        src/mpris.cpp
    )
endif()

# The version is compiled in so the app can compare it with the one
# published in the repository.
# The Linux updater checks this hash before running the installer fetched
# from master. Deriving it here keeps the check in sync with tools/install.sh:
# a pasted hash went stale the first time the script changed.
# Without this, editing install.sh leaves the compiled hash stale until the
# build directory is deleted: the updater then rejects the new installer.
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/tools/install.sh")
file(SHA256 "${CMAKE_CURRENT_SOURCE_DIR}/tools/install.sh" LOTUS_INSTALL_SHA)
target_compile_definitions(lotus-tune PRIVATE
    LOTUS_TUNE_VERSION="${PROJECT_VERSION}"
    LOTUS_INSTALL_SHA="${LOTUS_INSTALL_SHA}")

# For Android, the QML module must be importable from the source tree
# (the APK does not embed the module by default). We add the QML import
# path as a CMake property so that the "LotusTune" module can be found.

target_link_libraries(lotus-tune PRIVATE
    Qt6::Quick
    Qt6::Network
    Qt6::Sql
    Qt6::Multimedia
    Qt6::Qml
)

# On Android the executable is packaged as an APK: the Gradle project of
# the app (manifest, activity, resources) lives in android/. The
# finalization (which also links the static QML plugin so
# loadFromModule("LotusTune", "Main") resolves types) is already done
# automatically at the end of the directory scope - calling it manually
# here runs it twice and skips qt_import_qml_plugins.
if(ANDROID)
    set_property(TARGET lotus-tune PROPERTY
        QT_ANDROID_PACKAGE_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/android")
    # versionCode and versionName of the APK come from the project version.
    # They used to be edited by hand in android/build.gradle and were left
    # behind (2.0.6 with the app already on 2.0.7), and Android only installs
    # an update whose versionCode is higher. Derived, not written twice.
    math(EXPR LOTUS_ANDROID_VERSION_CODE
        "${PROJECT_VERSION_MAJOR} * 10000 + ${PROJECT_VERSION_MINOR} * 100 + ${PROJECT_VERSION_PATCH}")
    set_target_properties(lotus-tune PROPERTIES
        QT_ANDROID_VERSION_CODE ${LOTUS_ANDROID_VERSION_CODE}
        QT_ANDROID_VERSION_NAME "${PROJECT_VERSION}")
endif()
if(LOTUS_DESKTOP)
    target_link_libraries(lotus-tune PRIVATE Qt6::DBus)
endif()

# ---------------------------------------------------------------------------
# Install (Linux / Windows)
# ---------------------------------------------------------------------------
if(NOT ANDROID)
    # On Android the executable is packaged by Gradle (it is a library
    # there, so the install rules do not apply).
    install(TARGETS lotus-tune RUNTIME DESTINATION bin)
    install(PROGRAMS
            "${CMAKE_CURRENT_SOURCE_DIR}/tools/ytm_login.py"
            "${CMAKE_CURRENT_SOURCE_DIR}/tools/ytm_api.py"
        DESTINATION bin)
endif()
if(NOT ANDROID)
    # The entry of the menu has to launch THIS binary. `Exec=lotus-tune` goes
    # through the PATH, and an older copy (a distro package in /usr/bin, a
    # binary left in the source tree) can end up being the one that opens: the
    # full path of the installed binary is written instead.
    set(LOTUS_EXEC "${CMAKE_INSTALL_PREFIX}/bin/lotus-tune")
    if(CMAKE_INSTALL_FULL_BINDIR)
        set(LOTUS_EXEC "${CMAKE_INSTALL_FULL_BINDIR}/lotus-tune")
    endif()
    configure_file(
        "${CMAKE_CURRENT_SOURCE_DIR}/packaging/lotus-tune.desktop.in"
        "${CMAKE_CURRENT_BINARY_DIR}/lotus-tune.desktop"
        @ONLY)
    install(FILES
            "${CMAKE_CURRENT_BINARY_DIR}/lotus-tune.desktop"
        DESTINATION share/applications)
install(FILES
        "${CMAKE_CURRENT_SOURCE_DIR}/packaging/icons/lotus-tune.svg"
    DESTINATION share/icons/hicolor/scalable/apps)
install(FILES
        "${CMAKE_CURRENT_SOURCE_DIR}/packaging/lotus-tune.metainfo.xml"
    DESTINATION share/metainfo)
install(FILES
        "${CMAKE_CURRENT_SOURCE_DIR}/README.md"
    DESTINATION share/doc/lotus-tune
    OPTIONAL)
endif()

# ---------------------------------------------------------------------------
# Tests
# ---------------------------------------------------------------------------
enable_testing()
if(NOT ANDROID)
# The test module does not exist for Android.
add_executable(lotus-tune-tests
    tests/test_all.cpp
    src/downloads.cpp
    src/player.cpp
    src/audiocache.cpp
    src/appconfig.cpp
    src/sources.cpp
    src/lyrics.cpp
    src/catalog.cpp
    src/updates.cpp
    src/theme.cpp
)
target_include_directories(lotus-tune-tests PRIVATE src)
target_compile_definitions(lotus-tune-tests PRIVATE
    LOTUS_INSTALL_SHA="${LOTUS_INSTALL_SHA}"
    LOTUS_INSTALL_PATH="${CMAKE_CURRENT_SOURCE_DIR}/tools/install.sh")
target_link_libraries(lotus-tune-tests PRIVATE
    Qt6::Core
    Qt6::Gui
    Qt6::Network
    Qt6::Sql
    Qt6::Test
)
add_test(NAME AllTests COMMAND lotus-tune-tests)
# QTEST_MAIN crea un QApplication (QtGui): en un runner sin X/Wayland el
# plugin xcb no puede arrancar y el test aborta antes de ejecutarse. Con
# `offscreen` corre en cualquier sitio (CI incluida) y no necesita pantalla.
set_tests_properties(AllTests PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
endif()

# ---------------------------------------------------------------------------
# Packaging (CPack): .deb, .rpm, .AppImage, .exe (NSIS) and .zip
# ---------------------------------------------------------------------------
set(CPACK_PACKAGE_NAME "lotus-tune")
set(CPACK_PACKAGE_VENDOR "LotsV8pro")
set(CPACK_PACKAGE_CONTACT "LotsV8pro <lotsv8pro@users.noreply.github.com>")
set(CPACK_DEBIAN_PACKAGE_MAINTAINER "LotsV8pro")
set(CPACK_PACKAGE_VERSION "${PROJECT_VERSION}")
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "${PROJECT_DESCRIPTION}")
set(CPACK_PACKAGE_HOMEPAGE_URL "${PROJECT_HOMEPAGE_URL}")
set(CPACK_PACKAGE_INSTALL_DIRECTORY "LotusTune")
set(CPACK_RESOURCE_FILE_LICENSE "${CMAKE_CURRENT_SOURCE_DIR}/LICENSE")
set(CPACK_DEBIAN_PACKAGE_SECTION "audio")
set(CPACK_DEBIAN_PACKAGE_SHLIBDEPS ON)
set(CPACK_DEBIAN_PACKAGE_DEPENDS "libqt6quick6, libqt6network6, libqt6sql6, libqt6multimedia6, qt6-qpa-plugins, mpv, yt-dlp, python3")
set(CPACK_DEBIAN_FILE_NAME DEB-DEFAULT)
set(CPACK_RPM_PACKAGE_GROUP "Applications/Multimedia")
set(CPACK_RPM_PACKAGE_LICENSE "MIT")
set(CPACK_RPM_FILE_NAME RPM-DEFAULT)
set(CPACK_RPM_PACKAGE_SUGGESTS "mpv yt-dlp python3")
set(CPACK_GENERATOR "TGZ")
if(NOT ANDROID)
    set(CPACK_GENERATOR "DEB;RPM;TGZ")
endif()
include(CPack)
