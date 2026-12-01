<div align="center">

# 🚀 ShvungUp (שוונג-אפ)

### Single-Process, Zero-Emulator Android APK Compatibility Runtime for Windows

**מריץ אפליקציות אנדרואיד בשוונג — בחינם, קוד פתוח (MIT), קל משקל ומותאם גם למחשבים חלשים!**

[![License: MIT](https://img.shields.io/badge/License-MIT-2563EB.svg?style=for-the-badge)](LICENSE)
[![Language: C++20](https://img.shields.io/badge/C%2B%2B-20-00599C.svg?style=for-the-badge&logo=cplusplus&logoColor=white)](CMakeLists.txt)
[![Platform: Windows x64](https://img.shields.io/badge/Platform-Windows%20x64-0078D6.svg?style=for-the-badge&logo=windows&logoColor=white)](https://github.com/chezy734-ship-it/ShvungUp/releases)
[![Release](https://img.shields.io/badge/Release-v0.5.1-059669.svg?style=for-the-badge)](https://github.com/chezy734-ship-it/ShvungUp/releases/tag/v0.5.1)
[![Portable ZIP](https://img.shields.io/badge/Portable%20ZIP-0.90%20MB-7C3AED.svg?style=for-the-badge)](https://github.com/chezy734-ship-it/ShvungUp/releases/tag/v0.5.1)

[⬇️ Download v0.5.1](https://github.com/chezy734-ship-it/ShvungUp/releases/tag/v0.5.1) •
[🏗️ Architecture](#-architecture) •
[⚡ Benchmarks](#-measured-performance) •
[🚀 Quick Start](#-quick-start) •
[🗺️ Roadmap](#️-roadmap) •
[🇮🇱 עברית](#-בקצרה-בעברית)

</div>

---

## ✨ What is ShvungUp?

**ShvungUp** is a free, open-source (**MIT**) Android compatibility layer for Windows written from scratch in native **C++20**.

Instead of booting a heavy virtual machine, Linux kernel, and full Android OS in the background (like BlueStacks, Nox, or WSA), ShvungUp loads an `.apk` file directly inside **one single Windows process** (`shvungup.exe`) and translates Android bytecode, layouts, networking, storage, graphics, and native `.so` calls directly into native Windows APIs.

### ShvungUp vs. Traditional Android Emulators

| Feature | 🌉 ShvungUp | 🖥️ Traditional Emulators (BlueStacks / WSA) |
|---|---|---|
| **Architecture** | Single native Windows process (translation layer) | Full Virtual Machine + Linux Kernel + Android OS |
| **Download / Binary Size** | **0.70 MB ZIP** (`1.86 MB` standalone `.exe`, 0 external DLLs) | 500 MB – 2 GB+ |
| **Startup Time** | **1 ms – 40 ms** | 15 – 45 seconds |
| **RAM Usage (Headless / Active)** | **10 – 52 MB** | 1,500 – 4,000 MB+ |
| **Idle CPU Usage** | **0.0%** (event-driven Win32/Direct2D rendering) | 3% – 15% constant background VM overhead |
| **TLS / Internet Filters** | Native **Windows Root CA Certificates** via WinHTTP (NetFree / corporate proxy friendly) | Separate Android cert store (often breaks on filtered networks) |
| **Low-Spec PC Friendly** | Designed for 2–4 GB RAM PCs & integrated GPUs | Requires virtualization (VT-x/Hyper-V) & 8–16 GB RAM |
| **License & Pricing** | **100% Free & Open Source (MIT)** | Closed-source / ads / paid tiers |

---

## 🏗️ Architecture

```mermaid
flowchart TD
    APK["📦 Android .apk Archive"] --> ZIP["Streaming File-Backed ZIP Reader<br/>(Zero full-file RAM load)"]
    ZIP --> AXML["AXML & ARSC Parsers<br/>(Manifest, Layouts, Resources)"]
    ZIP --> DEX["Lazy DEX Loader<br/>(Multi-DEX, on-demand bytecode)"]
    ZIP --> ELF["ELF64 Loader<br/>(x86_64 & arm64-v8a .so)"]

    DEX --> VM["⚙️ Dalvik Register VM + Java Stdlib"]
    AXML --> INFLATER["📐 LayoutInflater & ViewNode Tree<br/>(ViewBinding, AppCompat, TableLayout, include)"]

    VM <--> FW["🧩 Android Framework Shims<br/>(Activity, Context, SharedPrefs, SQLite, GMS/microG)"]
    FW --> INFLATER
    INFLATER --> D2D["🎨 Direct2D / DirectWrite / WIC<br/>(Hardware GPU + WARP fallback, full Hebrew/RTL)"]

    FW --> NET["🌐 WinHTTP (Windows Root Certs)"]
    FW --> WV2["🧭 Edge WebView2 COM Bridge"]
    FW --> HW["📷 Media Foundation / Bluetooth / Clipboard / DPAPI"]

    VM <--> JNI["🔗 JNI 1.6 Bridge"]
    JNI <--> ELF
    ELF --> X64["x86_64 SysV ↔ Win64 Trampoline"]
    ELF --> ARM64["In-Process ARM64 Engine<br/>(Integer + FP V0..V31)"]
    ELF <--> BIONIC["Bionic / POSIX-to-Win32 Shims<br/>(mmap, TlsAlloc, clock_gettime, liblog)"]
    FW --> GLES["🎮 ANGLE (D3D11) / WGL OpenGL ES"]
```

---

## 🧩 Implemented Capabilities (Phases 1 – 3)

### Phase 1 — Core Single-Process Runtime
- **Streaming ZIP & RFC 1951 DEFLATE** ([`src/apk/zip_reader.cpp`](src/apk/zip_reader.cpp)): Zero external dependencies; indexes only the Central Directory and reads entries on demand.
- **Binary AXML & `resources.arsc` Parsers** ([`src/apk/axml_parser.cpp`](src/apk/axml_parser.cpp), [`src/apk/arsc_parser.cpp`](src/apk/arsc_parser.cpp)): Full binary XML & resource table resolution (strings, colors, dimensions, IDs, styles, arrays, shortened `aapt2` paths).
- **Lazy Multi-DEX Parser & Dalvik VM** ([`src/dex/dex_file.cpp`](src/dex/dex_file.cpp), [`src/vm/dalvik_vm.cpp`](src/vm/dalvik_vm.cpp), [`src/vm/java_stdlib.cpp`](src/vm/java_stdlib.cpp)): Opcodes `0x00..0xE2`, `try/catch` unwinding, transitive interface checks, lazy monitor allocation, Java stdlib (`Enum`, `WeakReference`, `Pattern`/`Matcher`, type-preserving `HashMap`, `Collections`, `concurrent`, `DecimalFormatSymbols`, `Locale`).
- **View System, AppCompat & Direct2D UI** ([`src/framework/view_system.cpp`](src/framework/view_system.cpp), [`src/framework/layout_inflater.cpp`](src/framework/layout_inflater.cpp), [`src/platform/d2d_renderer.cpp`](src/platform/d2d_renderer.cpp)): Supports `ViewBinding`, `<include>`, `TableLayout`/`TableRow`, custom `View` subclasses, `TypedArray` theme resolution, cached `IDWriteTextFormat`, full Hebrew/RTL text shaping, WIC bitmaps, and floating `Toast` overlays.

### Phase 2 — Real-World App Services
- **WinHTTP with Native Windows Root Certificates** ([`src/framework/network_winhttp.cpp`](src/framework/network_winhttp.cpp)): Inherits system proxies and root CAs automatically.
- **Per-App Isolated Persistence** ([`src/framework/storage_sqlite.cpp`](src/framework/storage_sqlite.cpp)): Embedded SQLite-compatible relational engine (`CREATE TABLE`, `INSERT`, `SELECT`, `WHERE`, `DELETE`, `DROP`) and `SharedPreferences` stored under `%LOCALAPPDATA%\ShvungUp\apps\<package>\`.
- **Microsoft Edge WebView2 COM Bridge** ([`src/framework/webview2_bridge.cpp`](src/framework/webview2_bridge.cpp)): ABI-compatible `ICoreWebView2Environment` / `ICoreWebView2Controller` / `ICoreWebView2` interfaces with dynamic `WebView2Loader.dll` support.
- **Windows Connectivity & Hardware Control Panel** ([`src/framework/hardware_bridge.cpp`](src/framework/hardware_bridge.cpp), [`src/platform/launcher_dashboard.cpp`](src/platform/launcher_dashboard.cpp)):
  - Live **Wi-Fi (`WifiManager`/`WlanApi`)** network scanner, SSID/signal/IPv4 status, and **`ConnectivityManager`**.
  - Live **Bluetooth (`BluetoothAdapter`/`BluetoothDevice`)** radio & paired device discovery + one-click Windows Bluetooth/Wi-Fi Settings shortcuts.
  - Live **Camera (`Camera2` / Media Foundation)**, **Audio (`AudioManager` / WinMM volume)**, **Battery (`BatteryManager`)**, **Clipboard**, and persistent per-device ON/OFF privacy switches in the Dashboard.
- **Built-in `microG`-Compatible Google Services Bridge** ([`src/framework/gms_stubs.cpp`](src/framework/gms_stubs.cpp)):
  - Includes `GoogleApiAvailability` (with an ON/OFF toggle in the Dashboard), completed `Task<T>`/`Tasks` callback engine, `FusedLocationProviderClient` (live GPS coordinates), `GoogleSignIn` & `AccountManager`, `FirebaseMessaging` (FCM token), `Google Maps SDK` (`MapView`/`GoogleMap`/`LatLng`), and privacy-preserving zeroed `AdvertisingIdClient`.
- **Diagnostic & Logcat Export + Normative Windows Setup/Uninstall** ([`src/platform/shell_integration.cpp`](src/platform/shell_integration.cpp)):
  - Export full diagnostic & Logcat logs anytime via the Dashboard button, pressing **`F12`** inside any running APK window, or `--log-file <out.log>` / `--export-logs <out.log>`.
  - Standard Windows per-user installation (`--install` / `Install_ShvungUp.bat`) adds ShvungUp to **Windows Settings → Installed Apps** & Start Menu, with full normative uninstallation (`--uninstall` / `Uninstall_ShvungUp.bat` / Windows Installed Apps) cleaning `.apk` associations, shortcuts, registry keys, and optional app data.
- **Modular Opt-In Extension System (`extensions/`)**:
  - Core `ShvungUp-v0.4.0-win64.zip` ships **100% store-free** by default (ideal for filtered/NetFree/kosher environments).
  - Interested users can separately install **[`ShvungUp-PlayStore-Extension-v0.4.0.zip`](https://github.com/chezy734-ship-it/ShvungUp/releases/tag/v0.4.0)** (Google Play / Aurora Store downloader) and **[`ShvungUp-MicroG-Extension-v0.4.0.zip`](https://github.com/chezy734-ship-it/ShvungUp/releases/tag/v0.4.0)** (Google Account & GPS configurator).

### Phase 3 — Native `.so` (ELF64 / JNI / ARM64) & OpenGL ES
- **JNI 1.6 Bridge** ([`src/native/jni_bridge.cpp`](src/native/jni_bridge.cpp)): Standard JNI name mangling, `JNIEnv` table, `JNI_OnLoad`, and `System.loadLibrary()` integration.
- **ELF64 Loader + x86_64 SysV ↔ Win64 ABI Trampoline** ([`src/native/elf_loader.cpp`](src/native/elf_loader.cpp)): Maps `PT_LOAD` segments, applies dynamic relocations, and runs Linux `x86_64` `.so` functions natively on Windows x64.
- **In-Process ARM64 (AArch64) Engine** ([`src/native/arm64_engine.cpp`](src/native/arm64_engine.cpp)): Executes `arm64-v8a` native code directly in-process (integer ALU, `SDIV`/`UDIV`, shifts, `CSEL`/`CSINC`, branches, `LDP`/`STP`, and 32 scalar FP registers `V0..V31` with `FADD`/`FSUB`/`FMUL`/`FDIV`/`SCVTF`/`FCVTZS`).
- **Bionic / POSIX-to-Win32 Shims** ([`src/native/bionic_shims.cpp`](src/native/bionic_shims.cpp)): Bridges `__android_log_*`, `android_get_device_api_level`, `mmap`/`munmap` (`VirtualAlloc`), `pthread_key_*` (`TlsAlloc`), `clock_gettime`, `getpid`/`gettid`, `sysconf`, `dlopen`/`dlsym`, math, and stdio.
- **ANGLE / WGL OpenGL ES Bridge** ([`src/native/gles_bridge.cpp`](src/native/gles_bridge.cpp)): Dynamically loads ANGLE (`libEGL.dll` + `libGLESv2.dll` for D3D11 GLES) when placed beside `shvungup.exe`, falling back seamlessly to Windows WGL OpenGL, wired to `android.opengl.GLES20`.

---

## ⚡ Measured Performance

All measurements below were captured on Windows x64 with the stripped release binary (**`3.04 MB`**, zero compiler warnings, **16/16** self-tests passing). Startup/RAM come from `--headless`, VM throughput from the built-in `VM time` metric:

| APK Tested | APK Size | Startup Time | Working Set RAM | Dalvik Instructions | Result |
|---|---:|---:|---:|---:|---|
| `samples/ShvungUpDemo.apk` *(Dalvik + ARM64 `.so` JNI + Layout + Toast)* | 2.4 KB | **2 ms** | **10.2 MB** | 24 | ✅ Full pass (0 exceptions, live GUI) |
| `org.billthefarmer.editor` *(Real F-Droid Android SDK Text Editor)* | 269 KB | **9 ms** | **12.0 MB** | 413 | ✅ Full pass (0 exceptions, real layout inflated) |
| `org.billthefarmer.notes` *(Real F-Droid Markdown Notes + CommonMark + WebView)* | 242 KB | **10 ms** | **13.3 MB** | 4,867 | ✅ Full pass (0 exceptions, real layout inflated) |
| `com.darkempire78.opencalculator` *(Real F-Droid Kotlin + AndroidX + Material3)* | 2.36 MB | **33 ms** | **20.8 MB** | 28,168 | 🟡 Full `AppCompat` + `ActivityMainBinding` + 40+ calculator buttons inflated |
| `app.organicmaps` *(Heavy Navigation APK: 8,242 resources, 2 DEX, 4 `.so`)* | 65.6 MB | **85 ms** | **35.3 MB** | 12,316 | 🟠 Lazy-indexed classes without crash; heavy native C++ map engine still pending |
| `com.easybrain.sudoku` *(9 DEX, ~380k method ids, Firebase + AndroidX + Koin-style DI)* | 30 MB | **201 ms** | **146.7 MB** | 40,818 | 🟠 Application lifecycle + component discovery run; app's own DI graph still aborts its splash |

### Footprint work (why it stays low-spec friendly)
- **Lazy DEX tables**: string/type/proto/field/method ids are parsed on first use and cached in a flat slot table, so a 9-DEX APK no longer materialises ~380k method descriptors at startup (`Sudoku` startup **903 ms → 201 ms**, RSS **363 MB → 147 MB**).
- **Parallel DEX load**: archives are inflated/indexed by a small worker pool (max 4 threads, single-thread path kept for 1-core machines).
- **Zero-allocation frames**: register files and argument buffers are pooled per call depth, and the diagnostic call stack stores pointers instead of building strings on every call.
- **Optimisation**: `-O2` with function/data sections + `--gc-sections` + stripped static link (measured ~27% faster startup than `-Os`, executable still ~3 MB). Interpreter throughput roughly **2.5–3.6 M insn/s** headless.

---

## 🚀 Quick Start

### Option 1: Download Pre-Built Portable Release
1. Download **`ShvungUp-v0.2.0-win64.zip`** (`0.70 MB`) from [GitHub Releases](https://github.com/chezy734-ship-it/ShvungUp/releases/tag/v0.2.0).
2. Extract anywhere and run **`shvungup.exe`** to open the Launcher Dashboard (drag & drop any `.apk` onto the window!).
3. *(Optional)* Run **`Register_APK_DoubleClick.bat`** (no Administrator privileges needed) to open `.apk` files directly by double-clicking in Windows Explorer.

### Option 2: Command-Line Interface
```powershell
# Launch the interactive Dashboard
.\shvungup.exe

# Run any APK directly in a single Windows process
.\shvungup.exe path\to\app.apk

# Inspect an APK's Manifest, resources, DEX files, and native .so libraries
.\shvungup.exe --info path\to\app.apk

# Run headless lifecycle & performance benchmark (CI / diagnostics)
.\shvungup.exe --headless path\to\app.apk

# Register / unregister .apk double-click association (HKCU, no admin required)
.\shvungup.exe --register-apk
.\shvungup.exe --unregister-apk

# Run the built-in 12-test 3-phase verification suite
.\shvungup.exe --self-test
```

### App Data Storage
Each app gets its own isolated persistent directory on disk:
```text
%LOCALAPPDATA%\ShvungUp\apps\<package_name>\
├── shared_prefs\   # SharedPreferences XML persistence
├── databases\      # Embedded SQLite databases
├── files\          # Internal app files
├── cache\          # App cache
└── sdcard\         # Emulated external storage
```

---

## 🛠️ Building from Source

### MinGW-w64 (GCC 13+, C++20) — Zero External Dependencies
```powershell
# Compile optimized standalone binary and run all 12 self-tests
.\build.ps1 -RunTests

# Build full portable distribution archive under dist/
.\package_release.ps1
```

### CMake + Visual Studio 2022
```powershell
cmake -B build
cmake --build build --config Release
```

### Regenerating the End-to-End Demo APK
```powershell
python tools\generate_sample_apk.py
.\build\shvungup.exe samples\ShvungUpDemo.apk
```

---

## 🗺️ Roadmap & Honest Compatibility Status

ShvungUp is currently at **v0.2.0** — a clean, fast, working foundation capable of running lightweight/medium Android apps and inflating modern AndroidX/ViewBinding layouts. Heavy commercial apps (such as Waze, 3D games, or Israeli banking apps with Play Integrity / anti-tamper shields) are **not yet supported** and represent the focus of upcoming milestones:

- [ ] **v0.3.0**: Load real AOSP `framework.jar` bytecode classes + expand `AppCompat`/`Material3`/`RecyclerView`/`FragmentManager` + `ConstraintLayout` constraint solver.
- [ ] **v0.4.0**: High-speed ARM64 JIT with full NEON SIMD (e.g. `Dynarmic` backend) + expanded POSIX/Bionic layer (`pthread_create`, `epoll`, Winsock2 sockets, `futex`, `Conscrypt`/BoringSSL).
- [ ] **v0.5.0**: Full Skia `Canvas` backend + bundled ANGLE (`libEGL.dll`/`libGLESv2.dll`) + `WebView2Loader.dll` + live Camera2 preview & Windows Location API.
- [ ] **v0.6.0**: `microG` integration, Android Keystore (Windows CNG/DPAPI), desktop app shortcuts with extracted APK icons, and an in-app Logcat viewer.

---

## 🇮🇱 בקצרה בעברית

**ShvungUp** הוא פרויקט קוד פתוח (רישיון MIT) שמאפשר להריץ קובצי `.apk` של אנדרואיד ישירות על Windows **בתהליך יחיד וקל משקל** — ללא אימולטור כבד, ללא מכונה וירטואלית וללא תלות חיצונית.

- **קל במיוחד למחשבים חלשים**: קובץ הרצה יחיד של **1.86 MB**, צריכת זיכרון של **10–52 MB** בלבד, עלייה תוך מילישניות ו-**0% CPU** במנוחה.
- **תואם לסינונים (כגון נטפרי)**: משתמש בתעודות האבטחה המקוריות של Windows דרך `WinHTTP`.
- **שמירת נתונים מקומית**: כל אפליקציה שומרת את ההגדרות ומסדי הנתונים שלה תחת `%LOCALAPPDATA%\ShvungUp\apps\<package>`.
- **פתיחה בלחיצה כפולה**: הפעלה חד-פעמית של `Register_APK_DoubleClick.bat` משייכת קובצי `.apk` ישירות ל-`shvungup.exe` (ללא צורך בהרשאות מנהל).
- **הורדה מוכנה**: בעמוד ה-[Releases](https://github.com/chezy734-ship-it/ShvungUp/releases/tag/v0.2.0).

---

## 🤝 Contributing & License

Pull requests, bug reports, APK compatibility traces (`shvungup.exe --headless --verbose app.apk`), and framework shims are warmly welcome!

Licensed under the [MIT License](LICENSE) — free for everyone, forever.
