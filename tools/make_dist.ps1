# Builds the playable release: the game folder from the original disc image (tools\build.py: the disc's
# program and data, otvdm, our winmm.dll, launcher, settings and readme) and the zip.
# Usage: powershell -ExecutionPolicy Bypass -File tools/make_dist.ps1
# Needs the disc image (see tools\build.py), Python 3, 7-Zip and Visual Studio 2022 (C++).
# Writes dist\LionKingActivityCenter\ and dist\Lion-King-Activity-Center-Revived.zip.
$ErrorActionPreference = "Stop"

$root = Split-Path -Parent $PSScriptRoot
$dist = Join-Path $root "dist"
$game = Join-Path $dist "LionKingActivityCenter"
$zip = Join-Path $dist "Lion-King-Activity-Center-Revived.zip"
$sevenZip = "$env:ProgramFiles\7-Zip\7z.exe"
if (-not (Test-Path $sevenZip)) { throw "7-Zip not found: $sevenZip" }

& (Join-Path $root "build.bat")
if ($LASTEXITCODE) { throw "build failed" }

Remove-Item $dist -Recurse -Force -ErrorAction SilentlyContinue
python (Join-Path $root "tools\build.py") --out $game
if ($LASTEXITCODE) { throw "tools\build.py failed (it checks that every required file is there)" }
# the program and its data, nothing a test run may have left there
$lkac = Join-Path $game "LKAC"
$count = (Get-ChildItem $lkac -File -Recurse).Count
if ($count -ne 2611) { throw "LKAC: $count files instead of 2611" }
if (Get-ChildItem (Join-Path $game "otvdm\WINDOWS") -File -Recurse -Filter "LKAC.INI") { throw "players' data in the release" }

& $sevenZip a -tzip -mx=7 "-mmt=$([Environment]::ProcessorCount / 2)" $zip $game | Out-Null
if ($LASTEXITCODE) { throw "zip failed" }
Write-Output "$zip ($([math]::Round((Get-Item $zip).Length / 1MB)) MB)"
