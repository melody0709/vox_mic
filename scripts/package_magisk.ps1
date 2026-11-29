[CmdletBinding()]
param(
    [string]$ApkPath = "",
    [string]$OutputDir = ""
)

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

$RepoRoot = Split-Path -Parent $PSScriptRoot
$VersionHeader = Join-Path $RepoRoot "src\version.h"
$GradleFile = Join-Path $RepoRoot "android_app\app\build.gradle"
$TemplateDir = Join-Path $RepoRoot "packaging\magisk\voxmic_source_persistent"
$StagingDir = Join-Path $RepoRoot "build\cmake\x64-release\magisk-staging"

$verText = [System.IO.File]::ReadAllText($VersionHeader)
$verMatch = [regex]::Match($verText, 'APP_VERSION\s+"([0-9]+\.[0-9]+\.[0-9]+)"')
if (!$verMatch.Success) {
    throw "Cannot parse APP_VERSION from $VersionHeader"
}
$Version = $verMatch.Groups[1].Value

$gradleText = [System.IO.File]::ReadAllText($GradleFile)
$codeMatch = [regex]::Match($gradleText, 'versionCode\s+([0-9]+)')
if (!$codeMatch.Success) {
    throw "Cannot parse versionCode from $GradleFile"
}
$VersionCode = $codeMatch.Groups[1].Value

if ([string]::IsNullOrWhiteSpace($ApkPath)) {
    $ApkPath = Join-Path $RepoRoot "android_app\app\build\outputs\apk\release\VoxMic_Source-v$Version.apk"
}
if (!(Test-Path -LiteralPath $ApkPath -PathType Leaf)) {
    throw "Release APK not found: $ApkPath. Run gradlew.bat assembleRelease first."
}

if ([string]::IsNullOrWhiteSpace($OutputDir)) {
    $OutputDir = Join-Path $RepoRoot "build\packages"
}
New-Item -ItemType Directory -Path $OutputDir -Force | Out-Null

if (Test-Path -LiteralPath $StagingDir) {
    Remove-Item -LiteralPath $StagingDir -Recurse -Force
}
New-Item -ItemType Directory -Path $StagingDir -Force | Out-Null

foreach ($item in Get-ChildItem -LiteralPath $TemplateDir -Force) {
    Copy-Item -LiteralPath $item.FullName -Destination $StagingDir -Recurse -Force
}

$privAppDir = Join-Path $StagingDir "system\priv-app\VoxMicSource"
New-Item -ItemType Directory -Path $privAppDir -Force | Out-Null
Copy-Item -LiteralPath $ApkPath -Destination (Join-Path $privAppDir "VoxMicSource.apk") -Force

$modulePropPath = Join-Path $StagingDir "module.prop"
$moduleProp = @(
    "id=voxmic_source_persistent"
    "name=VoxMic Source Persistent"
    "version=v$Version"
    "versionCode=$VersionCode"
    "author=VoxMic"
    "description=Installs VoxMic Source as a persistent privileged system app (oom_score_adj=-800) immune to LMKD and MIUI background kills."
) -join "`n"
$utf8NoBom = New-Object System.Text.UTF8Encoding($false)
[System.IO.File]::WriteAllText($modulePropPath, $moduleProp + "`n", $utf8NoBom)

# Normalize all text files (.sh, .xml, .prop) to LF without BOM for Android sh.
$textExts = @(".sh", ".xml", ".prop")
foreach ($file in Get-ChildItem -LiteralPath $StagingDir -Recurse -File) {
    if ($textExts -contains $file.Extension.ToLowerInvariant()) {
        $raw = [System.IO.File]::ReadAllText($file.FullName)
        $lf = $raw.Replace("`r`n", "`n").Replace("`r", "`n")
        [System.IO.File]::WriteAllText($file.FullName, $lf, $utf8NoBom)
    }
}

$zipName = "voxmic-source-magisk-v$Version.zip"
$zipPath = Join-Path $OutputDir $zipName
if (Test-Path -LiteralPath $zipPath) {
    Remove-Item -LiteralPath $zipPath -Force
}

Add-Type -AssemblyName System.IO.Compression
Add-Type -AssemblyName System.IO.Compression.FileSystem

$zip = [System.IO.Compression.ZipFile]::Open($zipPath, [System.IO.Compression.ZipArchiveMode]::Create)
try {
    $baseLen = $StagingDir.TrimEnd('\', '/').Length + 1
    foreach ($file in Get-ChildItem -LiteralPath $StagingDir -Recurse -File) {
        $rel = $file.FullName.Substring($baseLen).Replace('\', '/')
        [System.IO.Compression.ZipFileExtensions]::CreateEntryFromFile(
            $zip, $file.FullName, $rel, [System.IO.Compression.CompressionLevel]::Optimal) | Out-Null
    }
}
finally {
    $zip.Dispose()
}

$sha = (Get-FileHash -LiteralPath $zipPath -Algorithm SHA256).Hash.ToLowerInvariant()
[System.IO.File]::WriteAllText("$zipPath.sha256", "$sha *$zipName`n", $utf8NoBom)

Write-Output "Magisk module packaged: $zipPath (sha256=$sha)"
