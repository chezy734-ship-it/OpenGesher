cmake_minimum_required(VERSION 3.20)
project(OpenGesher VERSION 0.3.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(SOURCES
    src/main.cpp
    src/apk/zip_reader.cpp
    src/apk/axml_parser.cpp
    src/apk/arsc_parser.cpp
    src/apk/apk_package.cpp
    src/dex/dex_file.cpp
    src/vm/dalvik_vm.cpp
    src/vm/java_stdlib.cpp
    src/framework/android_framework.cpp
    src/framework/view_system.cpp
    src/framework/layout_inflater.cpp
    src/framework/storage_sqlite.cpp
    src/framework/network_winhttp.cpp
    src/framework/webview2_bridge.cpp
    src/framework/hardware_bridge.cpp
    src/framework/gms_stubs.cpp
    src/native/jni_bridge.cpp
    src/native/elf_loader.cpp
    src/native/bionic_shims.cpp
    src/native/arm64_engine.cpp
    src/native/gles_bridge.cpp
    src/platform/win32_window.cpp
    src/platform/d2d_renderer.cpp
    src/platform/shell_integration.cpp
    src/platform/launcher_dashboard.cpp
)

add_executable(opengesher ${SOURCES})
target_include_directories(opengesher PRIVATE include)
target_compile_definitions(opengesher PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX OPENGESHER_VERSION="0.1.0")

if(MINGW)
    target_link_libraries(opengesher PRIVATE
        d2d1 dwrite windowscodecs winhttp opengl32 ole32 oleaut32 uuid
        shell32 shlwapi comctl32 comdlg32 gdi32 user32 advapi32
        mfplat mf mfreadwrite mfuuid bthprops wlanapi iphlpapi ws2_32 winmm psapi
    )
    target_link_options(opengesher PRIVATE -static-libgcc -static-libstdc++ -Wl,--gc-sections -s)
elseif(MSVC)
    target_link_libraries(opengesher PRIVATE
        d2d1 dwrite windowscodecs winhttp opengl32 ole32 oleaut32 uuid
        shell32 shlwapi comctl32 comdlg32 gdi32 user32 advapi32
        mfplat mf mfreadwrite mfuuid bthprops wlanapi iphlpapi ws2_32 winmm psapi
    )
endif()
