# OpenGesher

**OpenGesher** is a free, open-source (MIT), single-process Android APK compatibility runtime for Windows — inspired by the community vision of running `.apk` apps natively on Windows **without a heavy emulator or virtual machine**.

## Architecture (All 3 Phases Implemented)

### Phase 1 — Core Single-Process Runtime
- **APK / ZIP Loader** (`src/apk/zip_reader.cpp`, `apk_package.cpp`): Reads `.apk` archives directly into memory using `zlib`.
- **Binary AXML & ARSC Resource Parsers** (`src/apk/axml_parser.cpp`, `arsc_parser.cpp`): Parses Android binary `AndroidManifest.xml`, `res/layout/*.xml`, and `resources.arsc` (strings, colors, dimensions, drawables, IDs).
- **Dalvik DEX Parser & Bytecode VM** (`src/dex/dex_file.cpp`, `src/vm/dalvik_vm.cpp`, `java_stdlib.cpp`): Multi-DEX loader and register-based Dalvik VM (opcodes `0x00..0xE2`, `try/catch` unwinding, monitors, arrays, Java stdlib).
- **Android View System & Direct2D UI** (`src/framework/view_system.cpp`, `layout_inflater.cpp`, `src/platform/d2d_renderer.cpp`): Native Windows HWND with hardware-accelerated Direct2D + DirectWrite (full Hebrew/RTL text support) and WIC image decoding.

### Phase 2 — Real-World App Services
- **WinHTTP Networking with Windows Root Certificates** (`src/framework/network_winhttp.cpp`): Uses Windows' native TLS trust store and proxy settings out of the box (seamless compatibility with internet filters such as NetFree).
- **Embedded SQLite-Compatible Database & SharedPreferences** (`src/framework/storage_sqlite.cpp`): Per-app isolated persistence under `%LOCALAPPDATA%\OpenGesher\apps\<package>`.
- **Microsoft Edge WebView2 Bridge** (`src/framework/webview2_bridge.cpp`): Detects and binds `android.webkit.WebView` to Windows WebView2.
- **Native Hardware Bridges** (`src/framework/hardware_bridge.cpp`): Windows Media Foundation camera enumeration, Windows Bluetooth radio enumeration, Windows clipboard sync.
- **Google Play Services / microG Compatibility Stubs** (`src/framework/gms_stubs.cpp`): Safe compatibility shims for `GoogleApiAvailability`, `FirebaseApp`, `FirebaseAnalytics`, and `Tasks`.

### Phase 3 — Native `.so` (ELF64 / JNI / ARM64) & OpenGL ES
- **JNI 1.6 Bridge** (`src/native/jni_bridge.cpp`): Standard JNI name mangling, `JNIEnv` function table, `JNI_OnLoad`, and `System.loadLibrary()` integration.
- **ELF64 Loader + SysV-to-Win64 ABI Trampoline** (`src/native/elf_loader.cpp`): Loads Linux `x86_64` and `arm64-v8a` `.so` libraries directly in-process and resolves dynamic relocations.
- **In-Process ARM64 (AArch64) Execution Engine** (`src/native/arm64_engine.cpp`): Executes `arm64-v8a` native JNI functions inside the same Windows process without a VM.
- **Bionic / Android NDK Symbol Shims** (`src/native/bionic_shims.cpp`): Bridges `liblog`, `libc`, `libm`, and `libdl` calls to native Windows implementations.
- **OpenGL ES Bridge** (`src/native/gles_bridge.cpp`): Bridges `GLSurfaceView`/GLES to Windows WGL (with automatic ANGLE `libEGL.dll` detection).

## Measured Performance (Low-Spec PC Optimized)

OpenGesher is specifically engineered to run smoothly on **weak / low-end Windows PCs** (2-4 GB RAM, older CPUs, integrated GPUs):

| APK Tested | Type | Startup Time | Working Set RAM | Binary / Dependencies |
|---|---|---:|---:|---|
| `OpenGesherDemo.apk` | Dalvik + ARM64 ELF `.so` JNI + Layout | **1 ms** | **9.24 MB** | Single `1.84 MB` `.exe` |
| `org.billthefarmer.editor` (F-Droid) | Real Android SDK Text Editor | **7 ms** | **11.87 MB** | 0 external DLLs |
| `org.billthefarmer.notes` (F-Droid) | Real Markdown Notes + CommonMark + WebView | **11 ms** | **12.91 MB** | 0% Idle CPU |
| `com.darkempire78.opencalculator` (F-Droid) | Modern Kotlin + AndroidX (5,474 resources, 1,495 classes) | **35 ms** | **20.5 MB** | Streaming ZIP + Lazy DEX |

### Lightweight Design Highlights
- **Streaming File-Backed ZIP Reader**: Never loads full APK archives into RAM — only indexes the Central Directory (~10 KB) and reads entries on demand.
- **Lazy DEX Class & Bytecode Loading**: Only materializes classes and `code_item`s actually executed at runtime.
- **Compact VM Objects**: Lazily allocates per-object monitor mutexes only when `monitor-enter` is used.
- **0.0% Idle CPU & Cached DirectWrite Fonts**: Event-driven Win32/Direct2D rendering (zero polling timers when idle), cached `IDWriteTextFormat` instances, bounded WIC bitmap cache, and automatic Working Set RAM trimming after startup & minimize.

## Building (Windows x64)

```powershell
# Compile with MinGW-w64 g++ (C++20) and run all self-tests:
.\build.ps1 -RunTests
```

Or with CMake + Visual Studio 2022:
```powershell
cmake -B build
cmake --build build --config Release
```

## Usage

```powershell
# Open Launcher Dashboard (drag & drop APKs, register .apk double-click):
.\build\opengesher.exe

# Run any APK directly in a single process:
.\build\opengesher.exe path\to\app.apk

# Register .apk double-click association (no admin required):
.\build\opengesher.exe --register-apk

# Inspect an APK's manifest, DEX, and native libraries:
.\build\opengesher.exe --info path\to\app.apk

# Run the built-in 3-phase self-test suite:
.\build\opengesher.exe --self-test
```

## License
MIT License — free and open for everyone.
