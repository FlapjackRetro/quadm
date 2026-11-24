#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Regenerate data/logic/*.json from the reference apworlds pinned in deps.lock, and check each
# extraction against the unmodified apworld. Developer tool: players never run this, the
# generated files are committed (docs/LOGIC_FORMAT.md).
#
#   tools/logic/regen.sh [--record]
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
LOCK="$ROOT/deps.lock"
DEPS="$ROOT/deps"
RECORD=0
[[ "${1:-}" == "--record" ]] && RECORD=1
source "$ROOT/scripts/lib.sh"

PY="${PY:-$(command -v python3 || command -v python)}" || die "Python 3.11+ is needed to regenerate logic"
OUT="$ROOT/data/logic"
mkdir -p "$OUT"

fetch_git mzm-apworld
log "Zero Mission"
# one file per logic preset and goal (DECISIONS.md #48): m1.json is Medium with Mecha Ridley open
for preset in easy medium hard; do
  for goal in mecha_ridley bosses; do
    f="m1"
    [[ $preset == medium ]] || f+="-$preset"
    [[ $goal == bosses ]] && f+="-bosses"
    f+=".json"
    "$PY" -I "$ROOT/tools/logic/extract_mzm.py" "$DEPS/src/mzm-apworld" "$OUT/$f" "$preset" "$goal"
    "$PY" -I "$ROOT/tools/logic/check_mzm.py" "$DEPS/src/mzm-apworld" 5000 "$preset" "$goal"
    "$PY" -I "$ROOT/tools/logic/sweep.py" "$OUT/$f"
  done
done

fetch_git_sparse archipelago /worlds/sm
SM_PKG="$DEPS/src/archipelago/worlds/sm"
log "Super Metroid"
# one file per VARIA preset (DECISIONS.md #49): m3.json is Regular, the others m3-<preset>.json,
# each with its own boss-fight vectors for the C++ port's test
for preset in newbie casual regular veteran expert master; do
  base="m3"
  [[ $preset == regular ]] || base+="-$preset"
  "$PY" -I "$ROOT/tools/logic/extract_sm.py" "$SM_PKG" "$OUT/$base.json" "$preset"
  "$PY" -I "$ROOT/tools/logic/check_sm.py" "$SM_PKG" 500 "$preset"
  "$PY" -I "$ROOT/tools/logic/sweep.py" "$OUT/$base.json" "$SM_PKG"
  "$PY" -I "$ROOT/tools/logic/sm_native_vectors.py" "$SM_PKG" "$OUT/${base}_native_vectors.json" 600 "$preset"
done

fetch_git_sparse fusion-apworld /worlds/metroidfusion
MF_PKG="$DEPS/src/fusion-apworld/worlds/metroidfusion"
log "Metroid Fusion"
# m4.json is Easy (the logic before presets); New Game defaults to Medium (DECISIONS.md #50)
for preset in easy medium hard; do
  base=m4
  if [[ "$preset" != easy ]]; then base="m4-$preset"; fi
  "$PY" -I "$ROOT/tools/logic/extract_fusion.py" "$MF_PKG" "$OUT/$base.json" "$preset"
  "$PY" -I "$ROOT/tools/logic/check_fusion.py" "$MF_PKG" 2000 "$preset"
  "$PY" -I "$ROOT/tools/logic/sweep.py" "$OUT/$base.json"
done

# AM2R: the apworld Multisquared plays against (deps.lock `am2r-apworld`, 1.4.6). Only the world
# folder is fetched; AM2R_APWORLD_DIR still overrides it (an unpacked `am2r` folder).
fetch_git_sparse am2r-apworld /worlds/am2r /am2r
AM2R_PKG="${AM2R_APWORLD_DIR:-}"
if [[ -z "$AM2R_PKG" ]]; then
  for d in "$DEPS/src/am2r-apworld/worlds/am2r" "$DEPS/src/am2r-apworld/am2r"; do
    [[ -f "$d/rules.py" ]] && AM2R_PKG="$d" && break
  done
fi
[[ -n "$AM2R_PKG" ]] || die "am2r-apworld: no am2r world folder (rules.py) at worlds/am2r or am2r"
log "AM2R ($AM2R_PKG)"
# m2.json is Hard (the apworld's own rules); New Game defaults to Medium (DECISIONS.md #57)
for preset in hard medium; do
  base=m2
  if [[ "$preset" != hard ]]; then base="m2-$preset"; fi
  "$PY" -I "$ROOT/tools/logic/extract_am2r.py" "$AM2R_PKG" "$OUT/$base.json" "$preset"
  "$PY" -I "$ROOT/tools/logic/check_am2r.py" "$AM2R_PKG" 5000 "$preset"
  "$PY" -I "$ROOT/tools/logic/sweep.py" "$OUT/$base.json"
done

[[ $RECORD -eq 1 ]] && log "deps.lock may have new pins: review with 'git diff deps.lock' and commit."
log "done: review 'git diff data/logic' and commit"
