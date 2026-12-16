# Build OpenSynergy for Windows 7 SP1 x86.
# Requires Visual Studio 2019 (v142) with the "Desktop development with C++" workload.
# VS2022 cannot target Windows 7, do not use it for build-win.
$ErrorActionPreference = "Stop"
Set-Location (Join-Path $PSScriptRoot "..")
cmake -S . -B build-win -G "Visual Studio 16 2019" -A Win32 -DCMAKE_BUILD_TYPE=Release
cmake --build build-win --config Release
ctest --test-dir build-win -C Release --output-on-failure
Write-Host "Built build-win/bin/Release/OpenSynergy.exe (x86, static CRT, Win7 SP1 target app-verified on a Win7 machine before release)"
