# Builds finnPhone. One command from a clean clone:
#
#   .\build.ps1                 both programs, version bumped if the code changed
#   .\build.ps1 -Win            only finnPhone.exe
#   .\build.ps1 -Android        only finnPhone.apk
#   .\build.ps1 -KeepVersion    rebuild the current version
#   .\build.ps1 -Version 1.2    set the version outright
#   .\build.ps1 -NoTests        skip the Android unit tests
#
# Everything lands in build\ with the version in the file name. The release
# step uploads those files under their unversioned names.
param(
  [switch]$Win,
  [switch]$Android,
  [switch]$KeepVersion,
  [string]$Version,
  [switch]$NoTests
)

$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $MyInvocation.MyCommand.Path
Set-Location $root

$buildBoth = -not $Win -and -not $Android
if ($buildBoth) { $Win = $true; $Android = $true }

function Fail($message) {
  Write-Host ""
  Write-Host "BUILD FAILED: $message" -ForegroundColor Red
  exit 1
}

function Step($message) {
  Write-Host ""
  Write-Host "== $message" -ForegroundColor Cyan
}

# ---------------------------------------------------------------- toolchains
function Add-ToPath($path) {
  if ($path -and (Test-Path $path) -and ($env:Path -notlike "*$path*")) {
    $env:Path = "$path;$env:Path"
  }
}

$mingw = Join-Path $env:LOCALAPPDATA "Programs\winlibs\mingw64\bin"
Add-ToPath $mingw

if (-not (Get-Command cmake -ErrorAction SilentlyContinue)) {
  Fail "cmake was not found on PATH. Install CMake or add it to PATH."
}

if (-not (Get-Command java -ErrorAction SilentlyContinue)) {
  $jdk = Join-Path $env:LOCALAPPDATA "Programs\jdk21"
  if (Test-Path (Join-Path $jdk "bin\java.exe")) {
    $env:JAVA_HOME = $jdk
    Add-ToPath (Join-Path $jdk "bin")
  }
}

# ---------------------------------------------------------------- version
Step "version"
# Explicit calls rather than splatting: an array element that begins with '-'
# is read as a value, not as a parameter name, and once wrote "-KeepVersion"
# into VERSION.
$bump = Join-Path $root "tools\bump-version.ps1"
if ($Version) {
  $appVersion = (& $bump -SetVersion $Version | Select-Object -Last 1)
} elseif ($KeepVersion) {
  $appVersion = (& $bump -KeepVersion | Select-Object -Last 1)
} else {
  $appVersion = (& $bump | Select-Object -Last 1)
}
if (-not $appVersion) { Fail "could not determine the version (tools\bump-version.ps1)" }
Write-Host "finnPhone $appVersion"

$outputDir = Join-Path $root "build"
New-Item -ItemType Directory -Force -Path $outputDir | Out-Null

# ---------------------------------------------------------------- windows
$exePath = Join-Path $outputDir "finnPhone_v$appVersion.exe"

if ($Win) {
  Step "finnPhone.exe"

  # Windows locks a running executable, but only the copy being written:
  # another checkout's instance must not block this build.
  $running = Get-Process finnPhone_v* -ErrorAction SilentlyContinue |
    Where-Object { $_.Path -and ($_.Path -ieq $exePath) }
  if ($running) {
    Fail "finnPhone is running - close it first, the build cannot replace its own exe."
  }

  if (-not (Get-Command ninja -ErrorAction SilentlyContinue)) {
    $ninja = Join-Path $env:LOCALAPPDATA "Microsoft\WinGet\Packages\Ninja-build.Ninja_Microsoft.Winget.Source_8wekyb3d8bbwe\ninja.exe"
    if (Test-Path $ninja) { Add-ToPath (Split-Path -Parent $ninja) }
  }
  if (-not (Get-Command g++ -ErrorAction SilentlyContinue)) {
    Fail "g++ (MinGW-w64) was not found. Install winlibs into %LOCALAPPDATA%\Programs\winlibs or add g++ to PATH."
  }
  if (-not (Get-Command ninja -ErrorAction SilentlyContinue)) {
    Fail "ninja was not found. Install Ninja or add it to PATH."
  }

  & cmake -S "win" -B "win\build" -G Ninja -DCMAKE_BUILD_TYPE=Release `
      -DCMAKE_CXX_COMPILER=g++ -DCMAKE_C_COMPILER=gcc | Out-Host
  if ($LASTEXITCODE -ne 0) { Fail "cmake configure failed." }

  & cmake --build "win\build" | Out-Host
  if ($LASTEXITCODE -ne 0) { Fail "the Windows build failed." }

  $built = Join-Path $root "build\finnPhone_v$appVersion.exe"
  if (-not (Test-Path $built)) { Fail "the Windows build produced no finnPhone_v$appVersion.exe" }

  Step "self test"
  & $built --selftest
  if ($LASTEXITCODE -ne 0) {
    $report = Join-Path $env:LOCALAPPDATA "finnPhone\selftest.txt"
    if (Test-Path $report) { Get-Content $report | Out-Host }
    Fail "the self test failed."
  }
}

# ---------------------------------------------------------------- android
if ($Android) {
  Step "finnPhone.apk"

  if (-not $env:JAVA_HOME) {
    Fail "no JDK: set JAVA_HOME (JDK 21) or install one into %LOCALAPPDATA%\Programs\jdk21."
  }

  $sdk = $env:ANDROID_HOME
  if (-not $sdk) { $sdk = $env:ANDROID_SDK_ROOT }
  if (-not $sdk) { $sdk = Join-Path $env:LOCALAPPDATA "Android\Sdk" }
  if (-not (Test-Path $sdk)) {
    Fail "no Android SDK: set ANDROID_HOME or install one into %LOCALAPPDATA%\Android\Sdk."
  }

  $localProps = Join-Path $root "android\local.properties"
  if (-not (Test-Path $localProps)) {
    $sdkEscaped = $sdk -replace '\\', '\\' -replace ':', '\:'
    Set-Content -Path $localProps -Value "sdk.dir=$sdkEscaped" -Encoding ASCII
  }

  Push-Location (Join-Path $root "android")
  try {
    if (-not $NoTests) {
      & ".\gradlew.bat" ":app:testDebugUnitTest" --console=plain | Out-Host
      if ($LASTEXITCODE -ne 0) { Fail "the Android unit tests failed." }
    }

    & ".\gradlew.bat" ":app:assembleRelease" --console=plain | Out-Host
    if ($LASTEXITCODE -ne 0) { Fail "the Android build failed." }
  } finally {
    Pop-Location
  }

  $apk = Join-Path $root "android\app\build\outputs\apk\release\app-release.apk"
  if (-not (Test-Path $apk)) { Fail "the Android build produced no APK." }

  $apkOut = Join-Path $outputDir "finnPhone_v$appVersion.apk"
  Copy-Item -Path $apk -Destination $apkOut -Force
}

# ---------------------------------------------------------------- summary
Write-Host ""
Write-Host "Built finnPhone $appVersion" -ForegroundColor Green
if ($Win) { Write-Host "  $exePath" }
if ($Android) { Write-Host ("  " + (Join-Path $outputDir "finnPhone_v$appVersion.apk")) }
