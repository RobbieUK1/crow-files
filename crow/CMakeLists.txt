# crow-files: everything the fork adds is built from here. The top-level
# CMakeLists.txt (omanta's) only has a one-line add_subdirectory hook.

pkg_check_modules(FUSE3 IMPORTED_TARGET fuse3)

# Shared by the app and crow-thumbd: Qt Core only.
add_library(crow_common STATIC
    common/LocationDetector.cpp
    common/LocationDetector.h
)
target_include_directories(crow_common PUBLIC common)
target_compile_definitions(crow_common PUBLIC QT_NO_KEYWORDS)
target_link_libraries(crow_common PUBLIC Qt6::Core)
set_target_properties(crow_common PROPERTIES POSITION_INDEPENDENT_CODE ON)

qt_add_executable(crow-thumbd thumbd/main.cpp)
target_compile_definitions(crow-thumbd PRIVATE CROW_VERSION="${PROJECT_VERSION}")
target_link_libraries(crow-thumbd PRIVATE crow_common)
install(TARGETS crow-thumbd RUNTIME DESTINATION bin)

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

    if(FUSE3_FOUND)
        crow_test(tst_slowfs)
        target_compile_definitions(tst_slowfs PRIVATE CROW_SLOWFS_BIN="$<TARGET_FILE:crow-slowfs>")
        add_dependencies(tst_slowfs crow-slowfs)
    endif()
endif()
