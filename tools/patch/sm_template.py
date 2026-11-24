#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""
Writes data/patch/m3.json: the recipe src/sm_patch.cpp follows to rebuild the Super Metroid
apworld's ROM writes for QuadM's options (DECISIONS.md #20).

The apworld's writer (VARIA's RomPatcher on a FakeROM) never reads the ROM: its output is IPS
records from patch files plus bytes VARIA's code computes. The recipe keeps, in order:
  - {"file": path}       an IPS file in the pinned apworld, read at patch time (not copied)
  - {"records": [...]}   an inline patch VARIA or the apworld builds from its own Python tables
  - {"seed": name}       an inline patch that depends on the seed, built by sm_patch.cpp
and the direct writes of every RomPatcher function except the ones sm_patch.cpp ports because
they depend on the seed (SEED_FUNCS). Runs the writer on two seeds and checks that everything
kept as constant is identical between them.

    sm_template.py deps/src/archipelago/worlds/sm data/patch/m3.json SEED1.json SEED2.json
"""

from __future__ import annotations

import functools
import json
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import sm_apworld as SA  # noqa: E402

SEED_PATCHES = {"MultiWorldLocations", "ROMName"}
SEED_FUNCS = {"writeSpoiler", "writeRandoSettings", "patchMorphBallEye", "writeSeed"}


def instrument(mod):
    P = SA.PKG + ".variaRandomizer.rom."
    ips, rp, romm = sys.modules[P + "ips"], sys.modules[P + "rompatcher"], sys.modules[P + "rom"]
    state = {"stack": [], "tags": {}, "result": None}

    orig_load = ips.IPS_Patch.load

    def load(fn):
        p = orig_load(fn)
        p.src = {"file": str(fn).replace("\\", "/").split("/worlds/sm/")[-1]}
        return p
    ips.IPS_Patch.load = staticmethod(load)

    for name, f in list(vars(rp.RomPatcher).items()):
        if callable(f) and not name.startswith("__"):
            def wrap(f=f, name=name):
                @functools.wraps(f)
                def w(*a, **k):
                    state["stack"].append(name)
                    try:
                        return f(*a, **k)
                    finally:
                        state["stack"].pop()
                return w
            setattr(rp.RomPatcher, name, wrap())

    def apply_one(self, patchName, patchDict=None, ipsDir=None):
        n = len(self.ipsPatches)
        rp_apply(self, patchName, patchDict, ipsDir)
        p = self.ipsPatches[n]
        if not hasattr(p, "src"):
            p.src = {"dict": patchName}
    rp_apply = rp.RomPatcher.applyIPSPatch
    rp.RomPatcher.applyIPSPatch = apply_one

    def apply_dict(self, patchDict):
        n = len(self.ipsPatches)
        rp_apply_dict(self, patchDict)
        for p, name in zip(self.ipsPatches[n:], patchDict.keys()):
            p.src = {"dict": name}
    rp_apply_dict = rp.RomPatcher.applyIPSPatchDict
    rp.RomPatcher.applyIPSPatchDict = apply_dict

    ow = romm.FakeROM.write

    def write(self, b):
        a = self.address
        funcs = set(state["stack"])
        for i in range(len(b)):
            state["tags"][a + i] = funcs
        return ow(self, b)
    romm.FakeROM.write = write

    oc = romm.FakeROM.close

    def close(self):
        state["result"] = {
            "patches": [(p.src, [(r["address"], r.get("rle_count"), bytes(r["data"]).hex()) for r in p.records])
                        for p in self.ipsPatches],
            "direct": dict(self.data),
            "tags": dict(state["tags"]),
        }
        return oc(self)
    romm.FakeROM.close = close
    return state


def run(mod, state, seed_path):
    with open(seed_path, encoding="utf-8") as f:
        seed = json.load(f)
    state["tags"] = {}
    world, _ = SA.build(mod, seed)
    state["result"]["world"] = world
    return state["result"]


def sprite_files(pkg_dir, records):
    """offworldSprites: the apworld copies slices of data/custom_sprite/*.bin into the ROM.
    Keep (file, start, end, address) so the bytes are read from the pinned apworld."""
    files = ["data/custom_sprite/off_world_prog_item.bin", "data/custom_sprite/off_world_item.bin"]
    blobs = [Path(pkg_dir, f).read_bytes() for f in files]
    out = []
    for (addr, rle, hexdata), (fi, a, b) in zip(records, [(0, 0, 8), (0, 8, 264), (1, 0, 8), (1, 8, 264)]):
        assert rle is None and bytes.fromhex(hexdata) == blobs[fi][a:b], "offworld sprite layout changed"
        out.append({"file": files[fi], "start": a, "end": b, "address": addr})
    assert len(out) == len(records)
    return out


def runs(direct):
    """{addr: byte} -> [[start, hex], ...] for contiguous runs."""
    out = []
    for a in sorted(direct):
        if out and out[-1][0] + len(out[-1][1]) // 2 == a:
            out[-1][1] += "%02x" % direct[a]
        else:
            out.append([a, "%02x" % direct[a]])
    return out


def main():
    pkg_dir, out_path, seed1, seed2 = sys.argv[1:5]
    mod = SA.load(pkg_dir)
    state = instrument(mod)
    r1 = run(mod, state, seed1)
    r2 = run(mod, state, seed2)

    patches = []
    assert len(r1["patches"]) == len(r2["patches"])
    for (src, recs), (src2, recs2) in zip(r1["patches"], r2["patches"]):
        assert src == src2
        if "file" in src:
            assert recs == recs2
            patches.append({"file": src["file"]})
        elif src["dict"] in SEED_PATCHES:
            patches.append({"seed": src["dict"]})
        elif src["dict"] == "offworldSprites":
            assert recs == recs2
            patches.append({"name": src["dict"], "file_slices": sprite_files(pkg_dir, recs)})
        else:
            assert recs == recs2, f"inline patch {src['dict']} differs between seeds"
            patches.append({"name": src["dict"], "records": [[a, c, h] for a, c, h in recs]})

    const = {}
    seed_addrs = set()
    for r in (r1, r2):
        for a, funcs in r["tags"].items():
            if funcs & SEED_FUNCS:
                seed_addrs.add(a)
    for a, v in r1["direct"].items():
        if a in seed_addrs:
            assert not (r1["tags"][a] - SEED_FUNCS - {"commitIPS"}) or r1["tags"][a] & SEED_FUNCS, a
            continue
        assert r2["direct"].get(a) == v, f"direct write at {a:#x} differs between seeds"
        const[a] = v
    assert set(r2["direct"]) - seed_addrs == set(const)

    world = r1["world"]
    ItemManager = sys.modules[SA.PKG + ".variaRandomizer.rando.Items"].ItemManager
    locationsDict = sys.modules[SA.PKG + ".variaRandomizer.graph.vanilla.graph_locations"].locationsDict
    items = {}
    for t, it in ItemManager.Items.items():
        items[it.Name] = {"type": t, "id": it.Id, "category": it.Category, "class": it.Class,
                          "beam_bits": it.BeamBits, "item_bits": it.ItemBits}
    locations = {name: {"id": ld.Id, "boss": "Boss" in ld.Class} for name, ld in locationsDict.items()}
    rs = world.variaRando.randoExec.randoSettings
    rando = {"suits_restriction": bool(rs.restrictions["Suits"]), "morph": rs.restrictions["Morph"],
             "super_fun": list(rs.superFun)}
    syms = sys.modules[SA.PKG + ".Rom"].get_sm_symbols(
        str(Path(pkg_dir, "data", "SMBasepatch_prebuilt", "sm-basepatch-symbols.json")))
    doc = {
        "format": 1,
        "source": {"apworld": "sm", "archipelago": "0.6.8", "options": "apworld defaults"},
        "patches": patches,
        "direct": runs(const),
        "items": items,
        "locations": locations,
        "rando_settings": rando,
        "rando_item_table": syms["rando_item_table"]["offset_within_rom_file"],
        "own_player_index": 1,
    }
    with open(out_path, "w", encoding="utf-8", newline="\n") as f:
        json.dump(doc, f, indent=1)
        f.write("\n")
    print(f"{out_path}: {len(patches)} patches, {len(const)} constant direct bytes, "
          f"{len(seed_addrs)} seed-dependent addresses")


if __name__ == "__main__":
    main()
