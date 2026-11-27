<#
.SYNOPSIS
    Increment or set the Yumu Studio version in every user-facing file.

.DESCRIPTION
    VERSION is the single source of truth for the application version. CMake
    reads it for project(VERSION) and APP_VERSION; this script also updates the
    Inno Setup script and current-version references in README / packaging docs.
    By default the patch component is incremented (2.0.0 -> 2.0.1).

.PARAMETER SetVersion
    Set an explicit MAJOR.MINOR.PATCH version instead of incrementing.
#>
param(
    [ValidatePattern('^\d+\.\d+\.\d+$')]
    [string]$SetVersion = ""
)

$ErrorActionPreference = "Stop"
$projectRoot = Split-Path $PSScriptRoot -Parent
$versionFile = Join-Path $projectRoot "VERSION"

if (-not (Test-Path $versionFile)) {
    throw "VERSION file not found: $versionFile"
}

$oldVersion = ([System.IO.File]::ReadAllText($versionFile)).Trim()
if ($oldVersion -notmatch '^(\d+)\.(\d+)\.(\d+)$') {
    throw "VERSION must be MAJOR.MINOR.PATCH, got: $oldVersion"
}

if ($SetVersion) {
    $newVersion = $SetVersion
} else {
    $major = [int]$Matches[1]
    $minor = [int]$Matches[2]
    $patch = [int]$Matches[3] + 1
    $newVersion = "$major.$minor.$patch"
}

function Update-TextFile {
    param(
        [Parameter(Mandatory = $true)][string]$Path,
        [Parameter(Mandatory = $true)][scriptblock]$Transform
    )
    if (-not (Test-Path $Path)) { return }
    $text = [System.IO.File]::ReadAllText($Path)
    $updated = & $Transform $text
    if ($updated -ne $text) {
        [System.IO.File]::WriteAllText($Path, $updated, [System.Text.UTF8Encoding]::new($false))
    }
}

$utf8NoBom = [System.Text.UTF8Encoding]::new($false)
[System.IO.File]::WriteAllText($versionFile, "$newVersion`r`n", $utf8NoBom)

Update-TextFile (Join-Path $projectRoot "scripts\YumuStudio.iss") {
    param($text)
    [regex]::Replace($text, '(?m)^(#define\s+MyAppVersion\s+)"[^"]*"', "`$1`"$newVersion`"")
}

Update-TextFile (Join-Path $projectRoot "README.md") {
    param($text)
    $text = [regex]::Replace($text, 'version-\d+\.\d+\.\d+-orange', "version-$newVersion-orange")
    $text = [regex]::Replace($text, '\*\*v\d+\.\d+\.\d+\*\*', "**v$newVersion**")
    $text = [regex]::Replace($text, 'YumuStudio-\d+\.\d+\.\d+-Setup\.exe', "YumuStudio-$newVersion-Setup.exe")
    return $text
}

Update-TextFile (Join-Path $projectRoot "docs\MAKE_PORTABLE.md") {
    param($text)
    return [regex]::Replace($text, 'YumuStudio-\d+\.\d+\.\d+-Setup\.exe', "YumuStudio-$newVersion-Setup.exe")
}

Write-Output $newVersion
