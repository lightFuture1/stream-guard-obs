param(
    [Parameter(Mandatory=$true)][ValidatePattern('^[0-9A-Fa-f]{40}$')][string]$CertificateThumbprint,
    [string]$TimestampUrl = 'http://timestamp.digicert.com'
)
$ErrorActionPreference = 'Stop'
$nativeRoot = $PSScriptRoot
$projectRoot = Split-Path -Parent $nativeRoot
$version = Get-Content -LiteralPath (Join-Path $nativeRoot 'version.json') -Raw | ConvertFrom-Json
$packageRoot = Join-Path $nativeRoot "stage-$($version.version)\stream-guard"
$certificate = Get-Item -LiteralPath "Cert:\CurrentUser\My\$CertificateThumbprint" -ErrorAction Stop
if (-not $certificate.HasPrivateKey -or $certificate.NotAfter -le (Get-Date) -or $certificate.NotBefore -gt (Get-Date)) {
    throw 'The selected certificate must be current and have an accessible private key.'
}
$eku = $certificate.Extensions | Where-Object { $_ -is [System.Security.Cryptography.X509Certificates.X509EnhancedKeyUsageExtension] }
if (-not ($eku.EnhancedKeyUsages | Where-Object { $_.Value -eq '1.3.6.1.5.5.7.3.3' })) {
    throw 'The selected certificate is not a code-signing certificate.'
}
$sdkBin = 'C:\Program Files (x86)\Windows Kits\10\bin'
$sdk = Get-ChildItem -LiteralPath $sdkBin -Directory | Sort-Object Name -Descending | Where-Object {
    Test-Path -LiteralPath (Join-Path $_.FullName 'x64\signtool.exe')
} | Select-Object -First 1
if (-not $sdk) { throw 'Windows SDK SignTool was not found.' }
$signTool = Join-Path $sdk.FullName 'x64\signtool.exe'
$python = Join-Path $projectRoot '.venv\Scripts\python.exe'
$compiler = Join-Path $nativeRoot 'tools\nsis-3.13\makensis.exe'
& (Join-Path $nativeRoot 'check-release.ps1') -PackageRoot $packageRoot
foreach ($dependency in Get-ChildItem -LiteralPath $packageRoot -Filter '*.dll' -File | Where-Object Name -ne 'stream-guard.dll') {
    $signature = Get-AuthenticodeSignature -LiteralPath $dependency.FullName
    if ($signature.Status -ne 'Valid') { throw "Dependency requires a trusted upstream build: $($dependency.Name)" }
}
$plugin = Join-Path $packageRoot 'stream-guard.dll'
& $signTool sign /sha1 $CertificateThumbprint /fd SHA256 /tr $TimestampUrl /td SHA256 $plugin
if ($LASTEXITCODE) { throw 'Plugin signing failed' }
& $signTool verify /pa /all $plugin
if ($LASTEXITCODE) { throw 'Plugin trust verification failed' }
# Trust is verified before testing. No trust store or Windows protection
# settings are modified. A self-signed development certificate is insufficient.
& (Join-Path $nativeRoot 'check-release.ps1') -PackageRoot $packageRoot -RequireSigned
& $python (Join-Path $nativeRoot 'smoke_obs.py') --audio
if ($LASTEXITCODE) { throw 'The signed plugin did not pass the native OBS audio tests.' }
& (Join-Path $nativeRoot 'check-release.ps1') -PackageRoot $packageRoot -RequireSigned -RequireAudioTest
& $python (Join-Path $nativeRoot 'package.py') --no-test-zip
if ($LASTEXITCODE) { throw 'Payload assembly failed.' }
Push-Location $nativeRoot
try {
    & $compiler /V3 /INPUTCHARSET UTF8 /DSG_SIGNED_RELEASE "/DSG_SIGNTOOL=$signTool" "/DSG_SIGN_CERT=$CertificateThumbprint" "/DSG_TIMESTAMP=$TimestampUrl" installer.nsi
    if ($LASTEXITCODE) { throw 'Installer compilation or uninstaller signing failed.' }
} finally { Pop-Location }
$installer = Join-Path $projectRoot "dist\StreamGuard-OBS-$($version.version)-Setup.exe"
& $signTool sign /sha1 $CertificateThumbprint /fd SHA256 /tr $TimestampUrl /td SHA256 $installer
if ($LASTEXITCODE) { throw 'Installer signing failed.' }
& $signTool verify /pa /all $installer
if ($LASTEXITCODE) { throw 'Installer trust verification failed.' }
Write-Output "Signed, verified and audio-tested installer: $installer"
