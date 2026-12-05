# Builds SpyroNX-Setup.exe (the PC program that unpacks the game's .iso for the Switch port,
# test 14, WORK_LOG 167) with the project's clang-cl. Output: project\switch\setup\out\SpyroNX-Setup.exe
$ErrorActionPreference = 'Stop'
$here = $PSScriptRoot
$root = (Resolve-Path "$here\..\..\..").Path
. "$root\TOOLS\env.ps1" | Out-Null
$out = "$here\out"
New-Item -ItemType Directory -Force $out | Out-Null
& clang-cl /nologo /std:c++20 /O2 /EHsc /MT /W4 "/I$here" "$here\setup.cpp" "$here\iso_unpack.cpp" `
  "/Fe$out\SpyroNX-Setup.exe" "/Fo$out\\" /link /SUBSYSTEM:WINDOWS bcrypt.lib comctl32.lib ole32.lib shell32.lib user32.lib gdi32.lib
if ($LASTEXITCODE -ne 0) { throw "SpyroNX-Setup.exe did not build" }
Get-Item "$out\SpyroNX-Setup.exe" | Select-Object FullName, Length
