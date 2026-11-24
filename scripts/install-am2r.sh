#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Installs AM2R for QuadM from the user's own AM2R 1.1 zip, in two variants (decisions #12, #14):
#
#   userdata/am2r             AM2R Community Updates 1.5.5   vanilla QuadM
#   userdata/am2r-multiworld  Multisquared                    randomized QuadM (in development)
#
# For each variant: verify the zip (SHA-1), fetch the variant's pinned patch data (deps.lock; never
# bundled), extract AM2R 1.1, apply the variant's xdelta patches, copy its extra files (the same
# steps the AM2RLauncher performs for a profile), then run QuadM's own patch
# (patches/am2r/quadm.csx) on the finished install with the pinned UndertaleModTool CLI.
# Everything lands in userdata/ (git-ignored).
#
# Windows (MSYS2, via scripts/install-am2r.ps1 or scripts/setup.ps1 -Am2rZip): AM2R.exe + data.win,
# patched in place, as the launcher does on Windows.
# Linux: the launcher's Linux layout (AM2R-Autopatcher-Linux's patcher.sh). AM2R.exe is patched
# into the GameMaker Linux runner (`runner`), data.win into `assets/game.unx`; the zip's other
# top-level files and then the profile's files_to_copy go into `assets/`, and every file name there
# is lowercased (the Linux runner looks them up in lowercase).
#
#   scripts/install-am2r.sh <path to AM2R_11.zip> [--only vanilla|multiworld] [--record] [--force]
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
LOCK="$ROOT/deps.lock"
DEPS="$ROOT/deps"
RECORD=0
FORCE=0
ONLY=""
ZIP=""

while [[ $# -gt 0 ]]; do
  case "$1" in
    --record) RECORD=1 ;;
    --force) FORCE=1 ;;
    --only) shift; ONLY="${1:-}" ;;
    -*) echo "unknown option: $1" >&2; exit 2 ;;
    *) ZIP="$1" ;;
  esac
  shift
done

source "$ROOT/scripts/lib.sh"

AM2R_11_SHA1="b6b722a2b4fb366e6e94dfda869d369f4ad93cbc"   # official AM2R 1.1 zip (docs/SOURCES.md)
WORK="$DEPS/build/am2r"

if [[ -n "${MSYSTEM:-}" ]]; then
  PLATFORM=windows
  SUFFIX=""            # deps.lock names: multisquared, utmt, am2r-cu
  winpath() { cygpath -w "$1"; }
else
  PLATFORM=linux
  SUFFIX="-linux"      # multisquared-linux, utmt-linux, am2r-cu-linux
  winpath() { echo "$1"; }
fi

[[ -n "$ZIP" ]] || die "usage: scripts/install-am2r.sh <path to AM2R_11.zip> [--only vanilla|multiworld] [--force]"
[[ -f "$ZIP" ]] || die "not found: $ZIP"
ZIP="$(cd "$(dirname "$ZIP")" && pwd)/$(basename "$ZIP")"
[[ -z "$ONLY" || "$ONLY" == vanilla || "$ONLY" == multiworld ]] || die "--only takes vanilla or multiworld"
TOOLS=(xdelta3 unzip sha1sum git)
[[ $PLATFORM == linux ]] && TOOLS+=(patchelf readelf python3)
for tool in "${TOOLS[@]}"; do
  command -v "$tool" >/dev/null || die "$tool not found (scripts/setup installs it: setup.ps1 on Windows, setup.sh --install-packages on Debian/Ubuntu)"
done

log "verifying AM2R 1.1 zip"
sum="$(sha1sum "$ZIP" | cut -d' ' -f1)"
[[ "$sum" == "$AM2R_11_SHA1" ]] || die "not the official AM2R 1.1 zip (SHA-1 $sum, expected $AM2R_11_SHA1)"
mkdir -p "$DEPS/downloads" "$DEPS/src"

utmt() {   # UndertaleModTool CLI, fetched once
  local name="utmt$SUFFIX" dir="$DEPS/tools/utmt$SUFFIX" bin
  bin="$dir/UndertaleModCli"
  [[ $PLATFORM == windows ]] && bin="$bin.exe"
  if [[ ! -f "$bin" ]]; then
    fetch_file "$name" "$DEPS/downloads/$name.zip" >&2
    rm -rf "$dir"
    mkdir -p "$dir"
    unzip -q "$DEPS/downloads/$name.zip" -d "$dir"
    if [[ ! -f "$bin" ]]; then   # some releases nest the files in a folder
      local found
      found="$(find "$dir" -name "$(basename "$bin")" -type f | head -1)"
      [[ -n "$found" ]] || die "$name zip has no $(basename "$bin")"
      bin="$found"
    fi
  fi
  [[ $PLATFORM == linux ]] && chmod +x "$bin"
  echo "$bin"
}

# GameMaker 1.4's Linux runner is a 32-bit program: it needs the i386 loader and 32-bit libraries
# (scripts/setup.sh --install-packages installs them on Debian/Ubuntu). Names whatever is missing.
check_runner_libs() {  # label runner
  local loader=/lib/ld-linux.so.2 missing
  if [[ ! -e "$loader" ]]; then
    echo "warning: $1's runner is a 32-bit program and this system has no 32-bit loader ($loader)." >&2
    echo "         Debian/Ubuntu: scripts/setup.sh --install-packages (adds the i386 libraries)." >&2
    return 0
  fi
  missing="$("$loader" --list "$2" 2>&1 | awk '/not found/ { print $1 }' | sort -u | tr '\n' ' ')"
  if [[ -n "$missing" ]]; then
    echo "warning: $1's runner needs 32-bit libraries this system lacks: $missing" >&2
    echo "         Debian/Ubuntu: scripts/setup.sh --install-packages" >&2
  fi
  return 0
}

# xpatch <source> <patch> <dest>
xpatch() {
  [[ -f "$2" ]] || die "patch data has no $(basename "$2")"
  xdelta3 -d -f -s "$1" "$2" "$3"
}

# install_variant <label> <patch dir with the xdelta files and files_to_copy/> <profile.xml> <dest> <version>
install_variant() {
  local label="$1" patches="$2" profile="$3" dest="$4" version="$5" cli data f lower
  local exe="$dest/AM2R.exe"
  [[ $PLATFORM == linux ]] && exe="$dest/runner"
  # The stamp names QuadM's patch by its SHA-1, so an install made with an older patch is redone:
  # the patch is applied at install time, and a newer one (stand-in sprites, #31) does nothing
  # until then. Stamps from before this line have no hash and are redone too.
  local stamp
  stamp="$version + QuadM patch $(sha1sum "$ROOT/patches/am2r/quadm.csx" | cut -c1-12) (UTMT $(lock_field "utmt$SUFFIX" 5))"
  if [[ -f "$dest/.quadm-installed" && -f "$exe" && $FORCE -eq 0 ]]; then
    if [[ "$(cat "$dest/.quadm-installed")" == "$stamp" ]]; then
      log "$label already installed in ${dest#$ROOT/} ($stamp); use --force to reinstall"
      [[ $PLATFORM == linux ]] && check_runner_libs "$label" "$exe"
      return 0
    fi
    log "$label: installed with another QuadM patch ($(cat "$dest/.quadm-installed")); reinstalling"
  fi
  # An install for the other platform (e.g. a userdata/ folder copied from Windows) is replaced.
  [[ -f "$dest/.quadm-installed" && ! -f "$exe" ]] && log "$label: ${dest#$ROOT/} has no $(basename "$exe") (another platform's install); reinstalling"
  log "$label: extracting AM2R 1.1"
  rm -rf "$dest.new" "$dest.zip"
  mkdir -p "$dest.zip"
  unzip -q "$ZIP" -d "$dest.zip"
  [[ -f "$dest.zip/AM2R.exe" && -f "$dest.zip/data.win" ]] || die "AM2R 1.1 zip lacks AM2R.exe or data.win"

  log "$label: applying its patches"
  if [[ $PLATFORM == windows ]]; then
    mv "$dest.zip" "$dest.new"
    xpatch "$dest.new/AM2R.exe" "$patches/AM2R.xdelta" "$dest.new/AM2R.exe.patched"
    mv "$dest.new/AM2R.exe.patched" "$dest.new/AM2R.exe"
    xpatch "$dest.new/data.win" "$patches/data.xdelta" "$dest.new/data.win.patched"
    mv "$dest.new/data.win.patched" "$dest.new/data.win"
    [[ -d "$patches/files_to_copy" ]] && cp -r "$patches/files_to_copy/." "$dest.new/"
    data="$dest.new/data.win"
  else
    mkdir -p "$dest.new/assets"
    xpatch "$dest.zip/AM2R.exe" "$patches/AM2R.xdelta" "$dest.new/runner"
    chmod +x "$dest.new/runner"
    # The runner links OpenSSL 1.0.0, which current distros no longer ship. Same fix as the
    # launcher's Linux patcher (patcher.sh --patchopenssl): point both at libcurl, whose loading
    # ignores the version, and drop the one versioned symbol. (libcurl.so.4 rather than its
    # libcurl.so: that name only exists with the -dev package installed.)
    if readelf -d "$dest.new/runner" | grep -q 'libssl.so.1.0.0'; then
      patchelf "$dest.new/runner" \
        --replace-needed libcrypto.so.1.0.0 libcurl.so.4 \
        --replace-needed libssl.so.1.0.0 libcurl.so.4 \
        --clear-symbol-version X509_free
      # The runner still requires the version OPENSSL_1.0.0, which libcurl doesn't define, and
      # glibc won't start it: mark those requirements weak (a warning only). The functions are
      # never called (GameMaker's HTTPS), and lazy binding never resolves them.
      python3 -I "$ROOT/scripts/weaken-openssl-versions.py" "$dest.new/runner"
    fi
    xpatch "$dest.zip/data.win" "$patches/game.xdelta" "$dest.new/assets/game.unx"
    rm -f "$dest.zip/AM2R.exe" "$dest.zip/data.win" "$dest.zip/D3DX9_43.dll"
    # As the launcher's Linux patcher: only the zip's top-level files with a dot move to assets/
    # (its lang/ folder is dropped; the profile's own lang/ replaces it), then the profile's
    # files, then every file name under assets/ is lowercased (the Linux runner asks for them so).
    for f in "$dest.zip"/*.*; do
      [[ -f "$f" ]] && cp "$f" "$dest.new/assets/"
    done
    [[ -d "$patches/files_to_copy" ]] && cp -r "$patches/files_to_copy/." "$dest.new/assets/"
    while IFS= read -r -d '' f; do
      lower="$(dirname "$f")/$(basename "$f" | tr '[:upper:]' '[:lower:]')"
      [[ "$f" == "$lower" ]] || mv -f "$f" "$lower"
    done < <(find "$dest.new/assets" -type f -print0)
    rm -rf "$dest.zip"
    data="$dest.new/assets/game.unx"
  fi
  cp "$profile" "$dest.new/profile.xml"

  # The variant is now fully installed; QuadM's own patch goes on top.
  cli="$(utmt)"
  log "$label: applying QuadM's patch"
  DOTNET_SYSTEM_GLOBALIZATION_INVARIANT=1 "$cli" load "$(winpath "$data")" \
    -s "$(winpath "$ROOT/patches/am2r/quadm.csx")" \
    -o "$(winpath "$data.quadm")" -f < /dev/null
  [[ -s "$data.quadm" ]] || die "QuadM patch did not produce a patched data file"
  mv "$data.quadm" "$data"

  echo "$stamp" > "$dest.new/.quadm-installed"
  rm -rf "$dest"
  mv "$dest.new" "$dest"
  log "installed $version into ${dest#$ROOT/}"
  [[ "$dest" == *am2r-multiworld ]] &&
    log "$label: a fresh install has no stand-in sprites: run quadm-sprites again"

  [[ $PLATFORM == linux ]] && check_runner_libs "$label" "$dest/runner"
  return 0
}

if [[ -z "$ONLY" || "$ONLY" == vanilla ]]; then
  # Community Updates: the AM2RLauncher's own patch data (git), only the files a PC install needs.
  if [[ $PLATFORM == windows ]]; then
    fetch_git_sparse am2r-cu /profile.xml /data/AM2R.xdelta /data/data.xdelta /data/files_to_copy/
  else
    fetch_git_sparse am2r-cu-linux /profile.xml /data/AM2R.xdelta /data/game.xdelta /data/files_to_copy/
  fi
  cu="$DEPS/src/am2r-cu$SUFFIX"
  install_variant "Community Updates" "$cu/data" "$cu/profile.xml" "$ROOT/userdata/am2r" \
    "Community Updates $(grep -o ' Version="[^"]*"' "$cu/profile.xml" | head -1 | cut -d'"' -f2)"
fi

if [[ -z "$ONLY" || "$ONLY" == multiworld ]]; then
  fetch_file "multisquared$SUFFIX" "$DEPS/downloads/multisquared$SUFFIX.zip"
  rm -rf "$WORK"
  mkdir -p "$WORK/ms"
  unzip -q "$DEPS/downloads/multisquared$SUFFIX.zip" -d "$WORK/ms"
  [[ -f "$WORK/ms/profile.xml" ]] || die "Multisquared zip has no profile.xml"
  install_variant "Multisquared" "$WORK/ms" "$WORK/ms/profile.xml" \
    "$ROOT/userdata/am2r-multiworld" "Multisquared $(lock_field "multisquared$SUFFIX" 5)"
  rm -rf "$WORK"
fi

# Stand-in sprites (DECISIONS.md #31): a fresh Multisquared install has none, so import them again
# (and refresh AM2R's sprites in the bank) when the hub tools are built.
sprites_bin="$ROOT/build/quadm-sprites"
[[ $PLATFORM == windows ]] && sprites_bin="$sprites_bin.exe"
if [[ ( -z "$ONLY" || "$ONLY" == multiworld ) && -x "$sprites_bin" ]]; then
  if [[ ! -s "$ROOT/userdata/games.cfg" ]]; then   # a fresh install: the hub has no ROM paths yet
    log "stand-in sprites: no ROMs set yet. Give the hub your ROMs once, then run quadm-sprites:"
    log "  build/quadm --m3 <Super Metroid.sfc> --m1 <Zero Mission.gba> --m4 <Fusion.gba>"
    log "  build/quadm-sprites"
  else
    log "stand-in sprites"
    (cd "$ROOT" && "$sprites_bin") || log "stand-in sprites: some games were skipped (see above)"
  fi
fi
