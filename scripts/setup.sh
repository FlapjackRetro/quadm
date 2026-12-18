#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# QuadM setup for Linux and for Windows under MSYS2 UCRT64 (scripts/setup.ps1 calls this).
# Fetches pinned dependencies from deps.lock, builds the libretro cores and the hub.
#
#   scripts/setup.sh [--record] [--install-packages] [--skip-hub] [--jobs N] [--am2r-zip <AM2R_11.zip>]
#
#   --record            write missing pins ("-") into deps.lock instead of failing
#   --install-packages  Debian/Ubuntu only: apt-get install the system build packages
#   --skip-hub          fetch and build cores only
#   --am2r-zip <zip>    then install AM2R from the user's own AM2R 1.1 zip (scripts/install-am2r.sh:
#                       Community Updates and Multisquared, with their pinned patch data)
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
LOCK="$ROOT/deps.lock"
DEPS="$ROOT/deps"
CORES="$ROOT/cores"
RECORD=0
INSTALL_PACKAGES=0
SKIP_HUB=0
AM2R_ZIP=""
JOBS="$(nproc 2>/dev/null || echo 4)"

while [[ $# -gt 0 ]]; do
  case "$1" in
    --record) RECORD=1 ;;
    --install-packages) INSTALL_PACKAGES=1 ;;
    --skip-hub) SKIP_HUB=1 ;;
    --jobs) JOBS="$2"; shift ;;
    --am2r-zip) AM2R_ZIP="${2:-}"; [[ -n "$AM2R_ZIP" ]] || { echo "--am2r-zip needs a path" >&2; exit 2; }; shift ;;
    *) echo "unknown option: $1" >&2; exit 2 ;;
  esac
  shift
done

source "$ROOT/scripts/lib.sh"

if [[ -n "${MSYSTEM:-}" ]]; then
  PLATFORM=windows
  [[ "$MSYSTEM" == "UCRT64" ]] || die "run under the MSYS2 UCRT64 environment (got $MSYSTEM)"
  LIBEXT=dll
else
  PLATFORM=linux
  LIBEXT=so
fi

# --- toolchain -----------------------------------------------------------------
# xdelta3, unzip, file, patchelf: AM2R install. pulseaudio-utils (pactl): the hub mutes a parked AM2R (works
# with PipeWire's PulseAudio server too).
APT_PACKAGES=(build-essential git curl ninja-build pkg-config xdelta3 unzip file patchelf pulseaudio-utils
  libx11-dev libxext-dev libxrandr-dev libxcursor-dev libxfixes-dev libxi-dev libxss-dev libxtst-dev
  libwayland-dev libxkbcommon-dev wayland-protocols libdecor-0-dev libegl1-mesa-dev libgl1-mesa-dev
  libasound2-dev libpulse-dev libpipewire-0.3-dev libudev-dev libdbus-1-dev)

# AM2R's GameMaker runner is 32-bit (i386). Its libraries, as `readelf -d runner` lists them, plus
# the Mesa drivers and PulseAudio client that libGL and OpenAL load at run time, and libcurl, which
# replaces OpenSSL 1.0.0 (scripts/install-am2r.sh). Ubuntu 24.04 renamed some for 64-bit time_t
# ("t64"); whichever name the archive has is used.
APT_PACKAGES_I386=(libc6 libstdc++6 libgcc-s1 zlib1g libx11-6 libxext6 libxrandr2 libxxf86vm1
  libgl1 libglu1-mesa libgl1-mesa-dri libopenal1 libpulse0 libcurl4)

if [[ $PLATFORM == linux && $INSTALL_PACKAGES -eq 1 ]]; then
  command -v apt-get >/dev/null || die "--install-packages supports Debian/Ubuntu (apt-get) only"
  if ! dpkg --print-foreign-architectures | grep -qx i386; then
    log "enabling i386 packages (AM2R's runner is 32-bit)"
    sudo dpkg --add-architecture i386
  fi
  sudo apt-get update
  i386=()
  for p in "${APT_PACKAGES_I386[@]}"; do
    if apt-cache show "${p}t64:i386" >/dev/null 2>&1; then i386+=("${p}t64:i386"); else i386+=("$p:i386"); fi
  done
  sudo apt-get install -y "${APT_PACKAGES[@]}" "${i386[@]}"
fi

for tool in git gcc g++ make curl; do
  command -v "$tool" >/dev/null || die "$tool not found. Linux (Debian/Ubuntu): scripts/setup.sh --install-packages"
done
log "gcc $(gcc -dumpfullversion)"

mkdir -p "$DEPS/src" "$DEPS/build" "$DEPS/downloads" "$DEPS/tools" "$CORES"

if [[ $PLATFORM == linux ]]; then
  fetch_file cmake "$DEPS/downloads/cmake.tar.gz"
  if [[ ! -x "$DEPS/tools/cmake/bin/cmake" ]]; then
    mkdir -p "$DEPS/tools/cmake"
    tar -xzf "$DEPS/downloads/cmake.tar.gz" -C "$DEPS/tools/cmake" --strip-components=1
  fi
  CMAKE="$DEPS/tools/cmake/bin/cmake"
else
  CMAKE="$(command -v cmake)" || die "cmake not found (scripts/setup.ps1 installs it via pacman)"
fi
GEN=()
command -v ninja >/dev/null && GEN=(-G Ninja)
log "$("$CMAKE" --version | head -1)"

# --- sources --------------------------------------------------------------------
fetch_git sdl
fetch_git mgba
fetch_git bsnes
fetch_git_sparse stb /stb_vorbis.c /stb_image.h /stb_image_write.h   # Ogg Vorbis decoder (title music), PNG read/write (stand-in sprites); public domain / MIT
# Zero Mission seed writer: the apworld's base patch, symbols, charmap and item sprites (MIT).
fetch_git mzm-apworld
# Fusion seed writer: the apworld's bundled MARS patcher data (base patch, location table, ...).
fetch_git_sparse fusion-apworld /worlds/metroidfusion
# Super Metroid seed writer: the SM apworld (VARIA, multiworld base patch, IPS patches).
fetch_git_sparse archipelago /worlds/sm
# bzip2 decodes that base patch (BSDIFF40); CMake builds it into quadm_core.
fetch_file bzip2 "$DEPS/downloads/bzip2.tar.gz"
# AM2R install without MSYS2 (DECISIONS.md #43): xdelta3's decoder (AM2R's patches use its LZMA
# secondary compression, hence xz's liblzma) and miniz for zip files.
fetch_git xdelta    # GPL-2.0-or-later
fetch_git xz        # liblzma: 0BSD. v5.6.4: after the backdoored 5.6.0/5.6.1
fetch_git miniz     # MIT
# TLS for Archipelago servers (DECISIONS.md #61): the release tarball, which carries the
# TF-PSA-Crypto submodule and the generated files (GitHub's source snapshots don't).
fetch_file mbedtls "$DEPS/downloads/mbedtls.tar.bz2"   # Apache-2.0 OR GPL-2.0-or-later
if [[ $PLATFORM == windows ]]; then
  # Community Updates' patch data, and the per-file manifest quadm-install-am2r checks a download
  # of it against (GitHub's archives aren't byte-stable; the files are). Rewritten from the pinned
  # checkout, so a bump of am2r-cu shows up in git diff: commit data/am2r/am2r-cu.sha256 with it.
  fetch_git_sparse am2r-cu /profile.xml /data/AM2R.xdelta /data/data.xdelta /data/files_to_copy/
  mkdir -p "$ROOT/data/am2r"
  (cd "$DEPS/src/am2r-cu" && find . -path ./.git -prune -o -type f -printf '%P\0' | LC_ALL=C sort -z |
    xargs -0 sha256sum) > "$ROOT/data/am2r/am2r-cu.sha256.new"
  if ! cmp -s "$ROOT/data/am2r/am2r-cu.sha256.new" "$ROOT/data/am2r/am2r-cu.sha256"; then
    mv "$ROOT/data/am2r/am2r-cu.sha256.new" "$ROOT/data/am2r/am2r-cu.sha256"
    log "wrote data/am2r/am2r-cu.sha256 (commit it)"
  else
    rm -f "$ROOT/data/am2r/am2r-cu.sha256.new"
  fi
fi
if [[ ! -f "$DEPS/src/mbedtls/CMakeLists.txt" ]]; then
  mkdir -p "$DEPS/src/mbedtls"
  tar -xjf "$DEPS/downloads/mbedtls.tar.bz2" -C "$DEPS/src/mbedtls" --strip-components=1
fi
if [[ ! -f "$DEPS/src/bzip2/bzlib.c" ]]; then
  mkdir -p "$DEPS/src/bzip2"
  tar -xzf "$DEPS/downloads/bzip2.tar.gz" -C "$DEPS/src/bzip2" --strip-components=1
fi

# --- cores ----------------------------------------------------------------------
log "building mGBA libretro core"
# mGBA's CMakeLists declares a pre-3.5 minimum, which CMake 4.x (MSYS2's cmake) rejects.
# CMAKE_POLICY_VERSION_MINIMUM lets it configure; older CMake ignores the variable.
"$CMAKE" -S "$DEPS/src/mgba" -B "$DEPS/build/mgba" "${GEN[@]}" -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_POLICY_VERSION_MINIMUM=3.5 \
  -DBUILD_LIBRETRO=ON -DBUILD_QT=OFF -DBUILD_SDL=OFF -DBUILD_SHARED=OFF -DBUILD_STATIC=OFF \
  -DSKIP_LIBRARY=ON -DBUILD_GL=OFF -DBUILD_GLES2=OFF -DBUILD_GLES3=OFF -DUSE_EPOXY=OFF \
  -DUSE_FFMPEG=OFF -DUSE_EDITLINE=OFF -DUSE_SQLITE3=OFF -DUSE_ELF=OFF -DUSE_LUA=OFF \
  -DUSE_DISCORD_RPC=OFF -DUSE_MINIZIP=OFF -DUSE_LIBZIP=OFF -DUSE_PNG=OFF -DUSE_ZLIB=OFF \
  -DUSE_LZMA=OFF -DENABLE_SCRIPTING=OFF
"$CMAKE" --build "$DEPS/build/mgba" --target mgba_libretro -j "$JOBS"
MGBA_OUT="$(find "$DEPS/build/mgba" -name "mgba_libretro.$LIBEXT" | head -1)"
[[ -n "$MGBA_OUT" ]] || die "mgba_libretro.$LIBEXT not produced"
cp "$MGBA_OUT" "$CORES/"

# bsnes v115 (2020) predates current GCC and MSYS2's UCRT runtime. Small source fixes, applied to
# the working tree only (the pinned commit is unchanged); each one is idempotent:
#  1. nall/windows/guard.hpp forces __MSVCRT_VERSION__ to an old msvcrt value; under UCRT that hides
#     quick_exit, at_quick_exit and timespec_get, breaking <cstdlib>/<ctime>. Drop the override.
#  2. nall/arithmetic uses std::runtime_error without including <stdexcept> (GCC 13+ is strict).
#  3. Windows: the libretro link line hardcodes -lgomp while nall links with -static, which needs a
#     static libgomp.a that MSYS2's GCC 16 doesn't provide (found on a fresh install, 2026-11-19).
#     Drop it and build without OpenMP there (BSNES_MAKE below): it only spreads bsnes's picture
#     rendering over several cores. Objects built with OpenMP won't link without it, so the first
#     time this applies they are removed and rebuilt.
patch_bsnes() {
  local src="$DEPS/src/bsnes"
  if grep -q "__MSVCRT_VERSION__" "$src/nall/windows/guard.hpp"; then
    log "bsnes fix: removing __MSVCRT_VERSION__ override"
    sed -i '/__MSVCRT_VERSION__/d' "$src/nall/windows/guard.hpp"
  fi
  if ! grep -q "<stdexcept>" "$src/nall/arithmetic.hpp"; then
    log "bsnes fix: adding <stdexcept> include"
    sed -i '1i #include <stdexcept>  // QuadM build fix' "$src/nall/arithmetic.hpp"
  fi
  if [[ $PLATFORM == windows ]] &&
     grep -F 'out/$(name).dll' "$src/bsnes/target-libretro/GNUmakefile" | grep -q -- ' -lgomp'; then
    log "bsnes fix: building without OpenMP on Windows (no static libgomp)"
    sed -i '/out\/\$(name)\.dll/s/ -lgomp//' "$src/bsnes/target-libretro/GNUmakefile"
    rm -rf "$src/bsnes/obj" "$src/bsnes/out"
  fi
}
patch_bsnes

# QuadM feature patches kept as files in patches/<dep>/, applied in order on the working tree.
# Idempotent: a patch that is already applied (reverse-applies cleanly) is skipped.
apply_patches() {  # dep name
  local name="$1" dir="$ROOT/patches/$1" src="$DEPS/src/$1" p f
  [[ -d "$dir" ]] || return 0
  for p in "$dir"/*.patch; do
    [[ -f "$p" ]] || continue
    if git -C "$src" apply --reverse --check "$p" 2>/dev/null; then
      log "$name: $(basename "$p") already applied"
      continue
    fi
    if ! git -C "$src" apply --check "$p" 2>/dev/null; then
      # Usually an older revision of this patch is still applied: restore the files it touches
      # to the pinned commit, then apply the current revision.
      log "$name: $(basename "$p") does not apply cleanly; restoring the files it touches"
      for f in $(sed -n 's|^+++ b/||p' "$p" | awk '{ print $1 }'); do
        git -C "$src" checkout -- "$f"
      done
    fi
    git -C "$src" apply "$p" || die "$name: $(basename "$p") does not apply to the pinned commit"
    log "$name: applied $(basename "$p")"
  done
}
apply_patches bsnes
apply_patches sdl

log "building bsnes libretro core"
# local=false: bsnes defaults to -march=native, which would make cores that crash on other CPUs.
mkdir -p "$DEPS/src/bsnes/bsnes/obj" "$DEPS/src/bsnes/bsnes/out"
BSNES_MAKE=(target=libretro binary=library local=false)
[[ $PLATFORM == windows ]] && BSNES_MAKE+=(openmp=false)   # fix 3 above
make -C "$DEPS/src/bsnes/bsnes" "${BSNES_MAKE[@]}" -j "$JOBS"
BSNES_OUT="$(find "$DEPS/src/bsnes/bsnes/out" -name "bsnes_libretro.$LIBEXT" | head -1)"
[[ -n "$BSNES_OUT" ]] || die "bsnes_libretro.$LIBEXT not produced"
cp "$BSNES_OUT" "$CORES/"

# --- hub ------------------------------------------------------------------------
if [[ $SKIP_HUB -eq 0 ]]; then
  log "building QuadM hub"
  "$CMAKE" -S "$ROOT" -B "$ROOT/build" "${GEN[@]}" -DCMAKE_BUILD_TYPE=Release \
    -DQUADM_SDL_SOURCE="$DEPS/src/sdl"
  "$CMAKE" --build "$ROOT/build" -j "$JOBS"
  (cd "$ROOT/build" && "$(dirname "$CMAKE")/ctest" --output-on-failure)

  if [[ $PLATFORM == windows ]]; then
    # The cores link MSYS2's runtime DLLs (libstdc++, libgcc, winpthread, libgomp...). Copy the ones
    # they and the hub need next to quadm.exe, where Windows looks first, so it runs without MSYS2 on PATH.
    log "copying MSYS2 runtime DLLs next to quadm.exe"
    "$ROOT/scripts/copy-runtime-dlls.sh" "$ROOT/build" "$CORES"/*.dll "$ROOT/build/quadm.exe"
  fi
fi

# --- AM2R (optional) --------------------------------------------------------------
if [[ -n "$AM2R_ZIP" ]]; then
  am2r_flags=()
  [[ $RECORD -eq 1 ]] && am2r_flags+=(--record)
  if [[ $PLATFORM == windows && $RECORD -eq 0 && -x "$ROOT/build/quadm-install-am2r.exe" ]]; then
    # the release's own installer (DECISIONS.md #43); the sprites follow below
    "$ROOT/build/quadm-install-am2r.exe" --zip "$(cygpath -w "$AM2R_ZIP")" --no-sprites --no-pause ||
      die "AM2R install failed"
  else
    "$ROOT/scripts/install-am2r.sh" "$AM2R_ZIP" "${am2r_flags[@]}"
  fi
fi

# --- stand-in sprites (DECISIONS.md #31) -------------------------------------------
# Built from the user's own ROMs (userdata/games.cfg) and AM2R install into userdata/sprites;
# nothing goes into the repo. Re-run build/quadm-sprites after giving the hub new ROMs.
sprites_bin="$ROOT/build/quadm-sprites"
[[ $PLATFORM == windows ]] && sprites_bin="$sprites_bin.exe"
if [[ -x "$sprites_bin" ]]; then
  if [[ ! -s "$ROOT/userdata/games.cfg" ]]; then   # a fresh install: the hub has no ROM paths yet
    log "stand-in sprites: no ROMs set yet. Put your ROMs in QuadM's folder (or roms/) and start"
    log "  build/quadm: it finds them and makes the sprites (DECISIONS.md #44)"
  else
    log "building the stand-in sprite bank"
    (cd "$ROOT" && "$sprites_bin") || log "stand-in sprites: some games were skipped (see above)"
  fi
fi

log "done. Cores in cores/, hub in build/."
[[ $RECORD -eq 1 ]] && log "deps.lock may have new pins: review with 'git diff deps.lock' and commit."
exit 0
