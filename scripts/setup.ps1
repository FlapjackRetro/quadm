# SPDX-License-Identifier: GPL-3.0-or-later
# QuadM setup for Windows: installs MSYS2 (pinned in deps.lock), the UCRT64 GCC toolchain,
# then runs scripts/setup.sh inside MSYS2 to fetch dependencies and build cores and hub.
#
#   powershell -ExecutionPolicy Bypass -File scripts\setup.ps1 [-Record] [-SkipHub] [-Am2rZip C:\path\AM2R_11.zip] [-Msys2Root C:\msys64]
# -Am2rZip: then install AM2R (scripts/install-am2r.sh) from your own AM2R 1.1 zip.
param(
    [switch]$Record,
    [switch]$SkipHub,
    [string]$Am2rZip = "",
    [string]$Msys2Root = "C:\msys64"
)
$ErrorActionPreference = "Stop"

$Root = Split-Path -Parent $PSScriptRoot
$Lock = Join-Path $Root "deps.lock"

function Get-LockEntry([string]$Name) {
    foreach ($line in Get-Content $Lock) {
        if ($line.StartsWith("#") -or -not $line.Trim()) { continue }
        $f = $line -split "`t"
        if ($f[0] -eq $Name) {
            return [pscustomobject]@{ Name = $f[0]; Kind = $f[1]; Platform = $f[2]; Url = $f[3]; Ref = $f[4]; Pin = $f[5] }
        }
    }
    throw "$Name missing from deps.lock"
}

function Set-LockPin([string]$Name, [string]$Pin) {
    $out = foreach ($line in Get-Content $Lock) {
        $f = $line -split "`t"
        if (-not $line.StartsWith("#") -and $f[0] -eq $Name) { $f[5] = $Pin; $f -join "`t" } else { $line }
    }
    # Keep LF line endings so the lock diffs cleanly on both platforms.
    [IO.File]::WriteAllText($Lock, (($out -join "`n") + "`n"))
}

function Test-Pin([string]$Name, [string]$Actual) {
    $e = Get-LockEntry $Name
    if ($e.Pin -eq "-") {
        if ($Record) { Set-LockPin $Name $Actual; Write-Host "==> ${Name}: recorded pin $Actual" }
        else { throw "$Name has no pin in deps.lock (got $Actual). Re-run with -Record, review, and commit deps.lock." }
    } elseif ($e.Pin -ne $Actual) {
        throw "$Name does not match deps.lock: expected $($e.Pin), got $Actual"
    } else {
        Write-Host "==> ${Name}: pin verified"
    }
}

# --- MSYS2 ---------------------------------------------------------------------
$Bash = Join-Path $Msys2Root "usr\bin\bash.exe"
if (-not (Test-Path $Bash)) {
    $e = Get-LockEntry "msys2"
    $dl = Join-Path $Root "deps\downloads"
    New-Item -ItemType Directory -Force -Path $dl | Out-Null
    $installer = Join-Path $dl "msys2-installer.exe"
    if (-not (Test-Path $installer)) {
        Write-Host "==> downloading MSYS2 $($e.Ref)"
        Invoke-WebRequest -Uri $e.Url -OutFile $installer
    }
    Test-Pin "msys2" ((Get-FileHash $installer -Algorithm SHA256).Hash.ToLower())
    Write-Host "==> installing MSYS2 to $Msys2Root"
    & $installer in --confirm-command --accept-messages --root ($Msys2Root -replace '\\', '/') | Out-Host
    if (-not (Test-Path $Bash)) { throw "MSYS2 install failed" }
}

$env:MSYSTEM = "UCRT64"
$env:CHERE_INVOKING = "1"

function Invoke-Msys([string]$Command) {
    & $Bash -lc $Command
    if ($LASTEXITCODE -ne 0) { throw "MSYS2 command failed: $Command" }
}

Write-Host "==> updating MSYS2 and installing the UCRT64 toolchain"
# The first update can replace the MSYS2 runtime and end the shell; running it twice is the documented way.
& $Bash -lc "pacman -Syu --noconfirm" | Out-Host
Invoke-Msys "pacman -Syu --noconfirm"
# xdelta3 only exists in MSYS2's msys repo (no ucrt64 build); it's a standalone tool, so that's fine.
Invoke-Msys ("pacman -S --needed --noconfirm git make curl unzip bzip2 xdelta3 " +
    "mingw-w64-ucrt-x86_64-gcc mingw-w64-ucrt-x86_64-cmake mingw-w64-ucrt-x86_64-ninja")

# --- the rest is shared with Linux -----------------------------------------------
$rootUnix = (& (Join-Path $Msys2Root "usr\bin\cygpath.exe") -u $Root).Trim()
$flags = @()
if ($Record) { $flags += "--record" }
if ($SkipHub) { $flags += "--skip-hub" }
if ($Am2rZip) {
    $zipUnix = (& (Join-Path $Msys2Root "usr\bin\cygpath.exe") -u (Resolve-Path $Am2rZip).Path).Trim()
    $flags += "--am2r-zip '$zipUnix'"
}
Invoke-Msys ("cd '$rootUnix' && scripts/setup.sh " + ($flags -join " "))
