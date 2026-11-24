#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Windows (MSYS2 UCRT64) only: copy the MSYS2 runtime DLLs that the given binaries need, recursively,
# into a target directory. Uses objdump's import table, which only reads the files.
# (MSYS2's ldd launches the program to inspect it, which can hang on GUI programs.)
#
#   scripts/copy-runtime-dlls.sh <dest dir> <binary>...
set -euo pipefail

dest="$1"; shift
bindir="/ucrt64/bin"
declare -A seen=()

imports() { objdump -p "$1" 2>/dev/null | awk '/DLL Name:/ { print $3 }'; }

visit() {
  local dll path
  for dll in $(imports "$1"); do
    path="$bindir/$dll"
    [[ -f "$path" && -z "${seen[$dll]:-}" ]] || continue   # system DLLs are not in /ucrt64/bin
    seen[$dll]=1
    cp -u "$path" "$dest/"
    echo "    $dll"
    visit "$path"
  done
}

for bin in "$@"; do
  [[ -f "$bin" ]] && visit "$bin"
done
