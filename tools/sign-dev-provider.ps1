# SPDX-License-Identifier: MIT
param(
  [string]$FilePath = '',
  [string]$Subject = 'CN=CardKit Dev Code Signing',
  [switch]$Cleanup
)
$ErrorActionPreference = 'Stop'
if ($Cleanup) {
  # Remove-Item on CurrentUser Root triggers a UI restriction; certutil removes by thumbprint non-interactively.
  Get-ChildItem Cert:\CurrentUser\Root | Where-Object { $_.Subject -eq $Subject } | ForEach-Object { & certutil.exe -user -delstore Root $_.Thumbprint | Out-Null }
  Get-ChildItem Cert:\CurrentUser\My | Where-Object { $_.Subject -eq $Subject } | Remove-Item -Force -ErrorAction SilentlyContinue
  exit 0
}
if (-not (Test-Path -LiteralPath $FilePath)) { throw "File not found: $FilePath" }
$cert = Get-ChildItem Cert:\CurrentUser\My | Where-Object { $_.Subject -eq $Subject -and $_.HasPrivateKey } | Sort-Object NotAfter -Descending | Select-Object -First 1
if (-not $cert) {
  $cert = New-SelfSignedCertificate -Type CodeSigningCert -Subject $Subject -CertStoreLocation Cert:\CurrentUser\My -KeyUsage DigitalSignature -KeyUsageProperty Sign -TextExtension @('2.5.29.37={text}1.3.6.1.5.5.7.3.3') -NotAfter (Get-Date).AddYears(3) -FriendlyName 'CardKit Dev Code Signing'
  $tempCer = Join-Path ([System.IO.Path]::GetTempPath()) ('cardkit-dev-cert-' + [guid]::NewGuid().ToString('N') + '.cer')
  Export-Certificate -Cert $cert -FilePath $tempCer | Out-Null
  Import-Certificate -FilePath $tempCer -CertStoreLocation Cert:\CurrentUser\Root | Out-Null
  Remove-Item -LiteralPath $tempCer -Force
}
$result = Set-AuthenticodeSignature -FilePath $FilePath -Certificate $cert -HashAlgorithm SHA256
if ($result.Status -ne 'Valid') {
  Write-Error "signing failed: $($result.Status) $($result.StatusMessage)"
  exit 1
}
Write-Output "signed $FilePath"
