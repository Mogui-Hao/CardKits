# SPDX-License-Identifier: MIT
param(
  [string]$PythonMini = '',
  [string]$BuildDir = ''
)
$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent $PSScriptRoot
if (-not $PythonMini) { $PythonMini = Join-Path $repo 'tools\spikes\appcontainer-python\build\python-mini' }
if (-not $BuildDir) { $BuildDir = Join-Path $repo 'build' }
$pythonExe = Join-Path $PythonMini 'python.exe'
if (-not (Test-Path -LiteralPath $pythonExe)) {
  throw "python-mini not found: $pythonExe. Build it first with tools/spikes/appcontainer-python/run.ps1 -RebuildMini -PythonHome <python-home>."
}
$sdkPython = Join-Path $repo 'sdk-python'
$sdkBuild = Join-Path $BuildDir 'sdk-python'
$providers = Join-Path $env:LOCALAPPDATA 'CardKit\providers'
$writable = Join-Path $env:LOCALAPPDATA 'CardKit\writable'
New-Item -ItemType Directory -Force -Path $providers, $writable | Out-Null
$samples = @(
  @{ file = 'clock.json';   card = 'com.example.clock';   name = 'cardkit.clock';   script = (Join-Path $repo 'samples\clock-python\main.py');   dir = (Join-Path $repo 'samples\clock-python') },
  @{ file = 'weather.json'; card = 'com.example.weather'; name = 'cardkit.weather'; script = (Join-Path $repo 'samples\weather-python\main.py'); dir = (Join-Path $repo 'samples\weather-python') }
)
foreach ($s in $samples) {
  if (-not (Test-Path -LiteralPath $s.dir)) { throw "sample directory missing: $($s.dir)" }
  $allowed = @($PythonMini, $sdkPython, $sdkBuild, $s.dir) | ForEach-Object { [ordered]@{ path = $_; access = 'RX' } }
  $manifest = [ordered]@{
    card_type = $s.card
    exe = $pythonExe
    args = @($s.script)
    appcontainer_name = $s.name
    allowed_dirs = $allowed
    writable_dirs = @([ordered]@{ path = $writable; access = 'M' })
  }
  $manifest | ConvertTo-Json -Depth 8 | Set-Content -LiteralPath (Join-Path $providers $s.file) -Encoding utf8
}
Write-Host "Installed sample manifests to $providers"
Write-Host "Run host: .\$BuildDir\host\Release\cardkit-host.exe"
