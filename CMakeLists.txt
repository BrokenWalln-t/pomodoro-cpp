cmake_minimum_required(VERSION 3.20)
project(Pomodoro VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# ====== Find WebView2 ======
# WebView2 is part of Windows SDK or can be installed via NuGet.
# We use the static-link approach: link WebView2LoaderStatic.lib
# which ships with the WebView2 SDK NuGet package.
#
# Option 1: Set WEBVIEW2_SDK to the NuGet package path
# Option 2: Let CMake auto-find via vcpkg or system path
if(NOT DEFINED WEBVIEW2_SDK)
    # Try common locations
    set(WEBVIEW2_PATHS
        "${CMAKE_SOURCE_DIR}/packages/Microsoft.Web.WebView2.1.0.3065.39/build/native"
        "C:/Program Files/Microsoft/WebView2"
    )
    foreach(p ${WEBVIEW2_PATHS})
        if(EXISTS "${p}/x64/WebView2LoaderStatic.lib")
            set(WEBVIEW2_SDK "${p}")
            message(STATUS "Found WebView2 at: ${WEBVIEW2_SDK}")
            break()
        endif()
    endforeach()
endif()

if(NOT WEBVIEW2_SDK)
    message(FATAL_ERROR
        "WebView2 SDK not found!\n"
        "Install via NuGet:\n"
        "  nuget install Microsoft.Web.WebView2 -Version 1.0.2903.40\n"
        "Or set WEBVIEW2_SDK path:\n"
        "  cmake -DWEBVIEW2_SDK=path/to/WebView2/build/native/x64 ..."
    )
endif()

# ====== Source files ======
file(GLOB SRC_FILES src/*.cpp)

add_executable(pomodoro WIN32 ${SRC_FILES})

target_include_directories(pomodoro PRIVATE
    ${CMAKE_SOURCE_DIR}/src
    ${WEBVIEW2_SDK}/include
)

target_link_libraries(pomodoro PRIVATE
    ${WEBVIEW2_SDK}/x64/WebView2LoaderStatic.lib
    user32 gdi32 ole32 oleaut32 shell32 comctl32
    Shlwapi version WindowsApp
)

# /MT for static CRT (no VC Runtime dependency)
if(MSVC)
    set_property(TARGET pomodoro PROPERTY
        MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    target_compile_options(pomodoro PRIVATE /W3 /utf-8)
endif()

# Embed icon
target_sources(pomodoro PRIVATE resources/app.rc)

# ====== Copy assets next to exe ======
add_custom_command(TARGET pomodoro POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${CMAKE_SOURCE_DIR}/www" "$<TARGET_FILE_DIR:pomodoro>/www"
    COMMENT "Copying www/ assets to output directory"
)

message(STATUS "Build type: ${CMAKE_BUILD_TYPE}")
message(STATUS "Output: $<TARGET_FILE:pomodoro>")
