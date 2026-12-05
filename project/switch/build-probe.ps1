# Builds the Switch probe (project\switch\probe\out\spyronx_probe.nro) and the PC twin of its speed
# test (project\switch\probe\out\bench_pc.exe). WORK_LOG 165.
# (Native tools' warnings on stderr must not stop the script: errors are checked by exit code.)
$ErrorActionPreference = "Continue"
$root = Split-Path (Split-Path $PSScriptRoot -Parent) -Parent
. "$root\TOOLS\env.ps1"
$src = "$PSScriptRoot\probe"
$out = "$src\out"
cmake --no-warn-unused-cli -S $src -B $out -G Ninja "-DCMAKE_TOOLCHAIN_FILE=$root\TOOLS\switch\toolchain-switch.cmake" -DCMAKE_BUILD_TYPE=Release | Out-Null
if ($LASTEXITCODE) { throw "configure failed" }
cmake --build $out
if ($LASTEXITCODE) { throw "build failed" }
& "$root\TOOLS\llvm\bin\clang++.exe" -O2 -std=c++20 "$src\source\bench_pc.cpp" -o "$out\bench_pc.exe"
if ($LASTEXITCODE) { throw "PC speed test build failed" }
Get-Item "$out\spyronx_probe.nro", "$out\bench_pc.exe" | ForEach-Object { "{0}  {1:N0} bytes" -f $_.Name, $_.Length }
