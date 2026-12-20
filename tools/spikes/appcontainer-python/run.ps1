# SPDX-License-Identifier: MIT
# Rebuild and run Spike 2 (AppContainer + minimal Python 3.13 runtime + Pillow).
# -RebuildMini recopies python-mini (~213MB, one-off) from the directory given by -PythonHome or $env:CARDKIT_SPIKE_PYTHON_HOME.
# Compiler: set $env:MINGW_GXX or pass -Compiler; falls back to `g++` on PATH.
param([switch]$RebuildMini, [string]$Compiler = $env:MINGW_GXX, [string]$PythonHome = $env:CARDKIT_SPIKE_PYTHON_HOME)
$ErrorActionPreference = 'Stop'
if (-not $Compiler) { $Compiler = 'g++' }
$dir = Split-Path -Parent $MyInvocation.MyCommand.Path
$build = Join-Path $dir 'build'
New-Item -ItemType Directory -Force -Path $build | Out-Null
& $Compiler -std=c++20 -O1 -static -static-libgcc -static-libstdc++ -municode -D_WIN32_WINNT=0x0A00 (Join-Path $dir 'spike_python.cpp') -o (Join-Path $build 'spike_python.exe') -luserenv -ladvapi32 -luser32 -lole32 -luuid -lshell32
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
$launcher = Join-Path $build 'spike_python.exe'
$mini = Join-Path $build 'python-mini'
$pythonExe = Join-Path $mini 'python.exe'
if ($RebuildMini -or -not (Test-Path $pythonExe)) {
    if (-not $PythonHome) { throw 'Set CARDKIT_SPIKE_PYTHON_HOME (or pass -PythonHome <dir>) to a Python 3.13 installation to rebuild python-mini.' }
    & $launcher --full-python-home $PythonHome --prepare-mini $mini
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
}
Copy-Item (Join-Path $dir 'test_task.py') (Join-Path $build 'test_task.py') -Force
$outDir = Join-Path $build 'out'
if (Test-Path $outDir) { Remove-Item -Recurse -Force $outDir -ErrorAction SilentlyContinue }
$font = Join-Path $env:SystemRoot 'Fonts\arial.ttf'
& $launcher --python $pythonExe --script (Join-Path $build 'test_task.py') --out $outDir --font $font 2>&1 | Tee-Object -FilePath (Join-Path $build 'host-run.log')
exit $LASTEXITCODE
