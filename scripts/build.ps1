# SPDX-License-Identifier: GPL-3.0-or-later
# Quick rebuild of the QuadM hub on Windows (after scripts\setup.ps1 has run once):
# rebuilds build\, runs the tests, and refreshes the runtime DLLs next to quadm.exe.
#
#   powershell -ExecutionPolicy Bypass -File scripts\build.ps1 [-Msys2Root C:\msys64]
param([string]$Msys2Root = "C:\msys64")
$ErrorActionPreference = "Stop"

$Root = Split-Path -Parent $PSScriptRoot
$Bash = Join-Path $Msys2Root "usr\bin\bash.exe"
if (-not (Test-Path $Bash)) { throw "MSYS2 not found at $Msys2Root; run scripts\setup.ps1 first" }

# The UCRT64 environment puts its gcc, cmake and ninja on PATH inside the MSYS2 shell.
$env:MSYSTEM = "UCRT64"
$env:CHERE_INVOKING = "1"
$rootUnix = (& (Join-Path $Msys2Root "usr\bin\cygpath.exe") -u $Root).Trim()

$cmd = "cd '$rootUnix' && cmake --build build && (cd build && ctest --output-on-failure) && " +
       "scripts/copy-runtime-dlls.sh build cores/*.dll build/quadm.exe"
& $Bash -lc $cmd
if ($LASTEXITCODE -ne 0) { throw "build failed" }
Write-Host "==> built build\quadm.exe"
