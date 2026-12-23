# package_win.ps1 - assemble the Windows release zip
#
#   pwsh -File tools/package_win.ps1 -BuildDir build -Config Release -OutDir dist
#
# The layout mirrors an official PHP zip build:
#
#   jhp.exe jhp-win.exe jhp-cgi.exe jhp-fpm.exe jhpdbg.exe
#   jhp8ts.dll  jhp8apache2_4.dll  libjhp.dll
#   lib\libjhp.lib  include\libjhp.h ...
#   ext\jhp_*.dll
#   jhp.ini-production / jhp.ini-development / jhp.ini
#   examples\ sapi\ docs\ README.md
param(
    [string]$BuildDir = "build",
    [string]$Config = "Release",
    [string]$OutDir = "dist",
    [string]$Version = ""
)

$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $PSScriptRoot

if (-not $Version) {
    $cmake = Join-Path $root "CMakeLists.txt"
    if (Test-Path $cmake) {
        $m = Select-String -Path $cmake -Pattern 'VERSION\s+([0-9]+\.[0-9]+\.[0-9]+)' | Select-Object -First 1
        if ($m) { $Version = $m.Matches[0].Groups[1].Value }
    }
    if (-not $Version) { $Version = "0.0.0" }
}

$bin = Join-Path $root (Join-Path $BuildDir "bin")
if (-not (Test-Path $bin)) { throw "build output not found: $bin" }

$stage = Join-Path $root (Join-Path $OutDir "jhp-$Version-win64")
if (Test-Path $stage) { Remove-Item $stage -Recurse -Force }
New-Item -ItemType Directory -Path $stage | Out-Null
New-Item -ItemType Directory -Path (Join-Path $stage "ext") | Out-Null
New-Item -ItemType Directory -Path (Join-Path $stage "logs") | Out-Null
New-Item -ItemType Directory -Path (Join-Path $stage "sessions") | Out-Null

# executables
Get-ChildItem -Path $bin -Filter "jhp*.exe" | ForEach-Object {
    Copy-Item $_.FullName (Join-Path $stage $_.Name)
}
# the shared runtime and the Apache module
Get-ChildItem -Path $bin -Filter "*.dll" | ForEach-Object {
    Copy-Item $_.FullName (Join-Path $stage $_.Name)
}
# the embedding library, its import library and the headers
if (-not (Test-Path (Join-Path $bin "libjhp.dll"))) {
    Write-Warning "libjhp.dll is missing: the build was configured with -DJHP_BUILD_EMBED=OFF"
}
$libDir = Join-Path $root (Join-Path $BuildDir "lib")
if (Test-Path $libDir) {
    $stageLib = Join-Path $stage "lib"
    New-Item -ItemType Directory -Path $stageLib | Out-Null
    Get-ChildItem -Path $libDir -Filter "*.lib" | ForEach-Object {
        Copy-Item $_.FullName (Join-Path $stageLib $_.Name)
    }
}
$incDir = Join-Path $root "include"
if (Test-Path $incDir) {
    $stageInc = Join-Path $stage "include"
    New-Item -ItemType Directory -Path $stageInc | Out-Null
    Get-ChildItem -Path $incDir -Filter "*.h" | ForEach-Object {
        Copy-Item $_.FullName (Join-Path $stageInc $_.Name)
    }
}

# extensions
$extDir = Join-Path $bin "ext"
if (Test-Path $extDir) {
    Get-ChildItem -Path $extDir -Filter "*.dll" | ForEach-Object {
        Copy-Item $_.FullName (Join-Path $stage ("ext\" + $_.Name))
    }
}

# configuration and docs
foreach ($f in @("jhp.ini-production", "jhp.ini-development")) {
    $p = Join-Path $root $f
    if (Test-Path $p) { Copy-Item $p (Join-Path $stage $f) }
}
Copy-Item (Join-Path $root "jhp.ini-production") (Join-Path $stage "jhp.ini")
foreach ($d in @("examples", "sapi", "docs")) {
    $p = Join-Path $root $d
    if (Test-Path $p) { Copy-Item $p (Join-Path $stage $d) -Recurse }
}
foreach ($f in @("README.md", "LICENSE")) {
    $p = Join-Path $root $f
    if (Test-Path $p) { Copy-Item $p (Join-Path $stage $f) }
}

# a ready-to-run demo, so "jhp.exe examples\hello.jhp" works out of the box
Set-Content -Path (Join-Path $stage "run-demo.cmd") -Encoding ASCII -Value @"
@echo off
rem Quick smoke test for the JHP Windows build
"%~dp0jhp.exe" -v
"%~dp0jhp.exe" -m
"%~dp0jhp.exe" "%~dp0examples\hello.jhp"
"@

Set-Content -Path (Join-Path $stage "run-embed-demo.cmd") -Encoding ASCII -Value @"
@echo off
rem libjhp.dll sits next to jhp8ts.dll, which is what a host sees after LoadLibrary
dir /b "%~dp0libjhp.dll" "%~dp0jhp8ts.dll"
"@

$zip = Join-Path $root (Join-Path $OutDir "jhp-$Version-win64.zip")
if (Test-Path $zip) { Remove-Item $zip -Force }
Compress-Archive -Path $stage -DestinationPath $zip -CompressionLevel Optimal

$size = (Get-Item $zip).Length
Write-Host ("packaged {0} ({1:N1} KiB)" -f $zip, ($size / 1KB))
Get-ChildItem -Path $stage | Select-Object Name, Length | Format-Table -AutoSize
