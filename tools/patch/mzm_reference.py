#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""
Reference for QuadM's Zero Mission seed writer (src/mzm_patch.cpp): builds the apworld's
patch.json from a QuadM seed file the way the C++ writer does, then runs the upstream patcher
(pinned in deps/src/mzm-apworld) on the user's ROM. The two outputs must match byte for byte.

    mzm_reference.py APWORLD_DIR SEED_JSON LOGIC_JSON ROM OUT [--json PATCH_JSON]
"""

from __future__ import annotations

import argparse
import importlib.util
import json
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
GAME_NAMES = {"m1": "Zero Mission", "m2": "AM2R", "m3": "Super Metroid", "m4": "Fusion"}


def load_patcher(apworld: str):
    spec = importlib.util.spec_from_file_location("bsdiff4", os.path.join(HERE, "bsdiff4.py"))
    bsdiff4 = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(bsdiff4)
    sys.modules["bsdiff4"] = bsdiff4
    pkg_dir = os.path.join(apworld, "patcher")
    spec = importlib.util.spec_from_file_location("mzmpatcher", os.path.join(pkg_dir, "__init__.py"),
                                                  submodule_search_locations=[pkg_dir])
    mod = importlib.util.module_from_spec(spec)
    sys.modules["mzmpatcher"] = mod
    spec.loader.exec_module(mod)
    return mod


def split_text(text: str, Message, LINE_WIDTH, space_width):  # patch.py split_text
    lines = [""]
    i = 0
    width = 0
    while i < len(text):
        next_space = text.find(" ", i)
        if next_space == -1:
            next_space = len(text)
        next_word = text[i:next_space]
        next_word_width = Message(next_word).display_width()
        if width + space_width + next_word_width <= LINE_WIDTH:
            lines[-1] = f"{lines[-1]}{next_word} "
            width += space_width + next_word_width
        else:
            lines[-1] = lines[-1][:-1]
            lines.append(text[i:next_space] + " ")
            width = next_word_width
        i = next_space + 1
    lines[-1] = lines[-1][:-1]
    return lines


def build_patch_json(seed: dict, logic: dict, text_mod) -> dict:
    game = seed["games"]["m1"]
    locs = logic["locations"]
    data = {
        "player_name": "QuadM",
        "seed_name": seed["seed"],
        "config": {  # DECISIONS.md #17
            "goal": "vanilla", "difficulty": "normal",
            "remove_gravity_heat_resistance": True, "power_bombs_without_bomb": True,
            "buff_power_bomb_drops": False, "separate_hijump_springball": False,
            "skip_chozodia_stealth": True, "chozodia_requires_mother_brain": False,
            "start_with_maps": True, "reveal_maps": True, "reveal_hidden_blocks": True,
            "skip_tourian_opening_cutscenes": True, "elevator_speed": 2,
        },
    }
    locations = []
    for name, p in game["placements"].items():
        if p["game"] == "m1":
            locations.append({"id": locs[name]["id"], "item": p["item"], "sprite": None, "message": None})
        else:
            locations.append({"id": locs[name]["id"], "item": "Nothing", "sprite": "AP Logo",
                              "message": f"{p['item']}\nfor {GAME_NAMES.get(p['game'], p['game'])}"})
    data["locations"] = locations
    start = logic["start"]["inventory"]
    data["start_inventory"] = {i: 1 for i in start}
    text = {"Story": {}}
    text["Story"]["Intro"] = (f"QuadM {seed['seed']}\nZero Mission\nQuadM {seed['quadm_version']}"
                              f" / World version: {game['logic']['world_version']}\n\n"
                              "YOUR MISSION: Infiltrate and destroy\nthe Space Pirates' mother ship.")
    hint = None
    if "Plasma Beam" not in start:
        for tag, g in seed["games"].items():
            for name, p in g["placements"].items():
                if p["game"] == "m1" and p["item"] == "Plasma Beam":
                    if tag == "m1":
                        hint = (locs[name]["region"], "")
                    else:
                        hint = (f"at {name}", f" in {GAME_NAMES.get(tag, tag)}")
    if hint:
        Message, LINE_WIDTH = text_mod.Message, text_mod.LINE_WIDTH
        space_width = text_mod.get_width_of_encoded_character(text_mod.SPACE)
        location_text, player_text = hint
        zss_text = ("With Mother Brain taken down, I needed\n"
                    "to get my suit back in the ruins.\n")
        lines = split_text(f"Could I find the Plasma Beam {location_text}{player_text}?", Message, LINE_WIDTH, space_width)
        while len(lines) > 4:
            location_text = location_text[:location_text.rfind(" ")]
            lines = split_text(f"Could I find the Plasma Beam {location_text}{player_text}?", Message, LINE_WIDTH,
                               space_width)
        if len(lines) < 4:
            zss_text += "\n"
        zss_text += "\n".join(lines)
        text["Story"]["Escape 2"] = zss_text
    data["text"] = text
    data["layout_patches"] = "all"
    return data


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("apworld")
    ap.add_argument("seed")
    ap.add_argument("logic")
    ap.add_argument("rom")
    ap.add_argument("out")
    ap.add_argument("--json")
    a = ap.parse_args()
    patcher = load_patcher(a.apworld)
    with open(a.seed, encoding="utf-8") as f:
        seed = json.load(f)
    with open(a.logic, encoding="utf-8") as f:
        logic = json.load(f)
    data = build_patch_json(seed, logic, sys.modules["mzmpatcher.text"])
    if a.json:
        with open(a.json, "w", encoding="utf-8") as f:
            json.dump(data, f, indent=1)
    with open(a.rom, "rb") as f:
        rom = f.read()
    out = patcher.patch_rom(rom, data)
    with open(a.out, "wb") as f:
        f.write(out)
    print(f"wrote {a.out} ({len(out)} bytes)")


if __name__ == "__main__":
    main()
