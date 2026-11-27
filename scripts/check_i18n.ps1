# check_i18n.ps1 — verify every tr()/translate() string in the source exists in the .ts catalogs.
#
# The app keeps ALL messages in a single "Runtime" context (see uilanguage.cpp),
# so a plain `lupdate -no-obsolete` run is not usable as a diff. Instead this
# script runs lupdate into a throwaway file and compares the *set of source
# strings* against i18n/yumu_en.ts and i18n/yumu_zh_TW.ts.
#
# Usage:
#   powershell -File scripts\check_i18n.ps1                # auto-detect lupdate under C:\Qt\*\msvc*\bin
#   powershell -File scripts\check_i18n.ps1 -Lupdate "C:\Qt\6.11.0\msvc2022_64\bin\lupdate.exe"
#
# Exit code 0 = both catalogs cover every source string; 1 = entries missing.

param(
    [string]$Lupdate = ""
)

$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent $PSScriptRoot

# --- locate lupdate ---------------------------------------------------------
if (-not $Lupdate) {
    $candidates = @()
    $cmd = Get-Command lupdate.exe -ErrorAction SilentlyContinue
    if ($cmd) { $candidates += $cmd.Source }
    $candidates += Get-ChildItem 'C:\Qt' -Directory -ErrorAction SilentlyContinue |
        ForEach-Object { Get-ChildItem $_.FullName -Directory -ErrorAction SilentlyContinue } |
        Where-Object { $_.Name -match 'msvc|mingw' } |
        ForEach-Object { Join-Path $_.FullName 'bin\lupdate.exe' } |
        Where-Object { Test-Path $_ } |
        Sort-Object -Descending
    if ($candidates) { $Lupdate = $candidates[0] }
}
if (-not $Lupdate -or -not (Test-Path $Lupdate)) {
    Write-Error "lupdate.exe not found. Pass -Lupdate <path>."
    exit 2
}
Write-Host "Using lupdate: $Lupdate"

# --- extract source strings straight from the code --------------------------
$tmpDir = Join-Path ([System.IO.Path]::GetTempPath()) ("yumu_i18n_check_" + [guid]::NewGuid().ToString("N"))
New-Item -ItemType Directory -Path $tmpDir | Out-Null
try {
    $freshTs = Join-Path $tmpDir "fresh.ts"
    $sources = Get-ChildItem (Join-Path $repo 'src') -Filter *.cpp | ForEach-Object { $_.FullName }
    $sources += Get-ChildItem (Join-Path $repo 'src') -Filter *.h | ForEach-Object { $_.FullName }
    & $Lupdate -no-ui-lines -locations none @sources -ts $freshTs *> $null
    if (-not (Test-Path $freshTs)) { throw "lupdate did not produce $freshTs" }

    [xml]$fresh = Get-Content $freshTs -Raw -Encoding UTF8
    $codeSources = @()
    foreach ($ctx in @($fresh.TS.context)) {
        foreach ($msg in @($ctx.message)) { $codeSources += [string]$msg.source }
    }
    $codeSources = $codeSources | Sort-Object -Unique
    Write-Host "Unique source strings in code: $($codeSources.Count)"

    $fail = $false
    foreach ($lang in @('yumu_en.ts', 'yumu_zh_TW.ts')) {
        $path = Join-Path $repo "i18n\$lang"
        [xml]$doc = Get-Content $path -Raw -Encoding UTF8
        $catalog = @{}
        foreach ($ctx in @($doc.TS.context)) {
            foreach ($msg in @($ctx.message)) { $catalog[[string]$msg.source] = $true }
        }
        $missing = $codeSources | Where-Object { -not $catalog.ContainsKey($_) }
        if ($missing.Count -gt 0) {
            $fail = $true
            Write-Host ""
            Write-Host "MISSING $($missing.Count) string(s) in i18n/$lang :" -ForegroundColor Red
            foreach ($m in $missing) { Write-Host ("  - " + ($m -replace "`r?`n", ' ')) }
        } else {
            Write-Host "i18n/$lang : OK (all $($codeSources.Count) source strings present)"
        }
    }
    if ($fail) {
        Write-Host ""
        Write-Host "Add the missing source strings to the Runtime context of both .ts files." -ForegroundColor Yellow
        exit 1
    }
    exit 0
} finally {
    Remove-Item -Recurse -Force $tmpDir -ErrorAction SilentlyContinue
}
