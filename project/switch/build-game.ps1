# Builds the Switch game (project\switch\game -> project\switch\game\out). WORK_LOG 166.
# Usage: project\switch\build-game.ps1 [-Target nxsdk] [-Jobs 8] [-KeepGoing]
param([string]$Target = "", [int]$Jobs = 8, [switch]$KeepGoing)
$ErrorActionPreference = "Continue"  # native tools' warnings must not stop the script
$root = Split-Path (Split-Path $PSScriptRoot -Parent) -Parent
. "$root\TOOLS\env.ps1" | Out-Null
$src = "$PSScriptRoot\game"
$out = "$src\out"
cmake -Wno-unused-cli -S $src -B $out -G Ninja "-DCMAKE_TOOLCHAIN_FILE=$root\TOOLS\switch\toolchain-switch.cmake" -DCMAKE_BUILD_TYPE=Release | Out-Null
if ($LASTEXITCODE) { throw "configure failed" }
$buildArgs = @("--build", $out, "-j", $Jobs)
if ($Target) { $buildArgs += @("--target", $Target) }
if ($KeepGoing) { $buildArgs += @("--", "-k", "0") }
cmake @buildArgs
exit $LASTEXITCODE
