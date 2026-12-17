# Builds SIDwire for Windows (x64): the standalone app and the VST3, in an installer made with
# Inno Setup: dist\SIDwire-<version>-Setup.exe. Unsigned for now.
#
# Needs Visual Studio 2022 (or its Build Tools) with the C++ workload, CMake, and Inno Setup 6.
# Run from anywhere:   powershell -ExecutionPolicy Bypass -File tools\make_release_windows.ps1
#
# USBSID-Pico support: pass -DriverDir <unpacked USBSID-Pico-driver-lib-windows-x86_64 archive> (or set
# USBSID_DRIVER_DIR): the installer then ships usbsiddrv.dll and libusb-1.0.dll with app and VST3.
# Without it the installer has no USBSID-Pico support.
#
# The version is the CMake project version (cpp/CMakeLists.txt). Attach the installer to the
# GitHub release v<version> (next to the macOS disk image) so the update checker finds it.

param([string]$DriverDir = $env:USBSID_DRIVER_DIR)

$ErrorActionPreference = "Stop"
$root = Resolve-Path (Join-Path $PSScriptRoot "..")
Set-Location $root

$version = (Select-String -Path "cpp\CMakeLists.txt" -Pattern 'project\(MidiSid VERSION ([0-9.]+)').Matches[0].Groups[1].Value
if (-not (Test-Path "cpp\external\JUCE\CMakeLists.txt")) { throw "JUCE is missing: git submodule update --init" }

$iscc = (Get-Command iscc.exe -ErrorAction SilentlyContinue).Source
if (-not $iscc) {
    foreach ($dir in @("${env:ProgramFiles(x86)}\Inno Setup 6", "$env:ProgramFiles\Inno Setup 6", "$env:LOCALAPPDATA\Programs\Inno Setup 6")) {
        if (Test-Path "$dir\ISCC.exe") { $iscc = "$dir\ISCC.exe"; break }
    }
}
if (-not $iscc) { throw "Inno Setup 6 not found (winget install JRSoftware.InnoSetup)" }

Write-Host "== Building SIDwire $version (Windows x64)"
Push-Location cpp
cmake --preset win-dist | Out-Null
if ($LASTEXITCODE) { throw "configure failed" }
cmake --build --preset win-dist
if ($LASTEXITCODE) { throw "build failed" }
Pop-Location

$artefacts = Join-Path $root "cpp\build\win-dist\plugin\SidBridge_artefacts\Release"
foreach ($f in @("Standalone\SIDwire.exe", "VST3\SIDwire.vst3")) {
    if (-not (Test-Path (Join-Path $artefacts $f))) { throw "missing $f in $artefacts" }
}

Write-Host "== Installer"
$out = Join-Path $root "dist"
New-Item -ItemType Directory -Force $out | Out-Null
$isccArgs = @("/Q", "/DAppVersion=$version", "/DArtefacts=$artefacts", "/DOutDir=$out")
if ($DriverDir) {
    $DriverDir = (Resolve-Path $DriverDir).Path
    foreach ($f in @("bin\usbsiddrv.dll", "bin\libusb-1.0.dll")) {
        if (-not (Test-Path (Join-Path $DriverDir $f))) { throw "missing $f in $DriverDir" }
    }
    $isccArgs += "/DDriverDir=$DriverDir"
    Write-Host "USBSID-Pico driver library: $DriverDir"
}
& $iscc @isccArgs "tools\windows\sidwire.iss"
if ($LASTEXITCODE) { throw "iscc failed" }

$setup = Join-Path $out "SIDwire-$version-Setup.exe"
$sha = (Get-FileHash -Algorithm SHA256 $setup).Hash.ToLower()
Write-Host "== Done: $setup"
Write-Host "SHA-256: $sha"
