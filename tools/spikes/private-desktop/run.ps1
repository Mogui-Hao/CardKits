# Rebuild and run Spike 4 (private desktop + Default desktop DACL + EnumDesktopWindows audit)
$ErrorActionPreference = 'Stop'
$dir = Split-Path -Parent $MyInvocation.MyCommand.Path
$build = Join-Path $dir 'build'
New-Item -ItemType Directory -Force -Path $build | Out-Null
$gxx = if ($env:MINGW_GXX) { $env:MINGW_GXX } else { 'D:\cpp\mingw64\bin\g++.exe' }
& $gxx -std=c++20 -O1 -static -static-libgcc -static-libstdc++ -municode -D_WIN32_WINNT=0x0A00 (Join-Path $dir 'spike_private_desktop.cpp') -o (Join-Path $build 'spike_private_desktop.exe') -luserenv -ladvapi32 -luser32 -lgdi32 -lole32 -luuid
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
& (Join-Path $build 'spike_private_desktop.exe') 2>&1 | Tee-Object -FilePath (Join-Path $build 'host-run.log')
exit $LASTEXITCODE
