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

# -OutDir may be relative to the repo (CI) or an absolute path (local testing);
# Join-Path would happily glue "/tmp/x" onto the repo root, so decide once.
$outBase = if ([System.IO.Path]::IsPathRooted($OutDir)) { $OutDir } else { Join-Path $root $OutDir }
if (-not (Test-Path $outBase)) { New-Item -ItemType Directory -Path $outBase -Force | Out-Null }

$stage = Join-Path $outBase "jhp-$Version-win64"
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

# QuickJS is compiled into jhp8ts.dll, so its MIT notice has to travel with the
# binaries. The source tree is fetched at configure time, not committed, so read
# its location back from the CMake cache. Never fatal: a missing notice is worth
# a warning, not a broken release.
try {
    $qjsDir = $null
    $cache = Join-Path $root (Join-Path $BuildDir "CMakeCache.txt")
    if (Test-Path $cache) {
        $m = Select-String -Path $cache -Pattern '^JHP_QUICKJS_DIR:PATH=(.+)$' | Select-Object -First 1
        if ($m) { $qjsDir = $m.Matches[0].Groups[1].Value.Trim() }
    }
    if (-not $qjsDir) { $qjsDir = $env:JHP_QUICKJS_DIR }
    $qjsLicense = if ($qjsDir) { Join-Path $qjsDir "LICENSE" } else { $null }
    if ($qjsLicense -and (Test-Path $qjsLicense)) {
        $qjsVer = "unknown"
        $hdr = Join-Path $qjsDir "quickjs.h"
        if (Test-Path $hdr) {
            $nums = @()
            foreach ($k in @("QJS_VERSION_MAJOR", "QJS_VERSION_MINOR", "QJS_VERSION_PATCH")) {
                $mm = Select-String -Path $hdr -Pattern ("#define\s+" + $k + "\s+(\d+)") | Select-Object -First 1
                if ($mm) { $nums += $mm.Matches[0].Groups[1].Value }
            }
            if ($nums.Count -eq 3) { $qjsVer = ($nums -join ".") }
        }
        $head = "QuickJS (quickjs-ng) $qjsVer - https://github.com/quickjs-ng/quickjs`r`n"
        $head += "Statically linked into jhp8ts.dll and libjhp.dll.`r`n`r`n"
        Set-Content -Path (Join-Path $stage "LICENSE-QuickJS.txt") `
                    -Value ($head + (Get-Content $qjsLicense -Raw)) -Encoding utf8
        Write-Host ("quickjs licence bundled (engine {0})" -f $qjsVer)
    } else {
        Write-Warning "QuickJS LICENSE not found (JHP_QUICKJS_DIR=$qjsDir); LICENSE-QuickJS.txt skipped"
    }
} catch {
    Write-Warning ("could not bundle the QuickJS licence: " + $_)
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

$zip = Join-Path $outBase "jhp-$Version-win64.zip"
if (Test-Path $zip) { Remove-Item $zip -Force }
Compress-Archive -Path $stage -DestinationPath $zip -CompressionLevel Optimal

$size = (Get-Item $zip).Length
Write-Host ("packaged {0} ({1:N1} KiB)" -f $zip, ($size / 1KB))
Get-ChildItem -Path $stage | Select-Object Name, Length | Format-Table -AutoSize
