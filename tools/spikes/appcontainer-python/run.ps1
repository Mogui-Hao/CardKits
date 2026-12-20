# Rebuild and run Spike 2 (AppContainer + minimal Python 3.13 runtime + Pillow).
# Pass -RebuildMini to recopy python-mini from D:\Python\Python313 (about 250MB, one-off).
param([switch]$RebuildMini)
$ErrorActionPreference = 'Stop'
$dir = Split-Path -Parent $MyInvocation.MyCommand.Path
$build = Join-Path $dir 'build'
New-Item -ItemType Directory -Force -Path $build | Out-Null
$gxx = if ($env:MINGW_GXX) { $env:MINGW_GXX } else { 'D:\cpp\mingw64\bin\g++.exe' }
& $gxx -std=c++20 -O1 -static -static-libgcc -static-libstdc++ -municode -D_WIN32_WINNT=0x0A00 (Join-Path $dir 'spike_python.cpp') -o (Join-Path $build 'spike_python.exe') -luserenv -ladvapi32 -luser32 -lole32 -luuid -lshell32
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
$launcher = Join-Path $build 'spike_python.exe'
$mini = Join-Path $build 'python-mini'
$pythonExe = Join-Path $mini 'python.exe'
if ($RebuildMini -or -not (Test-Path $pythonExe)) {
    & $launcher --full-python-home 'D:\Python\Python313' --prepare-mini $mini
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
}
Copy-Item (Join-Path $dir 'test_task.py') (Join-Path $build 'test_task.py') -Force
$outDir = Join-Path $build 'out'
if (Test-Path $outDir) { Remove-Item -Recurse -Force $outDir -ErrorAction SilentlyContinue }
& $launcher --python $pythonExe --script (Join-Path $build 'test_task.py') --out $outDir --font 'C:\Windows\Fonts\arial.ttf' 2>&1 | Tee-Object -FilePath (Join-Path $build 'host-run.log')
exit $LASTEXITCODE
