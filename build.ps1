# Build script for ShvungUp using MinGW-w64 g++ (C++20)
param(
    [switch]$Debug,
    [switch]$RunTests
)

$ErrorActionPreference = "Stop"
$Root = Split-Path -Parent $MyInvocation.MyCommand.Path
$BuildDir = Join-Path $Root "build"
New-Item -ItemType Directory -Force -Path $BuildDir | Out-Null

$Sources = @(
    "src/main.cpp",
    "src/apk/zip_reader.cpp",
    "src/apk/axml_parser.cpp",
    "src/apk/arsc_parser.cpp",
    "src/apk/apk_package.cpp",
    "src/dex/dex_file.cpp",
    "src/vm/dalvik_vm.cpp",
    "src/vm/java_stdlib.cpp",
    "src/framework/android_framework.cpp",
    "src/framework/view_system.cpp",
    "src/framework/layout_inflater.cpp",
    "src/framework/storage_sqlite.cpp",
    "src/framework/network_winhttp.cpp",
    "src/framework/webview2_bridge.cpp",
    "src/framework/hardware_bridge.cpp",
    "src/framework/gms_stubs.cpp",
    "src/native/jni_bridge.cpp",
    "src/native/elf_loader.cpp",
    "src/native/bionic_shims.cpp",
    "src/native/arm64_engine.cpp",
    "src/native/gles_bridge.cpp",
    "src/platform/win32_window.cpp",
    "src/platform/d2d_renderer.cpp",
    "src/platform/shell_integration.cpp",
    "src/platform/launcher_dashboard.cpp"
)

# -O2 for execution speed (measured ~27% faster startup than -Os). Footprint stays small thanks
# to -ffunction-sections/-fdata-sections + --gc-sections + a stripped static link.
$OptFlag = if ($Debug) { @("-g", "-O0") } else { @("-O2", "-ffunction-sections", "-fdata-sections") }
$CommonFlags = @(
    "-std=c++20",
    "-I$Root/include",
    "-DUNICODE", "-D_UNICODE", "-DWIN32_LEAN_AND_MEAN", "-DNOMINMAX",
    "-Wall", "-Wno-unused-parameter", "-Wno-missing-field-initializers"
) + $OptFlag

$ObjFiles = @()
Write-Host "=== Compiling ShvungUp (C++20 / Windows x64) ===" -ForegroundColor Cyan

foreach ($src in $Sources) {
    $srcPath = Join-Path $Root $src
    $objName = ($src -replace '[/\\]', '_') -replace '\.cpp$', '.o'
    $objPath = Join-Path $BuildDir $objName
    $ObjFiles += $objPath

    $needCompile = $true
    if (Test-Path $objPath) {
        $srcTime = (Get-Item $srcPath).LastWriteTimeUtc
        $objTime = (Get-Item $objPath).LastWriteTimeUtc
        $headers = Get-ChildItem (Join-Path $Root "include") -Recurse -Filter *.h
        $newestHeader = ($headers | Sort-Object LastWriteTimeUtc -Descending | Select-Object -First 1).LastWriteTimeUtc
        if ($objTime -gt $srcTime -and $objTime -gt $newestHeader) {
            $needCompile = $false
        }
    }

    if ($needCompile) {
        Write-Host "  [CXX] $src"
        & g++ @CommonFlags -c $srcPath -o $objPath
        if ($LASTEXITCODE -ne 0) { throw "Compilation failed for $src" }
    }
}

$RcPath = Join-Path $Root "resources\shvungup.rc"
if (Test-Path $RcPath) {
    $ResObj = Join-Path $BuildDir "shvungup_res.o"
    Write-Host "  [RC]  resources/shvungup.rc"
    & windres $RcPath -O coff -o $ResObj
    if ($LASTEXITCODE -ne 0) { throw "Resource compilation failed for $RcPath" }
    $ObjFiles += $ResObj
}

$OutExe = Join-Path $BuildDir "shvungup.exe"
Write-Host "=== Linking $OutExe ===" -ForegroundColor Cyan
$Libs = @(
    "-ld2d1", "-ldwrite", "-lwindowscodecs", "-lwinhttp", "-lopengl32",
    "-lole32", "-loleaut32", "-luuid", "-lshell32", "-lshlwapi",
    "-lcomctl32", "-lcomdlg32", "-lgdi32", "-luser32", "-ladvapi32",
    "-lmfplat", "-lmf", "-lmfreadwrite", "-lmfuuid", "-lbthprops", "-lwlanapi", "-liphlpapi", "-lws2_32", "-lwinmm", "-lpsapi",
    "-mwindows", "-static-libgcc", "-static-libstdc++"
)
if (-not $Debug) { $Libs += @("-Wl,--gc-sections", "-s") }
& g++ @ObjFiles -o $OutExe @Libs
if ($LASTEXITCODE -ne 0) { throw "Linking failed" }

Write-Host "=== Build succeeded: $OutExe ===" -ForegroundColor Green

if ($RunTests) {
    Write-Host "=== Running self-test suite ===" -ForegroundColor Yellow
    & $OutExe --self-test
    if ($LASTEXITCODE -ne 0) { throw "Self-tests failed!" }
}
