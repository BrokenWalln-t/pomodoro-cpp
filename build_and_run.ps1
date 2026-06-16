# ============================================================
#  Pomodoro C++ WebView2 Edition - Build & Run Script
#  Usage: .\build_and_run.ps1
#  Requirements: Visual Studio 2022 (or 2019) with C++ tools
#                + CMake 3.20+
# ============================================================
param(
    [string]$BuildType = "Release",
    [switch]$Clean = $false
)

$ErrorActionPreference = "Stop"
$ScriptDir = Split-Path -Parent $MyInvocation.MyCommand.Path
$BuildDir = Join-Path $ScriptDir "build"

function Write-Info  { Write-Host "[INFO] " -NoNewline -ForegroundColor Cyan;  Write-Host $args }
function Write-OK    { Write-Host "[ OK ] " -NoNewline -ForegroundColor Green;  Write-Host $args }
function Write-Warn  { Write-Host "[WARN] " -NoNewline -ForegroundColor Yellow; Write-Host $args }
function Write-Err   { Write-Host "[ERR ] " -NoNewline -ForegroundColor Red;    Write-Host $args }

# ============================================================
#  STEP 1: Find Visual Studio
# ============================================================
Write-Host "===== Finding Visual Studio =====" -ForegroundColor Magenta

$vsWhere = Get-ChildItem -Path "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer" -Filter "vswhere.exe" -ErrorAction SilentlyContinue |
    Select-Object -First 1

if (-not $vsWhere) {
    $vsWhere = Get-ChildItem -Path "${env:ProgramFiles}\Microsoft Visual Studio\Installer" -Filter "vswhere.exe" -ErrorAction SilentlyContinue |
        Select-Object -First 1
}

if (-not $vsWhere) {
    Write-Err "Visual Studio not found!"
    Write-Host ""
    Write-Host "Please install Visual Studio 2022 Community (free):"
    Write-Host "  https://visualstudio.microsoft.com/downloads/"
    Write-Host ""
    Write-Host "During installation, select 'Desktop development with C++' workload."
    exit 1
}

$vsPath = & $vsWhere -latest -property installationPath
Write-OK "VS: $vsPath"

# Find CMake
$cmake = Get-Command cmake -ErrorAction SilentlyContinue
if (-not $cmake) {
    # Try VS-bundled cmake
    $cmakeExe = Join-Path $vsPath "Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe"
    if (Test-Path $cmakeExe) { $cmake = $cmakeExe }
}
if (-not $cmake) {
    Write-Err "CMake not found! Install cmake or use VS Developer Command Prompt."
    exit 1
}
Write-OK "CMake: $cmake"

# ============================================================
#  STEP 2: Check WebView2 SDK
# ============================================================
Write-Host "===== Checking WebView2 SDK =====" -ForegroundColor Magenta

$wv2Path = Join-Path $ScriptDir "packages\Microsoft.Web.WebView2.1.0.2903.40\build\native"
if (-not (Test-Path (Join-Path $wv2Path "x64\WebView2LoaderStatic.lib"))) {
    Write-Warn "WebView2 SDK not found, downloading..."
    $nupkgUrl = "https://www.nuget.org/api/v2/package/Microsoft.Web.WebView2/1.0.2903.40"
    $zipPath = "$env:TEMP\webview2_sdk.zip"
    Invoke-WebRequest -Uri $nupkgUrl -OutFile $zipPath
    $pkgDir = Join-Path $ScriptDir "packages\Microsoft.Web.WebView2.1.0.2903.40"
    New-Item -ItemType Directory -Force -Path $pkgDir | Out-Null
    Expand-Archive -Path $zipPath -DestinationPath $pkgDir -Force
    Remove-Item $zipPath
}
Write-OK "WebView2 SDK ready"

# ============================================================
#  STEP 3: Build
# ============================================================
Write-Host "===== Building =====" -ForegroundColor Magenta

if ($Clean -and (Test-Path $BuildDir)) {
    Remove-Item -Recurse -Force $BuildDir
}

New-Item -ItemType Directory -Force -Path $BuildDir | Out-Null

# Setup VS environment
$vcvars = Join-Path $vsPath "VC\Auxiliary\Build\vcvars64.bat"
if (-not (Test-Path $vcvars)) {
    Write-Err "vcvars64.bat not found: $vcvars"
    exit 1
}

# Build by invoking cmake through VS environment
$buildCmd = @"
call "$vcvars" >nul 2>&1
cd /d "$BuildDir"
cmake "$ScriptDir" -G "Visual Studio 17 2022" -A x64 -DCMAKE_BUILD_TYPE=$BuildType
cmake --build . --config $BuildType
"@

$batPath = Join-Path $env:TEMP "pomodoro_build.bat"
$buildCmd | Out-File -FilePath $batPath -Encoding ASCII

$proc = Start-Process cmd.exe -ArgumentList "/c `"$batPath`"" -NoNewWindow -Wait -PassThru
Remove-Item $batPath -ErrorAction SilentlyContinue

if ($proc.ExitCode -ne 0) {
    Write-Err "Build failed!"
    exit $proc.ExitCode
}

Write-OK "Build succeeded!"

# ============================================================
#  STEP 4: Run
# ============================================================
Write-Host "===== Launching =====" -ForegroundColor Magenta

$exe = Join-Path $BuildDir $BuildType "pomodoro.exe"
if (-not (Test-Path $exe)) {
    # Try without subdirectory
    $exe = Join-Path $BuildDir "pomodoro.exe"
}
if (-not (Test-Path $exe)) {
    Write-Err "Executable not found!"
    exit 1
}

Write-Info "Hotkeys: F10=Fullscreen  F11=DevTools  Alt+F4=Exit"
Push-Location $ScriptDir
try {
    & $exe
    Write-OK "Program exited"
} finally {
    Pop-Location
}
