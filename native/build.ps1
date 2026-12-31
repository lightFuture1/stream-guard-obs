param([string]$ObsDirectory, [switch]$BuildTests)
$ErrorActionPreference = 'Stop'
$nativeRoot = $PSScriptRoot
$projectRoot = Split-Path -Parent $nativeRoot
$version = Get-Content -LiteralPath (Join-Path $nativeRoot 'version.json') -Raw | ConvertFrom-Json
if (-not $ObsDirectory) {
    $candidates = @((Join-Path $env:USERPROFILE 'AppData\Local\Programs\OBS Studio'),
                    'C:\Program Files\obs-studio','C:\Program Files\OBS Studio')
    $ObsDirectory = $candidates | Where-Object { Test-Path -LiteralPath (Join-Path $_ 'bin\64bit\obs.dll') } | Select-Object -First 1
}
if (-not $ObsDirectory) { throw 'OBS not found. Pass -ObsDirectory with its installation folder.' }
@('#pragma once',"#define SG_VERSION `"$($version.version)`"") | Set-Content -LiteralPath (Join-Path $nativeRoot 'src\version.hpp') -Encoding utf8
@("!define SG_VERSION `"$($version.version)`"","!define SG_VERSION_NUM `"$($version.version).0`"","!define SG_MIN_OBS $($version.minimum_obs_major)") | Set-Content -LiteralPath (Join-Path $nativeRoot 'version.nsh') -Encoding utf8
$buildRoot = Join-Path $nativeRoot 'build'
$stageRoot = Join-Path $nativeRoot "stage-$($version.version)\stream-guard"
New-Item -ItemType Directory -Force -Path $buildRoot,$stageRoot,(Join-Path $stageRoot 'data') | Out-Null
$vswhere = 'C:\Program Files (x86)\Microsoft Visual Studio\Installer\vswhere.exe'
$vsRoot = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $vsRoot) { throw 'Visual Studio C++ Build Tools are required to build from source.' }
$toolRoot = (Get-ChildItem -LiteralPath (Join-Path $vsRoot 'VC\Tools\MSVC') -Directory | Sort-Object Name -Descending | Select-Object -First 1).FullName
$sdkRoot = 'C:\Program Files (x86)\Windows Kits\10'
$sdkVersion = (Get-ChildItem -LiteralPath (Join-Path $sdkRoot 'Include') -Directory | Where-Object {
    $_.Name -match '^10\.\d+\.\d+\.\d+$' -and
    (Test-Path -LiteralPath (Join-Path $sdkRoot "bin\$($_.Name)\x64\rc.exe")) -and
    (Test-Path -LiteralPath (Join-Path $sdkRoot "Lib\$($_.Name)\um\x64\kernel32.lib"))
} | Sort-Object { [version]$_.Name } -Descending | Select-Object -First 1).Name
if (-not $sdkVersion) { throw 'A Windows SDK with x64 libraries and the resource compiler is required.' }
$env:INCLUDE = @((Join-Path $toolRoot 'include'),(Join-Path $sdkRoot "Include\$sdkVersion\ucrt"),(Join-Path $sdkRoot "Include\$sdkVersion\shared"),(Join-Path $sdkRoot "Include\$sdkVersion\um")) -join ';'
$env:LIB = @((Join-Path $toolRoot 'lib\x64'),(Join-Path $sdkRoot "Lib\$sdkVersion\ucrt\x64"),(Join-Path $sdkRoot "Lib\$sdkVersion\um\x64")) -join ';'
$compilerRoot = Join-Path $toolRoot 'bin\Hostx64\x64'
$env:PATH = $compilerRoot + ';' + $env:PATH
foreach ($library in @('obs','obs-frontend-api')) {
    $obsDll = Join-Path $ObsDirectory "bin\64bit\$library.dll"
    if (-not (Test-Path -LiteralPath $obsDll)) { throw "OBS runtime not found: $obsDll" }
    $exports = & (Join-Path $compilerRoot 'dumpbin.exe') /nologo /exports $obsDll
    $names = foreach ($line in $exports) { if ($line -match '^\s+\d+\s+[0-9A-F]+\s+[0-9A-F]+\s+(\w+)') { $Matches[1] } }
    @("LIBRARY $library.dll",'EXPORTS') + $names | Set-Content -LiteralPath (Join-Path $buildRoot "$library.def") -Encoding ascii
    foreach ($extension in @('lib','exp')) {
        $generated = Join-Path $buildRoot "$library.$extension"
        if (Test-Path -LiteralPath $generated) { Remove-Item -LiteralPath $generated -Force }
    }
    & (Join-Path $compilerRoot 'lib.exe') /nologo /machine:x64 "/def:$buildRoot\$library.def" "/out:$buildRoot\$library.lib"
    if ($LASTEXITCODE) { throw 'Failed to create OBS import library.' }
}
$arguments = @('/nologo','/std:c++17','/EHsc','/utf-8','/O2','/MT','/W4','/wd4201','/DNOMINMAX',"/I$nativeRoot\vendor", "/I$nativeRoot\vendor\obs", "/I$nativeRoot\src")
Push-Location $buildRoot
try {
    $generatedDll = Join-Path $stageRoot 'stream-guard.dll'
    if (Test-Path -LiteralPath $generatedDll) { Remove-Item -LiteralPath $generatedDll -Force }
    $parts = [version]$version.version
    $resourceCompiler = Join-Path $sdkRoot "bin\$sdkVersion\x64\rc.exe"
    & $resourceCompiler /nologo "/dSG_MAJOR=$($parts.Major)" "/dSG_MINOR=$($parts.Minor)" "/dSG_PATCH=$($parts.Build)" /fo plugin.res "$nativeRoot\src\plugin.rc"
    if ($LASTEXITCODE) { throw 'Windows version resource compilation failed.' }
    & (Join-Path $compilerRoot 'cl.exe') @arguments /LD "$nativeRoot\src\plugin.cpp" "/Fe:$stageRoot\stream-guard.dll" /link plugin.res "$buildRoot\obs.lib" "$buildRoot\obs-frontend-api.lib" "/IMPLIB:$buildRoot\stream-guard.lib" /DYNAMICBASE /NXCOMPAT
    if ($LASTEXITCODE) { throw 'Native plugin compilation failed.' }
    if ($BuildTests) {
        $testExe = Join-Path $buildRoot 'test-engine.exe'
        if (Test-Path -LiteralPath $testExe) { Remove-Item -LiteralPath $testExe -Force }
        & (Join-Path $compilerRoot 'cl.exe') @arguments "$nativeRoot\src\test_engine.cpp" "/Fe:$testExe"
        if ($LASTEXITCODE) { throw 'Native engine test compilation failed.' }
    }
} finally { Pop-Location }
$binary = $stageRoot
$vosk = Join-Path $projectRoot '.venv\Lib\site-packages\vosk'
foreach ($file in @('libvosk.dll','libgcc_s_seh-1.dll','libstdc++-6.dll','libwinpthread-1.dll')) {
    Copy-Item -LiteralPath (Join-Path $vosk $file) -Destination $binary -Force
}
Copy-Item -LiteralPath (Join-Path $projectRoot 'models'),(Join-Path $projectRoot 'presets'),(Join-Path $nativeRoot 'locale') -Destination (Join-Path $stageRoot 'data') -Recurse -Force
$licenses = Join-Path $stageRoot 'data\licenses'
New-Item -ItemType Directory -Path $licenses -Force | Out-Null
Copy-Item -LiteralPath (Join-Path $nativeRoot 'vendor\obs\COPYING') -Destination (Join-Path $licenses 'OBS-GPL-2.0.txt') -Force
Copy-Item -LiteralPath (Join-Path $nativeRoot 'vendor\json-LICENSE.MIT'),(Join-Path $nativeRoot 'vendor\vosk-LICENSE'),(Join-Path $nativeRoot 'vendor\wordlist-LICENSE') -Destination $licenses -Force
Write-Output "Built native plugin: $stageRoot"
