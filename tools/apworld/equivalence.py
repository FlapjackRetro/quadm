# SPDX-License-Identifier: GPL-3.0-or-later
"""Run by test_quadm.py inside its Archipelago harness: the apworld's compiled rules against QuadM's
reference sweep (tools/logic/sweep.py) on random inventories. For each game and preset, a QuadM
world is built without filling it, given a random inventory of that game's items, swept for its
events and locked items, and its reachable locations compared with the reference sweep's.

    python equivalence.py <quadm checkout> <inventories per preset>
"""

import importlib.util
import json
import os
import random
import sys
from argparse import Namespace
from pathlib import Path

ROOT = Path(sys.argv[1])
sys.path.insert(0, os.getcwd())   # the harness: Archipelago's modules
TRIALS = int(sys.argv[2])
sys.path.insert(0, str(ROOT / "tools" / "logic"))

import sweep as SW  # noqa: E402
_spec = importlib.util.spec_from_file_location("quadm_varia_bosses", ROOT / "apworld" / "quadm" / "varia_bosses.py")
_varia = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(_varia)
Bosses = _varia.Bosses
from BaseClasses import CollectionState, MultiWorld  # noqa: E402
from worlds import AutoWorld  # noqa: E402
from worlds.AutoWorld import AutoWorldRegister  # noqa: E402

TITLES = {"m1": "Zero Mission", "m2": "AM2R", "m3": "Super Metroid", "m4": "Fusion"}
PRESETS = {"m1": ("zero_mission_logic", ["easy", "medium", "hard"]),
           "m2": ("am2r_logic", ["medium", "hard"]),
           "m3": ("super_metroid_logic", ["newbie", "casual", "regular", "veteran", "expert", "master"]),
           "m4": ("fusion_logic", ["easy", "medium", "hard"])}


def build(tag: str, option: str, preset: str, bosses: bool):
    """A one-player QuadM world (this game plus another, as two are required), up to its rules."""
    other = "m3" if tag != "m3" else "m1"
    world_type = AutoWorldRegister.world_types["QuadM"]
    mw = MultiWorld(1)
    mw.set_seed(1)
    mw.game = {1: "QuadM"}
    mw.player_name = {1: "Test"}
    args = Namespace()
    values = {"games": [TITLES[tag], TITLES[other]], option: preset, "zero_mission_bosses": bosses}
    for name, opt in world_type.options_dataclass.type_hints.items():
        setattr(args, name, {1: opt.from_any(values.get(name, opt.default))})
    mw.set_options(args)
    mw.state = CollectionState(mw)
    for step in ("generate_early", "create_regions", "create_items", "set_rules"):
        AutoWorld.call_all(mw, step)
    return mw, mw.worlds[1]


def main() -> int:
    rng = random.Random(7)
    bad_total = 0
    for tag, (option, presets) in PRESETS.items():
        for preset in presets:
            for bosses in ([False, True] if tag == "m1" else [False]):
                mw, world = build(tag, option, preset, bosses)
                doc = world.docs[tag]
                natives = Bosses(doc["native"]) if doc.get("native") else None
                SW.NATIVE = (lambda n, inv: natives.run(n, lambda x: inv.get(x, 0))) if natives else None
                items = sorted(doc["items"]["pool"]) + sorted(doc["items"].get("early") or [])
                caps = dict(doc["items"]["pool"])
                rf = doc["items"].get("random_fill")
                if rf:
                    for n in rf["weights"]:
                        caps[n] = caps.get(n, 0) + rf["count"] // 3
                game_locs = [l for l in world.game_locations[tag]]
                bad = 0
                for trial in range(TRIALS):
                    p = rng.random()   # how full the inventory is
                    inv = {}
                    for i in set(items):
                        if rng.random() < p:
                            inv[i] = rng.randint(1, max(1, caps.get(i, 1)))
                    state = CollectionState(mw)
                    for i, n in inv.items():
                        for _ in range(n):
                            state.collect(world.create_item(world.item_of(tag, i)), prevent_sweep=True)
                    state.sweep_for_advancements()   # events and locked items, as the sweep collects them
                    ap = {world.location_origin[l.name][1] for l in game_locs if l.can_reach(state)}
                    _, ref, _ = SW.sweep(doc, inv)
                    ref = {n for n in ref if doc["locations"][n].get("id") is not None}
                    if ap != ref:
                        bad += 1
                        if bad <= 2:
                            print(f"  {tag} {preset}: apworld only {sorted(ap - ref)[:4]}, "
                                  f"reference only {sorted(ref - ap)[:4]} ({inv})")
                label = f"{tag} {preset}{' bosses' if bosses else ''}"
                print(f"  {label}: {TRIALS - bad}/{TRIALS} inventories agree")
                bad_total += bad
    return 1 if bad_total else 0


if __name__ == "__main__":
    sys.exit(main())
