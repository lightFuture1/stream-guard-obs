param([string]$PackageRoot, [switch]$RequireSigned, [switch]$RequireAudioTest)
$ErrorActionPreference = 'Stop'
$version = Get-Content -LiteralPath (Join-Path $PSScriptRoot 'version.json') -Raw | ConvertFrom-Json
if (-not $PackageRoot) { $PackageRoot = Join-Path $PSScriptRoot "stage-$($version.version)\stream-guard" }
$required = @('stream-guard.dll','libvosk.dll','libgcc_s_seh-1.dll','libstdc++-6.dll','libwinpthread-1.dll',
              'data\locale\en-US.ini','data\locale\ru-RU.ini','data\presets\risk-ru.txt','data\presets\risk-en.txt',
              'data\models\vosk-model-small-ru-0.22\am\final.mdl','data\models\vosk-model-small-en-us-0.15\am\final.mdl')
foreach ($relative in $required) {
    if (-not (Test-Path -LiteralPath (Join-Path $PackageRoot $relative) -PathType Leaf)) { throw "Incomplete package: $relative" }
}
if (Test-Path -LiteralPath (Join-Path $PackageRoot 'bin')) { throw 'Legacy bin directory in modern OBS 33 package.' }
$metadata = (Get-Item -LiteralPath (Join-Path $PackageRoot 'stream-guard.dll')).VersionInfo
if ($metadata.ProductName -ne 'Stream Guard for OBS' -or $metadata.ProductVersion -ne $version.version) {
    throw 'Plugin has incorrect Windows product or version resources.'
}
$signatures = foreach ($dll in Get-ChildItem -LiteralPath $PackageRoot -Filter '*.dll' -File) {
    $signature = Get-AuthenticodeSignature -LiteralPath $dll.FullName
    if ($RequireSigned -and $signature.Status -ne 'Valid') { throw "Unsigned or untrusted runtime file: $($dll.Name) ($($signature.Status))" }
    [pscustomobject]@{File=$dll.Name;Status=[string]$signature.Status}
}
if ($RequireAudioTest) {
    $reportPath = Join-Path $PSScriptRoot 'test-output\obs-audio.json'
    if (-not (Test-Path -LiteralPath $reportPath)) { throw 'A passing native OBS audio test is required.' }
    $report = Get-Content -LiteralPath $reportPath -Raw | ConvertFrom-Json
    $hash = (Get-FileHash -LiteralPath (Join-Path $PackageRoot 'stream-guard.dll') -Algorithm SHA256).Hash.ToLowerInvariant()
    if (-not $report.checks_passed -or $report.plugin_sha256 -ne $hash -or $report.version -ne $version.version) {
        throw 'OBS audio test does not match the current plugin binary and version.'
    }
}
[pscustomobject]@{Version=$version.version;Layout='OBS 33 root DLL + data';Files='Complete';Signatures=$signatures;
                 SignedGate=[bool]$RequireSigned;NativeAudioGate=[bool]$RequireAudioTest} | ConvertTo-Json -Depth 4
