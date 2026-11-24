#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""
Writes data/patch/m4.json, the Fusion apworld's side of a MARS patch for QuadM's options, which
src/mf_patch.cpp fills in per seed. Everything here comes from the apworld's Python (location
table, item names, jingles, off-world sprites, room names, credits, navigation text); nothing is
read from a ROM. Regenerate when the pinned apworld changes:

    fusion_template.py deps/src/fusion-apworld/worlds/metroidfusion data/patch/m4.json
"""

from __future__ import annotations

import json
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import fusion_apworld as FA  # noqa: E402

PER_SEED = {"locations", "seed_hash", "rom_name", "output_file", "generation_version",
            "minimum_compatible_version"}


def main():
    pkg_dir, out = sys.argv[1], sys.argv[2]
    mod = FA.load(pkg_dir)
    P = FA.X.PKG
    locs_mod = sys.modules[P + ".Locations"]
    items_mod = sys.modules[P + ".Items"]
    sprites_mod = sys.modules[P + ".data.offworld_sprites"]
    memory = sys.modules[P + ".data.memory"]
    IC = FA.ItemClassification

    empty = {"seed": "0000000000000000", "games": {"m4": {"placements": {}}}}
    d = FA.patch_dict(mod, empty)
    constant = {k: v for k, v in d.items() if k not in PER_SEED}

    locations = {}
    for loc in locs_mod.all_locations:
        if getattr(loc, "ap_id", None) is None:
            continue
        if loc.major:
            locations[loc.name] = {"major": True, "source": loc.source_name}
        else:
            locations[loc.name] = {"major": False, "area": loc.mars_id[0], "room": loc.mars_id[1],
                                   "block_x": loc.room_location[0], "block_y": loc.room_location[1]}

    def jingle(mars_name, classification):
        # Locations.LocationData.to_json
        ap_name = items_mod.mars_name_to_ap_name[mars_name]
        if ap_name in items_mod.major_jingles or (classification & IC.progression and ap_name != "Energy Tank"):
            return "MAJOR"
        return "MINOR"

    items = {}
    for name, data in items_mod.item_table.items():
        if name not in items_mod.ap_name_to_mars_name:
            continue
        mars = items_mod.ap_name_to_mars_name[name]
        items[name] = {"mars": mars, "sprite": "EMPTY" if mars == "NONE" else mars,
                       "jingle": jingle(mars, data.classification)}

    offworld = {
        # another game's item: MARS item NONE; jingle and fallback sprite follow its
        # classification (progression or not), as in generate_output
        "jingle": jingle("NONE", IC.progression),
        "jingle_filler": jingle("NONE", IC.filler),
        "default_sprite": sprites_mod.SpriteNames.APColor.value,
        "default_sprite_filler": sprites_mod.SpriteNames.APMonochrome.value,
        "sprites": {game: {item: s.value for item, s in table.items()}
                    for game, table in sprites_mod.offworld_sprites.items()},
        "ap_games": FA.AP_GAMES,
        "game_names": FA.GAME_NAMES,
    }

    doc = {
        "format": 1,
        "source": {"apworld": "metroidfusion", "world_version": mod.MetroidFusionWorld.version,
                   "options": FA.OPTION_VALUES},
        "patch": constant,
        "locations": locations,
        "items": items,
        "offworld": offworld,
        "rom_name_addr": memory.rom_name_location,
        "generation_version_addr": memory.generation_version_location,
        "patching_version_addr": memory.patching_version_location,
    }
    with open(out, "w", encoding="utf-8", newline="\n") as f:
        json.dump(doc, f, indent=1, ensure_ascii=False)
        f.write("\n")
    print(f"{out}: {len(locations)} locations, {len(items)} items")


if __name__ == "__main__":
    main()
