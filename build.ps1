# Builds RGBoris (Release, x64) with the installed Visual Studio and collects the result in .\release
$root = $PSScriptRoot

$vcvars = Get-ChildItem "C:\Program Files\Microsoft Visual Studio\*\*\VC\Auxiliary\Build\vcvars64.bat" -ErrorAction SilentlyContinue |
    Sort-Object FullName -Descending | Select-Object -First 1
if (-not $vcvars) { throw "Visual Studio with C++ tools not found" }

# Build tree outside the sources: %TEMP%\RGBoris-build, unless build.local.ps1 (not in git) next to this script sets
# $build to another folder (keep its path short enough for MSVC object paths).
$build = Join-Path $env:TEMP 'RGBoris-build'
$local = Join-Path $root 'build.local.ps1'
if (Test-Path $local) { . $local }

$cmd = "call `"$($vcvars.FullName)`" >nul 2>&1 && cmake -S `"$root`" -B `"$build`" -G Ninja -DCMAKE_BUILD_TYPE=Release 2>&1 && cmake --build `"$build`" 2>&1"
cmd /c $cmd
if ($LASTEXITCODE -ne 0) { throw "Build failed" }

$release = Join-Path $root 'release'
New-Item -ItemType Directory -Force $release | Out-Null
$aside = Join-Path $build 'replaced'
# Executables moved aside by earlier builds; the ones still running stay until they exit.
Get-ChildItem $aside -File -ErrorAction SilentlyContinue | Remove-Item -Force -ErrorAction SilentlyContinue
$exe = Join-Path $release 'RGBoris.exe'
if (Test-Path $exe) {
    try { Remove-Item $exe -Force -ErrorAction Stop }
    catch {
        # A running RGBoris keeps its exe open; it can still be moved, and keeps running from the new place.
        New-Item -ItemType Directory -Force $aside | Out-Null
        Move-Item $exe (Join-Path $aside ('RGBoris-{0:yyyyMMdd-HHmmss}.exe' -f (Get-Date)))
    }
}
Get-ChildItem $release | Remove-Item -Recurse -Force
Copy-Item (Join-Path $build 'RGBoris.exe') $release
foreach ($d in 'ui', 'maps', 'presets') { Copy-Item (Join-Path $root $d) $release -Recurse }
# OpenRGB's DLLs (hidapi, libusb, PawnIO) and PawnIO modules, as the build put them next to the exe.
Get-ChildItem $build -File | Where-Object { $_.Extension -in '.dll', '.bin' } | Copy-Item -Destination $release -Force
# hidapi and libusb (OpenRGB's builds) need the VC++ runtime DLL, which a clean Windows lacks: it goes next to the exe
# (Microsoft allows this app-local copy; the system finds it there first).
$crt = Get-ChildItem (Join-Path (Split-Path (Split-Path (Split-Path $vcvars.FullName))) 'Redist\MSVC\*\x64\*.CRT\vcruntime140.dll') |
    Sort-Object FullName -Descending | Select-Object -First 1
if (-not $crt) { throw "vcruntime140.dll not found in the Visual Studio redist folder" }
Copy-Item $crt.FullName $release
Copy-Item (Join-Path $root 'README.md'), (Join-Path $root 'MAP_FORMAT.md'), (Join-Path $root 'DRIVERS.md') $release
# Licenses: RGBoris contains OpenRGB, so it is under the GPL; PawnIO's library is LGPL; the WebView2 loader, which is
# linked into RGBoris.exe, is under a BSD-style license that asks for its notice next to the binaries.
Copy-Item (Join-Path $root 'third_party\openrgb\LICENSE') (Join-Path $release 'LICENSE.txt')
Copy-Item (Join-Path $root 'third_party\pawnio\COPYING') (Join-Path $release 'PawnIO-LICENSE.txt')
Copy-Item (Join-Path $root 'third_party\webview2\LICENSE.txt') (Join-Path $release 'WebView2-LICENSE.txt')
# The driver interface that DRIVERS.md describes, so a driver can be written without the sources.
New-Item -ItemType Directory -Force (Join-Path $release 'sdk') | Out-Null
Copy-Item (Join-Path $root 'sdk\rgboris_driver.h') (Join-Path $release 'sdk')
Write-Host "Done: $release"

# The installer: the release folder plus PawnIO's own setup (redistributable unmodified) in one RGBorisSetup.exe.
$payload = Join-Path $build 'rgboris_payload.lzms'
& (Join-Path $build 'rgboris_pack.exe') $payload ".=$release" "_pawnio/PawnIO_setup.exe=$(Join-Path $root 'third_party\pawnio\PawnIO_setup.exe')"
if ($LASTEXITCODE -ne 0) { throw "Packing failed" }
cmd /c "call `"$($vcvars.FullName)`" >nul 2>&1 && cmake --build `"$build`" --target RGBorisSetup 2>&1"
if ($LASTEXITCODE -ne 0) { throw "Setup build failed" }
$dist = Join-Path $root 'dist'
New-Item -ItemType Directory -Force $dist | Out-Null
Copy-Item (Join-Path $build 'RGBorisSetup.exe') $dist -Force
Write-Host "Setup: $(Join-Path $dist 'RGBorisSetup.exe')"
