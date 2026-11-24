# SPDX-License-Identifier: GPL-3.0-or-later
"""QuadM's games, logic files, names and ids. The logic files are QuadM's own (data/logic, built
into the apworld by tools/apworld/build.py), the same ones the offline fill reads."""

from __future__ import annotations

import json
import pkgutil
from functools import lru_cache
from typing import Dict, List, Tuple

TAGS = ("m1", "m2", "m3", "m4")
TITLES = {"m1": "Zero Mission", "m2": "AM2R", "m3": "Super Metroid", "m4": "Fusion"}
TAG_OF_TITLE = {v: k for k, v in TITLES.items()}

NOTHING = "Nothing"   # a shared-majors check the dropped copies left (offline: game "none")

# Ids: BASE + game * 1000 + location number % 1000 (each apworld's own location numbers, which
# stay unique mod 1000), and BASE + game * 1000 + 500 + item index (sorted names). Shared-majors
# groups are game 4; Nothing is the last id.
BASE_ID = 0x5144_0000
NOTHING_ID = BASE_ID + 4999


# The names below are read back by the hub (src/delivery.cpp own_item, main.cpp ap_pump): change
# them only together.


def label(tag: str) -> str:
    return tag.upper()


def item_name(tag: str, item: str) -> str:
    """An item as Archipelago names it: "Charge Beam (M1)" (as the offline spoiler does)."""
    return f"{item} ({label(tag)})"


def shared_name(group: str) -> str:
    return f"{group} (Shared)"


def location_name(tag: str, loc: str) -> str:
    return f"{TITLES[tag]} - {loc}"


def region_name(tag: str, region: str) -> str:
    return f"{label(tag)} {region}"


@lru_cache(maxsize=None)
def load(path: str) -> dict:
    raw = pkgutil.get_data(__name__, path)
    if raw is None:
        raise FileNotFoundError(path)
    return json.loads(raw.decode("utf-8"))


def logic(file: str) -> dict:
    return load("data/logic/" + file)


def shared_table() -> dict:
    return load("data/logic/shared_majors.json")


# Logic presets, as New Game offers them (src/randomize.cpp logic_file): <tag>[-preset][-bosses].json,
# the preset left out when it's the one in <tag>.json.
BASE_PRESET = {"m1": "medium", "m2": "hard", "m3": "regular", "m4": "easy"}


def logic_file(tag: str, preset: str, bosses: bool = False) -> str:
    name = tag + ("" if preset == BASE_PRESET[tag] else "-" + preset)
    return name + ("-bosses" if tag == "m1" and bosses else "") + ".json"


def game_items(doc: dict) -> List[str]:
    """Every item a logic file can place: pool, early items, random filler, locked items."""
    it = doc["items"]
    names = set(it["pool"]) | set(it.get("early") or []) | set(it.get("early_one_of") or [])
    if it.get("random_fill"):
        names |= set(it["random_fill"]["weights"])
    names |= {loc["locked"] for loc in doc["locations"].values() if loc.get("locked")}
    return sorted(names)


def _tables() -> Tuple[Dict[str, int], Dict[str, int]]:
    items: Dict[str, int] = {}
    locations: Dict[str, int] = {}
    for gi, tag in enumerate(TAGS):
        doc = logic(tag + ".json")   # every preset of a game has the same items and locations
        for k, name in enumerate(game_items(doc)):
            items[item_name(tag, name)] = BASE_ID + gi * 1000 + 500 + k
        for name, loc in doc["locations"].items():
            if loc.get("id") is not None:
                locations[location_name(tag, name)] = BASE_ID + gi * 1000 + loc["id"] % 1000
    for k, group in enumerate(sorted(shared_table()["groups"])):
        items[shared_name(group)] = BASE_ID + 4 * 1000 + 500 + k
    items[NOTHING] = NOTHING_ID
    return items, locations


ITEM_IDS, LOCATION_IDS = _tables()
