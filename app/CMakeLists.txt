# Cross-platform native desktop app (macOS WKWebView, Windows WebView2, Linux WebKitGTK)

# Embed app/web-bridge.js into a generated C++ header so app/web-bridge.js is the single source of truth.
set(PQ_WEB_BRIDGE_JS "${CMAKE_CURRENT_SOURCE_DIR}/web-bridge.js")
set(PQ_WEB_BRIDGE_HEADER "${CMAKE_CURRENT_BINARY_DIR}/generated/web_bridge_embed.hpp")
set(PQ_EMBED_SCRIPT "${CMAKE_CURRENT_BINARY_DIR}/generated/embed_js.cmake")

file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/generated")
file(WRITE "${PQ_EMBED_SCRIPT}" [=[
file(READ "${INPUT}" JS_CONTENT)
set(OUT_CONTENT "#pragma once\nnamespace pq_app {\ninline constexpr const char* kWebBridgeJs = R\"PQ_BRIDGE(\n${JS_CONTENT}\n)PQ_BRIDGE\";\n} // namespace pq_app\n")
file(WRITE "${OUTPUT}" "${OUT_CONTENT}")
]=])

add_custom_command(
    OUTPUT "${PQ_WEB_BRIDGE_HEADER}"
    COMMAND "${CMAKE_COMMAND}"
        "-DINPUT=${PQ_WEB_BRIDGE_JS}"
        "-DOUTPUT=${PQ_WEB_BRIDGE_HEADER}"
        -P "${PQ_EMBED_SCRIPT}"
    DEPENDS "${PQ_WEB_BRIDGE_JS}"
    COMMENT "Embedding app/web-bridge.js into web_bridge_embed.hpp"
)

if(APPLE)
    enable_language(OBJCXX)
    add_executable(pq-desktop MACOSX_BUNDLE
        src/main.cpp
        src/desktop_update.cpp
        src/macos_snapshot.mm
        "${PQ_WEB_BRIDGE_HEADER}"
    )
    set_target_properties(pq-desktop PROPERTIES
        MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_SOURCE_DIR}/Info.plist.in"
        MACOSX_BUNDLE_BUNDLE_NAME "OmniTrade"
        MACOSX_BUNDLE_GUI_IDENTIFIER "com.paretocybernetics.omnitrade"
        MACOSX_BUNDLE_BUNDLE_VERSION "${PROJECT_VERSION}"
        MACOSX_BUNDLE_SHORT_VERSION_STRING "${PROJECT_VERSION}"
    )
elseif(WIN32)
    add_executable(pq-desktop WIN32
        src/main.cpp
        src/desktop_update.cpp
        "${PQ_WEB_BRIDGE_HEADER}"
    )
else()
    add_executable(pq-desktop
        src/main.cpp
        src/desktop_update.cpp
        "${PQ_WEB_BRIDGE_HEADER}"
    )
endif()

target_include_directories(pq-desktop SYSTEM PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/third_party"
)
target_include_directories(pq-desktop PRIVATE
    "${CMAKE_CURRENT_BINARY_DIR}/generated"
    "${CMAKE_SOURCE_DIR}/engine/src"
)

target_link_libraries(pq-desktop PRIVATE pq::engine)

if(APPLE)
    find_library(WEBKIT_FRAMEWORK WebKit REQUIRED)
    find_library(COCOA_FRAMEWORK Cocoa REQUIRED)
    target_link_libraries(pq-desktop PRIVATE
        "${WEBKIT_FRAMEWORK}"
        "${COCOA_FRAMEWORK}"
    )
elseif(WIN32)
    # Locate WebView2 SDK via vcpkg (unofficial-webview2) or NuGet/manual hints.
    find_package(unofficial-webview2 CONFIG QUIET)
    if(TARGET unofficial::webview2::webview2)
        target_link_libraries(pq-desktop PRIVATE unofficial::webview2::webview2)
    else()
        find_path(WEBVIEW2_INCLUDE_DIR
            NAMES WebView2.h
            HINTS
                "$ENV{WEBVIEW2_INCLUDE_DIR}"
                "${WEBVIEW2_ROOT}/build/native/include"
                "${CMAKE_CURRENT_SOURCE_DIR}/third_party/webview2/build/native/include"
        )
        if(CMAKE_SIZEOF_VOID_P EQUAL 8)
            set(_wv2_arch "x64")
        else()
            set(_wv2_arch "x86")
        endif()
        find_library(WEBVIEW2_LOADER_LIB
            NAMES WebView2LoaderStatic WebView2Loader WebView2Loader.dll
            HINTS
                "$ENV{WEBVIEW2_LIB_DIR}"
                "${WEBVIEW2_ROOT}/build/native/${_wv2_arch}"
                "${CMAKE_CURRENT_SOURCE_DIR}/third_party/webview2/build/native/${_wv2_arch}"
        )
        if(NOT WEBVIEW2_INCLUDE_DIR)
            message(FATAL_ERROR
                "WebView2 SDK not found. Install via vcpkg (`vcpkg install webview2`) "
                "or NuGet (`Microsoft.Web.WebView2`) and pass -DWEBVIEW2_ROOT=<path>. "
                "See app/README.md for details.")
        endif()
        target_include_directories(pq-desktop PRIVATE "${WEBVIEW2_INCLUDE_DIR}")
        if(WEBVIEW2_LOADER_LIB)
            target_link_libraries(pq-desktop PRIVATE "${WEBVIEW2_LOADER_LIB}")
        endif()
    endif()
    target_link_libraries(pq-desktop PRIVATE
        advapi32
        ole32
        shell32
        shlwapi
        user32
        version
    )
    if(MSVC)
        target_link_options(pq-desktop PRIVATE /ENTRY:mainCRTStartup)
    endif()
else()
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(WEBKIT2GTK QUIET IMPORTED_TARGET webkit2gtk-4.1)
    if(NOT WEBKIT2GTK_FOUND)
        pkg_check_modules(WEBKIT2GTK REQUIRED IMPORTED_TARGET webkit2gtk-4.0)
    endif()
    target_link_libraries(pq-desktop PRIVATE PkgConfig::WEBKIT2GTK)
endif()

if(MSVC)
    target_compile_options(pq-desktop PRIVATE /W4 /O2)
else()
    target_compile_options(pq-desktop PRIVATE -Wall -Wextra)
endif()

# Product name for the bundle / executable (target name stays internal)
set_target_properties(pq-desktop PROPERTIES OUTPUT_NAME OmniTrade)

if(PQ_BUILD_TESTS)
    add_executable(app_update_tests
        tests/test_desktop_update.cpp
        src/desktop_update.cpp
    )
    target_include_directories(app_update_tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src"
        "${CMAKE_SOURCE_DIR}/engine/src"
    )
    target_link_libraries(app_update_tests PRIVATE pq::engine)
    if(MSVC)
        target_compile_options(app_update_tests PRIVATE /W4 /O2)
    else()
        target_compile_options(app_update_tests PRIVATE -Wall -Wextra)
    endif()
    add_test(NAME app_update_tests COMMAND app_update_tests)
endif()

# Official release builds pin the Developer ID team an in-app update must be signed by:
#   cmake -DOMNITRADE_UPDATE_TEAM_ID=<TEAMID> ...
set(OMNITRADE_UPDATE_TEAM_ID "" CACHE STRING "Apple Developer ID team required for in-app updates")
if(OMNITRADE_UPDATE_TEAM_ID)
    target_compile_definitions(pq-desktop PRIVATE OMNITRADE_UPDATE_TEAM_ID="${OMNITRADE_UPDATE_TEAM_ID}")
endif()
if(OMNITRADE_UPDATE_TEAM_ID AND TARGET app_update_tests)
    target_compile_definitions(app_update_tests PRIVATE OMNITRADE_UPDATE_TEAM_ID="${OMNITRADE_UPDATE_TEAM_ID}")
endif()
