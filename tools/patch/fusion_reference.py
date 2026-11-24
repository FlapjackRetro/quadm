#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""
Reference for QuadM's Fusion seed writer (src/mf_patch.cpp): runs the apworld's generate_output()
on a QuadM seed file (tools/patch/fusion_apworld.py), then the apworld's bundled MARS patcher on the
user's ROM, then the apworld's post-MARS step (ROM name and version bytes). The C++ writer's
output must match byte for byte.

    fusion_reference.py APWORLD_PKG_DIR SEED_JSON ROM OUT [--json PATCH_JSON]

APWORLD_PKG_DIR is the `metroidfusion` folder (deps/src/fusion-apworld/worlds/metroidfusion).
"""

from __future__ import annotations

import argparse
import json
import os
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import fusion_apworld as FA  # noqa: E402


def post_mars(rom: bytearray, d: dict, version: tuple[int, int, int], memory) -> None:
    """Rom.py call_mars, after MARS. Upstream assigns the 3 version bytes to 2-byte slices, which
    makes the ROM 2 bytes longer; QuadM writes all 3 bytes in place instead (DECISIONS.md #19)."""
    name = bytearray(d["rom_name"][:20], "utf-8")
    name.extend([0] * (20 - len(name)))
    rom[memory.rom_name_location:memory.rom_name_location + 20] = name
    rom[memory.generation_version_location:memory.generation_version_location + 3] = bytes(version)
    rom[memory.patching_version_location:memory.patching_version_location + 3] = bytes(version)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("apworld")
    ap.add_argument("seed")
    ap.add_argument("rom")
    ap.add_argument("out")
    ap.add_argument("--json")
    a = ap.parse_args()
    mod = FA.load(a.apworld)
    with open(a.seed, encoding="utf-8") as f:
        seed = json.load(f)
    d = FA.patch_dict(mod, seed)
    if a.json:
        with open(a.json, "w", encoding="utf-8") as f:
            json.dump(d, f, indent=1)
    patcher = sys.modules[FA.X.PKG + ".mars_patcher.patcher"] if FA.X.PKG + ".mars_patcher.patcher" in sys.modules \
        else __import__(FA.X.PKG + ".mars_patcher.patcher", fromlist=["patch"])
    memory = sys.modules[FA.X.PKG + ".data.memory"]
    with tempfile.TemporaryDirectory() as tmp:
        src = os.path.join(tmp, "in.gba")
        dst = os.path.join(tmp, "out.gba")
        with open(a.rom, "rb") as f:
            data = f.read()
        with open(src, "wb") as f:
            f.write(data)
        patcher.patch(src, dst, d, lambda message, progress: None)
        with open(dst, "rb") as f:
            rom = bytearray(f.read())
    version = tuple(int(x) for x in mod.MetroidFusionWorld.version.split("."))
    post_mars(rom, d, version, memory)
    with open(a.out, "wb") as f:
        f.write(rom)
    print(f"wrote {a.out} ({len(rom)} bytes)")


if __name__ == "__main__":
    main()
