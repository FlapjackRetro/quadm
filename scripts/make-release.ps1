# SPDX-License-Identifier: GPL-3.0-or-later
# Builds a Windows release zip of QuadM from a finished build (scripts\setup.ps1 first).
#
#   powershell -ExecutionPolicy Bypass -File scripts\make-release.ps1 [-Version 0.4.0] [-Build build] [-Out dist] [-SourceUrl https://...]
#
# Output: dist\QuadM-<version>-windows.zip, holding one QuadM-<version> folder, flat: the programs
# and everything they read beside them (DECISIONS.md #43, #44). The player adds their AM2R 1.1 zip
# and ROMs (INSTALLATION INSTRUCTIONS.txt says how); quadm-install-am2r downloads the pinned AM2R
# patch data and UndertaleModTool.
# Bundled: the three apworld folders the seed writers read (Zero Mission, Fusion, Super Metroid),
# with their licences, and the licences of everything compiled in. Never bundled: ROMs, AM2R,
# Multisquared, UndertaleModTool.
param(
    [string]$Version = "",
    [string]$Build = "build",
    [string]$Out = "dist",
    [string]$Msys2Root = "C:\msys64",
    [string]$SourceUrl = ""   # where players get QuadM's source (GPL): the public repository
)
$ErrorActionPreference = "Stop"

$Root = Split-Path -Parent $PSScriptRoot
function In-Root([string]$p) { if ([IO.Path]::IsPathRooted($p)) { $p } else { Join-Path $Root $p } }
$BuildDir = In-Root $Build
$OutDir = In-Root $Out
$Deps = Join-Path $Root "deps\src"

if (-not $Version) {
    $m = Select-String -Path (Join-Path $Root "CMakeLists.txt") -Pattern 'project\(QuadM VERSION ([0-9.]+)'
    if (-not $m) { throw "no version in CMakeLists.txt: give -Version" }
    $Version = $m.Matches[0].Groups[1].Value
}
$Name = "QuadM-$Version"
$Stage = Join-Path $OutDir $Name
$Zip = Join-Path $OutDir "$Name-windows.zip"

# git, for licence files a sparse checkout doesn't have on disk (they're read from its commit)
$Git = (Get-Command git -ErrorAction SilentlyContinue).Source
if (-not $Git -and (Test-Path "$Msys2Root\usr\bin\git.exe")) { $Git = "$Msys2Root\usr\bin\git.exe" }

function Need([string]$path, [string]$what) {
    if (-not (Test-Path $path)) { throw "$what not found: $path (run scripts\setup.ps1 first)" }
}

# deps.lock fields by name (tab-separated: name kind platform url ref pin)
$Lock = @{}
foreach ($line in Get-Content (Join-Path $Root "deps.lock")) {
    if ($line.StartsWith("#") -or -not $line.Trim()) { continue }
    $f = $line -split "`t"
    if (-not $Lock.ContainsKey($f[0])) { $Lock[$f[0]] = $f }
}

Write-Host "==> staging $Stage"
if (Test-Path $Stage) { Remove-Item -Recurse -Force $Stage }
if (Test-Path $Zip) { Remove-Item -Force $Zip }
New-Item -ItemType Directory -Force -Path $Stage | Out-Null

# --- programs and the MinGW runtime DLLs the cores need ------------------------------
foreach ($exe in "quadm.exe", "quadm-install-am2r.exe", "quadm-sprites.exe") {
    Need (Join-Path $BuildDir $exe) $exe
    Copy-Item (Join-Path $BuildDir $exe) $Stage
}
Get-ChildItem $BuildDir -Filter *.dll | Where-Object { $_.Name -ne "fake_core.dll" } |
    ForEach-Object { Copy-Item $_.FullName $Stage }

# --- cores -------------------------------------------------------------------------
$Cores = Join-Path $Root "cores"
Need $Cores "cores folder"
New-Item -ItemType Directory -Force -Path (Join-Path $Stage "cores") | Out-Null
$coreDlls = Get-ChildItem $Cores -Filter *.dll
if ($coreDlls.Count -lt 2) { throw "expected the bsnes and mGBA cores in $Cores" }
$coreDlls | ForEach-Object { Copy-Item $_.FullName (Join-Path $Stage "cores") }

# --- QuadM's own data ----------------------------------------------------------------
Need (Join-Path $Root "data\am2r\am2r-cu.sha256") "Community Updates manifest"
Copy-Item (Join-Path $Root "deps.lock") $Stage
Copy-Item -Recurse (Join-Path $Root "data") (Join-Path $Stage "data")
# The packaged hub reads this label at startup. Pass the same version to the apworld build below.
[IO.File]::WriteAllText((Join-Path $Stage "data\quadm-version.txt"), $Version)
New-Item -ItemType Directory -Force -Path (Join-Path $Stage "patches") | Out-Null
Copy-Item -Recurse (Join-Path $Root "patches\am2r") (Join-Path $Stage "patches\am2r")

# The host installs this world into Archipelago's custom_worlds folder.
$Python = Join-Path $Msys2Root "ucrt64\bin\python.exe"
if (-not (Test-Path $Python)) { $Python = "python" }
& $Python (Join-Path $Root "tools\apworld\build.py") --version $Version --out (Join-Path $Stage "quadm.apworld")
if ($LASTEXITCODE -ne 0) { throw "building quadm.apworld failed" }

# --- the apworld files the seed writers and quadm-sprites read -----------------------------
foreach ($rel in "mzm-apworld", "fusion-apworld\worlds\metroidfusion", "archipelago\worlds\sm") {
    $src = Join-Path $Deps $rel
    Need $src "apworld folder"
    $dst = Join-Path $Stage "deps\src\$rel"
    New-Item -ItemType Directory -Force -Path (Split-Path -Parent $dst) | Out-Null
    Copy-Item -Recurse $src $dst
}
Get-ChildItem (Join-Path $Stage "deps") -Recurse -Force -Directory |
    Where-Object { $_.Name -in ".git", "__pycache__", ".github" } |
    Sort-Object { $_.FullName.Length } -Descending |
    ForEach-Object { if (Test-Path $_.FullName) { Remove-Item -Recurse -Force $_.FullName } }

# --- licences ------------------------------------------------------------------------
$Lic = Join-Path $Stage "licenses"
New-Item -ItemType Directory -Force -Path $Lic | Out-Null
Copy-Item (Join-Path $Root "LICENSE") (Join-Path $Stage "LICENSE.txt")

# name in deps.lock, what it is, the folders under deps\src to look in
$third = @(
    @("sdl", "SDL 3 (compiled into quadm.exe)", @("sdl")),
    @("bsnes", "bsnes (cores\, Super Metroid)", @("bsnes")),
    @("mgba", "mGBA (cores\, Zero Mission and Fusion)", @("mgba")),
    @("stb", "stb_image, stb_image_write, stb_vorbis (compiled in)", @("stb")),
    @("bzip2", "bzip2 (compiled in)", @("bzip2")),
    @("miniz", "miniz (compiled into quadm-install-am2r)", @("miniz")),
    @("xdelta", "xdelta3 decoder (compiled into quadm-install-am2r)", @("xdelta", "xdelta\xdelta3")),
    @("xz", "liblzma from xz (compiled into quadm-install-am2r)", @("xz")),
    @("mzm-apworld", "Metroid Zero Mission apworld (deps\src\mzm-apworld)", @("mzm-apworld")),
    @("fusion-apworld", "Metroid Fusion apworld (deps\src\fusion-apworld)", @("fusion-apworld", "fusion-apworld\worlds\metroidfusion")),
    @("archipelago", "Archipelago, Super Metroid world (deps\src\archipelago)", @("archipelago", "archipelago\worlds\sm"))
)
$names = "LICENSE", "LICENSE.txt", "LICENSE.md", "COPYING", "COPYING.txt", "COPYING.0BSD", "LICENSE.0BSD"
$notice = @("QuadM $Version bundles or is built with the following. Their licences are in this folder.", "")
$missing = @()
foreach ($t in $third) {
    $name = $t[0]; $what = $t[1]; $dirs = @($t[2])
    $found = $null
    foreach ($d in $dirs) {
        foreach ($n in $names) {
            $p = Join-Path (Join-Path $Deps $d) $n
            if (Test-Path $p) { Copy-Item $p (Join-Path $Lic "$name-$n.txt"); $found = $n; break }
        }
        if ($found) { break }
    }
    # a sparse checkout (stb, the apworlds) has the licence in its commit, not on disk
    if (-not $found -and $Git -and (Test-Path (Join-Path $Deps "$($dirs[0])\.git"))) {
        foreach ($n in $names) {
            $ErrorActionPreference = "Continue"   # git's "path not in HEAD" on stderr isn't an error here
            $text = & $Git -C (Join-Path $Deps $dirs[0]) show "HEAD:$n" 2>$null
            $code = $LASTEXITCODE
            $ErrorActionPreference = "Stop"
            if ($code -eq 0 -and $text) {
                [IO.File]::WriteAllLines((Join-Path $Lic "$name-$n.txt"), [string[]]$text)
                $found = $n
                break
            }
        }
    }
    if (-not $found) { $missing += $name; continue }
    $f = $Lock[$name]
    $notice += "$what"
    $notice += "  $($f[3]) @ $($f[4])"
    $notice += "  licence: licenses\$name-$found.txt"
    $notice += ""
}
# libstdc++, libgcc (GPL-3.0 with the GCC Runtime Library Exception) and winpthreads (MIT, BSD)
$gccLic = Join-Path $Msys2Root "ucrt64\share\licenses"
foreach ($pkg in "gcc-libs", "libwinpthread", "winpthreads", "mingw-w64-libraries-winpthreads") {
    $d = Join-Path $gccLic $pkg
    if (Test-Path $d) { Get-ChildItem $d -File | ForEach-Object { Copy-Item $_.FullName (Join-Path $Lic "$pkg-$($_.Name).txt") } }
}
$notice += "MinGW-w64 runtime DLLs (libstdc++, libgcc, winpthread), from MSYS2's UCRT64 GCC:"
$notice += "  GCC Runtime Library Exception / MIT; licenses\gcc-libs-*, licenses\libwinpthread-* when present"
$notice += ""
if ($SourceUrl) { $notice += "QuadM (GPL-3.0-or-later, LICENSE.txt); source: $SourceUrl" }
else {
    $notice += "QuadM (GPL-3.0-or-later, LICENSE.txt)."
    Write-Warning "no -SourceUrl: the GPL needs players to be able to get QuadM's source; give the public repository"
}
[IO.File]::WriteAllLines((Join-Path $Lic "THIRD-PARTY.txt"), [string[]]$notice)
if ($missing) { throw "no licence file found for: $($missing -join ', ')" }

# --- installation instructions ------------------------------------------------------------
@"
QuadM $Version for Windows: installation instructions

You need your own copies of these four files:
  - AM2R 1.1, the official zip (AM2R_11.zip)
  - Metroid: Zero Mission (USA) ROM (.gba)
  - Super Metroid (Japan, USA) ROM (.sfc or .smc)
  - Metroid Fusion (USA) ROM (.gba)
The file names don't matter: QuadM recognises each one by its contents.

1. Put all four files in this QuadM folder (the one with quadm.exe in it).

2. Run quadm-install-am2r.exe (AM2R setup).
   It asks which AM2R to install: both (press Enter), randomized only or vanilla only. It
   downloads AM2R's update files and UndertaleModTool and installs AM2R, which takes a few
   minutes. When it says it's done, press Enter to close its window.

3. Run quadm.exe.
   On its first start it finds your three ROMs and makes the item sprites, then shows the title
   screen. Press Start (Enter) and choose New Game.

Your saves and settings are kept in the userdata folder here. To install AM2R again later, use
Options > Install AM2R in QuadM.
Licences: LICENSE.txt and the licenses folder.$(if ($SourceUrl) { "`nSource code: $SourceUrl" })
"@ -replace "`r?`n", "`r`n" | Set-Content -NoNewline -Encoding ASCII (Join-Path $Stage "INSTALLATION INSTRUCTIONS.txt")

# --- nothing of the player's -----------------------------------------------------------
$bad = Get-ChildItem $Stage -Recurse -File | Where-Object {
    $_.Extension -in ".sfc", ".smc", ".gba", ".zip", ".win", ".sav", ".srm" -or $_.Name -eq "games.cfg"
}
if ($bad) { throw "game or player files in the release: $($bad.FullName -join ', ')" }

# --- zip -------------------------------------------------------------------------------
Write-Host "==> writing $Zip"
Add-Type -AssemblyName System.IO.Compression.FileSystem
[IO.Compression.ZipFile]::CreateFromDirectory($Stage, $Zip, [IO.Compression.CompressionLevel]::Optimal, $true)
$size = [math]::Round((Get-Item $Zip).Length / 1MB, 1)
Write-Host "==> done: $Zip ($size MB)"
