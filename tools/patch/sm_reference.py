#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""
Reference for QuadM's Super Metroid seed writer (src/sm_patch.cpp): runs the apworld's writer
(VARIA's RomPatcher with the apworld's multiworld tables, tools/patch/sm_apworld.py) on a QuadM
seed file and applies its writes to the user's ROM the way SMProcedurePatch does. The C++
writer's output must match byte for byte.

    sm_reference.py APWORLD_SM_DIR SEED_JSON ROM OUT

APWORLD_SM_DIR is deps/src/archipelago/worlds/sm.
"""

from __future__ import annotations

import json
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import sm_apworld as SA  # noqa: E402


def main():
    pkg_dir, seed_path, rom_path, out_path = sys.argv[1:5]
    mod = SA.load(pkg_dir)
    with open(seed_path, encoding="utf-8") as f:
        seed = json.load(f)
    _, patches = SA.build(mod, seed)
    with open(rom_path, "rb") as f:
        rom = f.read()
    out = SA.apply(rom, patches)
    with open(out_path, "wb") as f:
        f.write(out)
    print(f"wrote {out_path} ({len(out)} bytes)")


if __name__ == "__main__":
    main()
