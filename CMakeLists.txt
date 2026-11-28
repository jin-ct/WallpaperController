cmake_minimum_required(VERSION 3.20)

project(WallpaperController VERSION 1.1.2 LANGUAGES CXX RC)

if(NOT MSVC)
    message(FATAL_ERROR "WallpaperController requires the Microsoft C++ compiler (MSVC).")
endif()

add_executable(WallpaperController WIN32
    src/main.cpp
    src/app.cpp
    src/app.h
    src/config.cpp
    src/config.h
    src/date_matcher.cpp
    src/date_matcher.h
    src/image_engine.cpp
    src/image_engine.h
    src/logger.cpp
    src/logger.h
    src/network.cpp
    src/network.h
    src/storage.cpp
    src/storage.h
    src/util.cpp
    src/util.h
    resources/app.manifest
    resources/app.rc
)

target_compile_features(WallpaperController PRIVATE cxx_std_20)
target_include_directories(WallpaperController PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_CURRENT_SOURCE_DIR}/resources"
)
target_compile_definitions(WallpaperController PRIVATE
    UNICODE
    _UNICODE
    NOMINMAX
    WIN32_LEAN_AND_MEAN
    WINVER=0x0601
    _WIN32_WINNT=0x0601
    NTDDI_VERSION=0x06010000
)
target_compile_options(WallpaperController PRIVATE
    /utf-8
    /W4
    /permissive-
    /EHsc
    /Zc:__cplusplus
)

# A statically linked C runtime keeps deployment to one executable.
set_property(TARGET WallpaperController PROPERTY
    MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

target_link_libraries(WallpaperController PRIVATE
    comctl32
    comdlg32
    dwmapi
    gdiplus
    ole32
    shell32
    shlwapi
    user32
    uxtheme
    winhttp
)

# The manifest is embedded by resources/app.rc. Avoid a second generated manifest.
target_link_options(WallpaperController PRIVATE
    /MANIFEST:NO
    /SUBSYSTEM:WINDOWS,6.01
)

set_target_properties(WallpaperController PROPERTIES
    OUTPUT_NAME "WallpaperController"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
)

install(TARGETS WallpaperController RUNTIME DESTINATION .)

include(CTest)
if(BUILD_TESTING)
    add_executable(WallpaperControllerCoreTests
        tests/core_tests.cpp
        src/config.cpp
        src/date_matcher.cpp
        src/image_engine.cpp
        src/logger.cpp
        src/storage.cpp
        src/util.cpp
    )
    target_compile_features(WallpaperControllerCoreTests PRIVATE cxx_std_20)
    target_include_directories(WallpaperControllerCoreTests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src"
    )
    target_compile_definitions(WallpaperControllerCoreTests PRIVATE
        UNICODE
        _UNICODE
        NOMINMAX
        WIN32_LEAN_AND_MEAN
        WINVER=0x0601
        _WIN32_WINNT=0x0601
        NTDDI_VERSION=0x06010000
    )
    target_compile_options(WallpaperControllerCoreTests PRIVATE
        /utf-8
        /W4
        /permissive-
        /EHsc
        /Zc:__cplusplus
    )
    set_property(TARGET WallpaperControllerCoreTests PROPERTY
        MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    target_link_libraries(WallpaperControllerCoreTests PRIVATE
        gdiplus
        shell32
        user32
    )
    set_target_properties(WallpaperControllerCoreTests PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests"
    )
    add_test(NAME core_tests COMMAND WallpaperControllerCoreTests)

    add_executable(WallpaperControllerNetworkSmoke
        tests/network_smoke.cpp
        src/network.cpp
        src/util.cpp
    )
    target_compile_features(WallpaperControllerNetworkSmoke PRIVATE cxx_std_20)
    target_compile_definitions(WallpaperControllerNetworkSmoke PRIVATE
        UNICODE
        _UNICODE
        NOMINMAX
        WIN32_LEAN_AND_MEAN
        WINVER=0x0601
        _WIN32_WINNT=0x0601
        NTDDI_VERSION=0x06010000
    )
    target_compile_options(WallpaperControllerNetworkSmoke PRIVATE
        /utf-8
        /W4
        /permissive-
        /EHsc
    )
    target_include_directories(WallpaperControllerNetworkSmoke PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src"
    )
    set_property(TARGET WallpaperControllerNetworkSmoke PROPERTY
        MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    target_link_libraries(WallpaperControllerNetworkSmoke PRIVATE
        user32
        winhttp
    )
    set_target_properties(WallpaperControllerNetworkSmoke PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests"
    )
endif()
