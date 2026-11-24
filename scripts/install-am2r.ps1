# SPDX-License-Identifier: GPL-3.0-or-later
# Installs AM2R for QuadM: with build\quadm-install-am2r.exe when QuadM is built (DECISIONS.md #43),
# else through scripts/install-am2r.sh, which needs MSYS2 (scripts\setup.ps1 installs it) and
# installs the few MSYS2 tools it uses itself.
#
#   powershell -ExecutionPolicy Bypass -File scripts\install-am2r.ps1 -Zip C:\path\AM2R_11.zip [-Only vanilla|multiworld] [-Force]
# Installs both variants (Community Updates for vanilla QuadM, Multisquared for randomized) unless -Only.
param(
    [Parameter(Mandatory = $true)][string]$Zip,
    [ValidateSet("", "vanilla", "multiworld")][string]$Only = "",
    [switch]$Force,
    [string]$Msys2Root = "C:\msys64"
)
$ErrorActionPreference = "Stop"

$Root = Split-Path -Parent $PSScriptRoot

# QuadM's own installer when it is built (DECISIONS.md #43): no MSYS2 tools needed.
$Tool = Join-Path $Root "build\quadm-install-am2r.exe"
if (Test-Path $Tool) {
    $toolArgs = @("--zip", (Resolve-Path $Zip).Path, "--no-pause")
    if ($Force) { $toolArgs += "--force" }
    if ($Only) { $toolArgs += "--only"; $toolArgs += $Only }
    & $Tool @toolArgs
    if ($LASTEXITCODE -ne 0) { throw "AM2R install failed" }
    exit 0
}
$Bash = Join-Path $Msys2Root "usr\bin\bash.exe"
$Cygpath = Join-Path $Msys2Root "usr\bin\cygpath.exe"
if (-not (Test-Path $Bash)) { throw "MSYS2 not found at $Msys2Root; run scripts\setup.ps1 first" }

$env:MSYSTEM = "UCRT64"
$env:CHERE_INVOKING = "1"
# The tools install-am2r.sh uses, so this works without setup having run in this checkout (a clean
# install found MSYS2 without xdelta3, 2026-11-19). --needed: nothing is reinstalled. xdelta3 only
# exists in MSYS2's msys repo, which is fine for a standalone tool.
& $Bash -lc "pacman -S --needed --noconfirm git curl unzip xdelta3"
if ($LASTEXITCODE -ne 0) { throw "installing the tools AM2R's install needs (pacman) failed" }
$rootUnix = (& $Cygpath -u $Root).Trim()
$zipUnix = (& $Cygpath -u (Resolve-Path $Zip).Path).Trim()
$flags = @()
if ($Force) { $flags += "--force" }
if ($Only) { $flags += "--only"; $flags += $Only }
$flags = $flags -join " "

& $Bash -lc "cd '$rootUnix' && scripts/install-am2r.sh '$zipUnix' $flags"
if ($LASTEXITCODE -ne 0) { throw "AM2R install failed" }
