# SPDX-License-Identifier: MIT
# Rebuild and run Spike 1 (AppContainer + D3D11 shared texture + DComp)
# Compiler: set $env:MINGW_GXX to a MinGW g++.exe path, or pass -Compiler; falls back to `g++` on PATH.
param([string]$Compiler = $env:MINGW_GXX)
$ErrorActionPreference = 'Stop'
if (-not $Compiler) { $Compiler = 'g++' }
$dir = Split-Path -Parent $MyInvocation.MyCommand.Path
$build = Join-Path $dir 'build'
New-Item -ItemType Directory -Force -Path $build | Out-Null
& $Compiler -std=c++20 -O1 -static -static-libgcc -static-libstdc++ -D_WIN32_WINNT=0x0A00 (Join-Path $dir 'spike_d3d11.cpp') -o (Join-Path $build 'spike_d3d11.exe') -ld3d11 -ldxgi -ldcomp -ldwmapi -luserenv -ladvapi32 -luser32 -lgdi32 -lole32 -luuid
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
& (Join-Path $build 'spike_d3d11.exe') 2>&1 | Tee-Object -FilePath (Join-Path $build 'host-run.log')
exit $LASTEXITCODE
