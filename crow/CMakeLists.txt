# Crow Files' own version (spec: "Version numbers"): MAJOR.PHASE, plus a
# build number (commits so far) and commit, as the package's pkgver shows.
set(CROW_VERSION "0.7")
set(CROW_BUILD "")
set(CROW_COMMIT "")
find_program(CROW_GIT git)
if(CROW_GIT AND EXISTS "${PROJECT_SOURCE_DIR}/.git")
    execute_process(COMMAND "${CROW_GIT}" -C "${PROJECT_SOURCE_DIR}" rev-list --count HEAD
                    OUTPUT_VARIABLE CROW_BUILD OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
    execute_process(COMMAND "${CROW_GIT}" -C "${PROJECT_SOURCE_DIR}" rev-parse --short HEAD
                    OUTPUT_VARIABLE CROW_COMMIT OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
    # A new commit configures again, so the number stays current.
    if(EXISTS "${PROJECT_SOURCE_DIR}/.git/logs/HEAD")
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${PROJECT_SOURCE_DIR}/.git/logs/HEAD")
    endif()
endif()

# crow-files: everything the fork adds is built from here. The top-level
# CMakeLists.txt (omanta's) only has a one-line add_subdirectory hook.

pkg_check_modules(FUSE3 IMPORTED_TARGET fuse3)

find_package(tomlplusplus 3.4 REQUIRED)

# Shared by the app and crow-thumbd: Qt Core and toml++.
add_library(crow_common STATIC
    common/LocationDetector.cpp
    common/LocationDetector.h
    common/LocationHealth.cpp
    common/LocationHealth.h
    common/LocationsConfig.cpp
    common/LocationsConfig.h
    common/RcloneMountCheck.cpp
    common/RcloneMountCheck.h
)
target_include_directories(crow_common PUBLIC common)
target_compile_definitions(crow_common PUBLIC QT_NO_KEYWORDS)
target_link_libraries(crow_common PUBLIC Qt6::Core tomlplusplus::tomlplusplus)
set_target_properties(crow_common PROPERTIES POSITION_INDEPENDENT_CODE ON AUTOMOC ON)

find_package(Qt6 6.5 REQUIRED COMPONENTS Sql QmlIntegration Network)
find_package(exiv2 REQUIRED) # 0.28 API (Exiv2::Image::UniquePtr)

# crow-thumbd's logic, as a library so the tests drive the real thing.
# omanta's ThumbnailCache is compiled in from src/ unchanged: it pulls in Qt
# Quick (for the image provider class in the same file), but no window or
# QML engine is ever created.
add_library(crow_thumbd_core STATIC
    thumbd/CacheRepair.cpp thumbd/CacheRepair.h
    thumbd/Crawler.cpp thumbd/Crawler.h
    thumbd/DBusApi.cpp thumbd/DBusApi.h
    thumbd/DriveSource.cpp thumbd/DriveSource.h
    thumbd/EmbeddedPreview.cpp thumbd/EmbeddedPreview.h
    thumbd/Index.cpp thumbd/Index.h
    thumbd/JobQueue.cpp thumbd/JobQueue.h
    thumbd/Renderer.cpp thumbd/Renderer.h
    thumbd/Service.cpp thumbd/Service.h
    ${CMAKE_SOURCE_DIR}/src/ThumbnailProvider.cpp
    ${CMAKE_SOURCE_DIR}/src/ThumbnailProvider.h
)
set_target_properties(crow_thumbd_core PROPERTIES AUTOMOC ON)
target_include_directories(crow_thumbd_core PUBLIC thumbd ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(crow_thumbd_core PUBLIC
    crow_common Qt6::Core Qt6::Gui Qt6::Quick Qt6::QmlIntegration Qt6::Sql Qt6::DBus Qt6::Network
    PkgConfig::GIO tomlplusplus::tomlplusplus Exiv2::exiv2lib)

qt_add_executable(crow-thumbd thumbd/main.cpp)
target_compile_definitions(crow-thumbd PRIVATE CROW_VERSION="${CROW_VERSION}")
target_link_libraries(crow-thumbd PRIVATE crow_thumbd_core)
install(TARGETS crow-thumbd RUNTIME DESTINATION bin)

# Starts with the session (systemd), or on first use (D-Bus activation).
configure_file(packaging/crow-thumbd.service.in crow-thumbd.service @ONLY)
configure_file(packaging/io.github.RobbieUK1.CrowFiles.Thumbd.service.in
               io.github.RobbieUK1.CrowFiles.Thumbd.service @ONLY)
install(FILES ${CMAKE_CURRENT_BINARY_DIR}/crow-thumbd.service DESTINATION lib/systemd/user)
install(FILES ${CMAKE_CURRENT_BINARY_DIR}/io.github.RobbieUK1.CrowFiles.Thumbd.service
        DESTINATION share/dbus-1/services)

# The Omarchy bar widget; `crow-files-bar install` links it into the user's
# plugins and places it on the bar (backing up shell.json first).
install(DIRECTORY omarchy-plugin/ DESTINATION share/crow-files/omarchy-plugin)
install(PROGRAMS packaging/crow-files-bar DESTINATION bin)

# crow-github: GitHub projects kept in folders under ~/GitHub (phase 7).
# Qt Core only; talks to GitHub through the gh command.
add_library(crow_github_core STATIC
    github/GithubProjects.cpp
    github/GithubProjects.h
)
target_include_directories(crow_github_core PUBLIC github)
target_link_libraries(crow_github_core PUBLIC crow_common Qt6::Core tomlplusplus::tomlplusplus)
qt_add_executable(crow-github github/main.cpp)
target_link_libraries(crow-github PRIVATE crow_github_core)
install(TARGETS crow-github RUNTIME DESTINATION bin)
configure_file(packaging/crow-github.service.in crow-github.service @ONLY)
install(FILES ${CMAKE_CURRENT_BINARY_DIR}/crow-github.service DESTINATION lib/systemd/user)

# crow-netdrive: permanent network drives in /etc/fstab (phase 8). The helper
# is the only part that runs as root (through pkexec, with its polkit action).
add_library(crow_netdrive_core STATIC netdrive/NetDrives.cpp netdrive/NetDrives.h)
target_include_directories(crow_netdrive_core PUBLIC netdrive)
target_link_libraries(crow_netdrive_core PUBLIC Qt6::Core)
qt_add_executable(crow-netdrive netdrive/main.cpp)
target_link_libraries(crow-netdrive PRIVATE crow_netdrive_core)
install(TARGETS crow-netdrive RUNTIME DESTINATION bin)
qt_add_executable(crow-netdrive-helper netdrive/helper.cpp)
target_link_libraries(crow-netdrive-helper PRIVATE crow_netdrive_core)
install(TARGETS crow-netdrive-helper RUNTIME DESTINATION lib/crow-files)
install(FILES packaging/io.github.robbieuk1.crow-files.netdrive.policy DESTINATION share/polkit-1/actions)

# Test tool only: never installed.
if(FUSE3_FOUND)
    add_executable(crow-slowfs tools/crow-slowfs.cpp)
    target_link_libraries(crow-slowfs PRIVATE PkgConfig::FUSE3)
endif()

if(OMANTA_BUILD_TESTS)
    find_package(Qt6 6.5 REQUIRED COMPONENTS Test)
    function(crow_test name)
        qt_add_executable(${name} ${CMAKE_SOURCE_DIR}/tests/crow/${name}.cpp ${ARGN})
        target_link_libraries(${name} PRIVATE crow_common Qt6::Test)
        add_test(NAME ${name} COMMAND ${name})
        set_tests_properties(${name} PROPERTIES TIMEOUT 120)
    endfunction()

    crow_test(tst_locationdetector)
    crow_test(tst_jobqueue)
    target_link_libraries(tst_jobqueue PRIVATE crow_thumbd_core)
    crow_test(tst_locationsconfig)
    target_link_libraries(tst_locationsconfig PRIVATE crow_thumbd_core)
    crow_test(tst_thumbindex)
    target_link_libraries(tst_thumbindex PRIVATE crow_thumbd_core)
    crow_test(tst_drivesource)
    target_link_libraries(tst_drivesource PRIVATE crow_thumbd_core)
    crow_test(tst_embeddedpreview)
    target_link_libraries(tst_embeddedpreview PRIVATE crow_thumbd_core)
    crow_test(tst_github)
    target_link_libraries(tst_github PRIVATE crow_github_core)
    set_target_properties(tst_github PROPERTIES AUTOMOC ON)
    target_compile_definitions(tst_github PRIVATE CROW_FAKE_GH="${CMAKE_SOURCE_DIR}/tests/crow/fake-gh.sh")
    crow_test(tst_netdrive)
    target_link_libraries(tst_netdrive PRIVATE crow_netdrive_core)
    set_target_properties(tst_netdrive PROPERTIES AUTOMOC ON)
    add_dependencies(tst_netdrive crow-netdrive crow-netdrive-helper)
    target_compile_definitions(tst_netdrive PRIVATE
        CROW_NETDRIVE_BIN="$<TARGET_FILE:crow-netdrive>"
        CROW_NETDRIVE_HELPER_BIN="$<TARGET_FILE:crow-netdrive-helper>")
    crow_test(tst_thumbd)
    target_link_libraries(tst_thumbd PRIVATE crow_thumbd_core)
    find_program(DBUS_RUN_SESSION dbus-run-session)
    if(DBUS_RUN_SESSION)
        add_test(NAME tst_thumbd_cli
                 COMMAND ${DBUS_RUN_SESSION} -- sh ${CMAKE_SOURCE_DIR}/tests/crow/tst_thumbd_cli.sh
                         $<TARGET_FILE:crow-thumbd>)
        set_tests_properties(tst_thumbd_cli PROPERTIES TIMEOUT 60)
    endif()
    if(FUSE3_FOUND)
        foreach(t tst_thumbd tst_embeddedpreview)
            target_compile_definitions(${t} PRIVATE CROW_SLOWFS_BIN="$<TARGET_FILE:crow-slowfs>")
            add_dependencies(${t} crow-slowfs)
        endforeach()
    endif()

    if(FUSE3_FOUND)
        crow_test(tst_slowfs)
        target_compile_definitions(tst_slowfs PRIVATE CROW_SLOWFS_BIN="$<TARGET_FILE:crow-slowfs>")
        add_dependencies(tst_slowfs crow-slowfs)
    endif()
endif()

# The app's side: Drive and NAS thumbnails come from crow-thumbd (linked
# into omanta; hooked in from src/main.cpp and src/ThumbnailProvider.*).
add_library(crow_app STATIC
    app/CrowControl.cpp
    app/CrowControl.h
    app/SettingsBackup.cpp
    app/SettingsBackup.h
    app/Appearance.cpp
    app/Appearance.h
    app/AppHealth.cpp
    app/AppHealth.h
    app/ThumbHandoff.cpp
    app/PortalTheme.cpp
    app/ThumbHandoff.h
    app/FolderMemory.cpp
    app/FolderMemory.h
    app/FolderChanges.cpp
    app/FolderPoller.cpp
    app/GithubFeature.cpp
    app/GithubFeature.h
    app/NetworkDrives.cpp
    app/NetworkDrives.h
    app/MenuLayout.cpp
    app/MenuLayout.h
    app/FolderPoller.h
    app/NetworkFolder.cpp
    app/NetworkFolder.h
    app/NetworkTransfer.cpp
    app/NetworkTransfer.h
    app/QuickStat.cpp
    app/QuickStat.h
    app/SidebarLayout.cpp
    app/SidebarLayout.h
    app/SidebarStatus.cpp
    app/SidebarStatus.h
    app/StallWatch.cpp
    app/StallWatch.h
)
set_target_properties(crow_app PROPERTIES AUTOMOC ON)

target_compile_definitions(crow_app PRIVATE
    CROW_VERSION="${CROW_VERSION}" CROW_BUILD="${CROW_BUILD}" CROW_COMMIT="${CROW_COMMIT}")
target_include_directories(crow_app PUBLIC app ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(crow_app PUBLIC crow_common crow_github_core Qt6::Quick Qt6::DBus PkgConfig::GIO tomlplusplus::tomlplusplus)
target_link_libraries(omanta PRIVATE crow_app)
if(OMANTA_BUILD_TESTS)
    crow_test(tst_appearance)
    target_link_libraries(tst_appearance PRIVATE crow_app)
    set_target_properties(tst_appearance PROPERTIES AUTOMOC ON)
    crow_test(tst_menulayout)
    target_link_libraries(tst_menulayout PRIVATE crow_app)
    set_target_properties(tst_menulayout PROPERTIES AUTOMOC ON)
    crow_test(tst_settingsbackup)
    target_link_libraries(tst_settingsbackup PRIVATE crow_app)
    set_target_properties(tst_settingsbackup PROPERTIES AUTOMOC ON)
    crow_test(tst_crowcontrol)
    target_link_libraries(tst_crowcontrol PRIVATE crow_app)
    set_target_properties(tst_crowcontrol PROPERTIES AUTOMOC ON)
    crow_test(tst_githubfeature)
    target_link_libraries(tst_githubfeature PRIVATE crow_app)
    set_target_properties(tst_githubfeature PROPERTIES AUTOMOC ON)
    crow_test(tst_sidebarlayout)
    target_link_libraries(tst_sidebarlayout PRIVATE crow_app)
    set_target_properties(tst_sidebarlayout PROPERTIES AUTOMOC ON)
    set_tests_properties(tst_appearance PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
endif()
# omanta's own tests compile the hooked files too (src/DirectoryModel.cpp,
# src/Application.cpp, src/Platform.cpp, src/FileEntry.cpp, src/FileOperations*.cpp):
# link the fork's side into each one that does.
set(_omanta_test_targets)
if(TARGET tst_qmlviews)
    list(APPEND _omanta_test_targets tst_qmlviews)
    # crow-files: the GitHub download check runs the real crow-github with a stand-in gh.
    target_compile_definitions(tst_qmlviews PRIVATE CROW_FAKE_GH="${CMAKE_SOURCE_DIR}/tests/crow/fake-gh.sh"
                                                    CROW_GITHUB_BIN="$<TARGET_FILE:crow-github>"
                                                    CROW_FAKE_NETDRIVE="${CMAKE_SOURCE_DIR}/tests/crow/fake-netdrive.sh")
    add_dependencies(tst_qmlviews crow-github)
endif()
if(EXISTS ${CMAKE_SOURCE_DIR}/tests AND OMANTA_BUILD_TESTS)
    get_property(_tests DIRECTORY ${CMAKE_SOURCE_DIR}/tests PROPERTY BUILDSYSTEM_TARGETS)
    list(APPEND _omanta_test_targets ${_tests})
endif()
foreach(_t IN LISTS _omanta_test_targets)
    get_target_property(_srcs ${_t} SOURCES)
    if(_srcs MATCHES "src/(DirectoryModel|Application|Platform|FileEntry|FileOperations|FileOperationWorker|SearchModel)\\.cpp")
        target_link_libraries(${_t} PRIVATE crow_app)
    endif()
endforeach()

if(OMANTA_BUILD_TESTS AND FUSE3_FOUND)
    qt_add_executable(tst_handoff ${CMAKE_SOURCE_DIR}/tests/crow/tst_handoff.cpp
        ${CMAKE_SOURCE_DIR}/src/ThumbnailProvider.cpp ${CMAKE_SOURCE_DIR}/src/ThumbnailProvider.h)
    set_target_properties(tst_handoff PROPERTIES AUTOMOC ON)
    target_link_libraries(tst_handoff PRIVATE crow_app Qt6::Test PkgConfig::GIO)
    target_compile_definitions(tst_handoff PRIVATE CROW_SLOWFS_BIN="$<TARGET_FILE:crow-slowfs>")
    add_dependencies(tst_handoff crow-slowfs crow-thumbd)
    # Only ever inside the sandbox: own cache, a bus that starts nothing.
    add_test(NAME tst_handoff
             COMMAND ${CMAKE_COMMAND} -E env CROW_THUMBD_BIN=$<TARGET_FILE:crow-thumbd>
                     sh ${CMAKE_SOURCE_DIR}/bin/crow-sandbox ${CMAKE_CURRENT_BINARY_DIR}/handoff-sandbox
                     $<TARGET_FILE:tst_handoff>)
    set_tests_properties(tst_handoff PROPERTIES TIMEOUT 120)
endif()

# The freeze check: omanta's path checks and folder model against a frozen
# crow-slowfs mount. Built from the same sources as omanta's own tests.
if(OMANTA_BUILD_TESTS AND FUSE3_FOUND)
    qt_add_executable(tst_nofreeze ${CMAKE_SOURCE_DIR}/tests/crow/tst_nofreeze.cpp
        ${CMAKE_SOURCE_DIR}/src/Location.cpp
        ${CMAKE_SOURCE_DIR}/src/Platform.cpp
        ${CMAKE_SOURCE_DIR}/src/Applications.cpp
        ${CMAKE_SOURCE_DIR}/src/ArchiveEngine.cpp
        ${CMAKE_SOURCE_DIR}/src/DirectoryModel.cpp
        ${CMAKE_SOURCE_DIR}/src/SearchModel.cpp
        ${CMAKE_SOURCE_DIR}/src/FileEntry.cpp
        ${CMAKE_SOURCE_DIR}/src/FileOperations.cpp
        ${CMAKE_SOURCE_DIR}/src/FileOperationWorker.cpp)
    set_target_properties(tst_nofreeze PROPERTIES AUTOMOC ON)
    target_compile_definitions(tst_nofreeze PRIVATE QT_NO_KEYWORDS CROW_SLOWFS_BIN="$<TARGET_FILE:crow-slowfs>")
    target_include_directories(tst_nofreeze PRIVATE ${CMAKE_SOURCE_DIR}/src)
    target_link_libraries(tst_nofreeze PRIVATE crow_app Qt6::Test Qt6::QmlIntegration PkgConfig::GIO
        PkgConfig::LIBARCHIVE PkgConfig::TINYSPARQL)
    add_dependencies(tst_nofreeze crow-slowfs)
    add_test(NAME tst_nofreeze COMMAND tst_nofreeze)
    set_tests_properties(tst_nofreeze PROPERTIES TIMEOUT 120 ENVIRONMENT "GIO_USE_VFS=local;GIO_USE_VOLUME_MONITOR=unix")
endif()

# Network-safe copies: omanta's copy worker against a crow-slowfs mount that
# drops out part-way.
if(OMANTA_BUILD_TESTS AND FUSE3_FOUND)
    qt_add_executable(tst_netcopy ${CMAKE_SOURCE_DIR}/tests/crow/tst_netcopy.cpp
        ${CMAKE_SOURCE_DIR}/src/FileOperationWorker.cpp
        ${CMAKE_SOURCE_DIR}/src/ArchiveEngine.cpp
        ${CMAKE_SOURCE_DIR}/src/Location.cpp)
    set_target_properties(tst_netcopy PROPERTIES AUTOMOC ON)
    target_compile_definitions(tst_netcopy PRIVATE QT_NO_KEYWORDS CROW_SLOWFS_BIN="$<TARGET_FILE:crow-slowfs>")
    target_include_directories(tst_netcopy PRIVATE ${CMAKE_SOURCE_DIR}/src)
    target_link_libraries(tst_netcopy PRIVATE crow_app Qt6::Test PkgConfig::GIO PkgConfig::LIBARCHIVE)
    add_dependencies(tst_netcopy crow-slowfs)
    add_test(NAME tst_netcopy COMMAND tst_netcopy)
    set_tests_properties(tst_netcopy PROPERTIES TIMEOUT 120 ENVIRONMENT "GIO_USE_VFS=local;GIO_USE_VOLUME_MONITOR=unix")
endif()

# crow-files: the installer, in --dry-run mode with stand-in commands.
if(OMANTA_BUILD_TESTS)
    add_test(NAME tst_install COMMAND bash ${CMAKE_SOURCE_DIR}/tests/crow/test_install.sh ${CMAKE_SOURCE_DIR})
endif()

# Every test that runs the app's code reads its look settings from a file in
# the build folder, never ~/.config/crow-files/settings.toml.
if(OMANTA_BUILD_TESTS)
    get_property(_omanta_tests DIRECTORY ${CMAKE_SOURCE_DIR}/tests PROPERTY TESTS)
    foreach(_t IN LISTS _omanta_tests)
        set_property(TEST ${_t} DIRECTORY ${CMAKE_SOURCE_DIR}/tests APPEND PROPERTY ENVIRONMENT
                     "CROW_SETTINGS_FILE=${CMAKE_BINARY_DIR}/test-settings/${_t}.toml"
                     "CROW_MENUS_FILE=${CMAKE_BINARY_DIR}/test-settings/${_t}-menus.toml"
                     "CROW_SIDEBAR_FILE=${CMAKE_BINARY_DIR}/test-settings/${_t}-sidebar.toml"
                     "CROW_LOCATIONS_FILE=${CMAKE_BINARY_DIR}/test-settings/${_t}-locations.toml"
                     "CROW_BACKUP_DIR=${CMAKE_BINARY_DIR}/test-settings/${_t}-backups"
                     "CROW_GITHUB_FILE=${CMAKE_BINARY_DIR}/test-settings/${_t}-github.toml"
                     "CROW_GITHUB_STATE=${CMAKE_BINARY_DIR}/test-settings/${_t}-github-state.json"
                     "CROW_SYSTEMCTL=true")
    endforeach()
    get_property(_crow_tests DIRECTORY PROPERTY TESTS)
    foreach(_t IN LISTS _crow_tests)
        set_property(TEST ${_t} APPEND PROPERTY ENVIRONMENT
                     "CROW_SETTINGS_FILE=${CMAKE_BINARY_DIR}/test-settings/${_t}.toml"
                     "CROW_MENUS_FILE=${CMAKE_BINARY_DIR}/test-settings/${_t}-menus.toml"
                     "CROW_SIDEBAR_FILE=${CMAKE_BINARY_DIR}/test-settings/${_t}-sidebar.toml"
                     "CROW_LOCATIONS_FILE=${CMAKE_BINARY_DIR}/test-settings/${_t}-locations.toml"
                     "CROW_BACKUP_DIR=${CMAKE_BINARY_DIR}/test-settings/${_t}-backups"
                     "CROW_GITHUB_FILE=${CMAKE_BINARY_DIR}/test-settings/${_t}-github.toml"
                     "CROW_GITHUB_STATE=${CMAKE_BINARY_DIR}/test-settings/${_t}-github-state.json"
                     "CROW_SYSTEMCTL=true")
    endforeach()
endif()
