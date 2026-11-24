# SPDX-License-Identifier: GPL-3.0-or-later
"""
Runs the Fusion apworld's own generate_output() (worlds/metroidfusion/__init__.py) on a QuadM
seed, with the few Archipelago modules it imports stubbed, and returns the MARS patch dict it
builds. Dev tool only (test oracle and data/patch/m4.json generator).

QuadM overrides, applied after generate_output (DECISIONS.md #19):
  seed_hash  last 8 hex digits of the seed (upstream: first 8 decimal digits of AP's seed)
  rom_name   "QDM" + the 16-digit seed (upstream: "MFU<ap version>_<player>_<seed>")
  title_text "QuadM" on title screen line 12 (upstream: "Archipelago")
Shiny tanks (upstream: 1 in 1024) never happen: QuadM's stand-in random never rolls a 1.
"""

from __future__ import annotations

import enum
import importlib.util
import json
import sys
import types
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent / "logic"))
import extract_fusion as X  # noqa: E402  (AP option stubs; DECISIONS.md #17 logic options)

# DECISIONS.md #17 and #19: logic options plus QuadM's patch options; anything else keeps the
# apworld default.
OPTION_VALUES = dict(X.OPTION_VALUES)
OPTION_VALUES.update({
    "EnableHints": 0,            # no hint picker yet; nav rooms say "No hint data available."
    "PaletteRandomization": 0,
    "MusicRando": 0,
})
# Title screen line 12 (upstream: "         Archipelago"), centered the same way on 30 columns
TITLE_TEXT = " " * 12 + "QuadM"
GAME_NAMES = {"m1": "Zero Mission", "m2": "AM2R", "m3": "Super Metroid", "m4": "Fusion"}
# Archipelago game names: the apworld shows another game's item with a Fusion sprite when it
# knows that game (data/offworld_sprites.py), so QuadM's other games use their AP names.
AP_GAMES = {"m1": "Metroid: Zero Mission", "m2": "AM2R", "m3": "Super Metroid", "m4": "Metroid Fusion"}


class ItemClassification(enum.IntFlag):  # BaseClasses.ItemClassification
    filler = 0
    progression = 1
    useful = 2
    trap = 4
    skip_balancing = 8
    deprioritized = 16
    progression_skip_balancing = 9
    progression_deprioritized = 17
    progression_deprioritized_skip_balancing = 25


class _Magic(types.ModuleType):
    def __getattr__(self, name):
        if name.startswith("__"):
            raise AttributeError(name)
        cls = type(name, (), {"__init__": lambda s, *a, **k: None,
                              "__class_getitem__": classmethod(lambda c, i: c)})
        setattr(self, name, cls)
        return cls


def load(pkg_dir: str | Path):
    pkg = Path(pkg_dir)
    X.install_stubs(pkg)
    base = sys.modules["BaseClasses"]
    base.ItemClassification = ItemClassification
    for n in ["MultiWorld", "Tutorial", "Item", "Region", "EntranceType", "Entrance", "LocationProgressType"]:
        if not hasattr(base, n):
            setattr(base, n, type(n, (), {"__init__": lambda s, *a, **k: None}))
    for m in ["Utils", "settings", "entrance_rando", "worlds.AutoWorld", "worlds.generic", "worlds.generic.Rules",
              "worlds.Files", "NetUtils", "CommonClient", "worlds._bizhawk", "worlds._bizhawk.client",
              "worlds.LauncherComponents"]:
        sys.modules[m] = _Magic(m)
    sys.modules["Utils"].__version__ = "0.0.0"
    spec = importlib.util.spec_from_file_location(X.PKG, str(pkg / "__init__.py"), submodule_search_locations=[str(pkg)])
    mod = importlib.util.module_from_spec(spec)
    sys.modules[X.PKG] = mod
    spec.loader.exec_module(mod)
    return mod


def options(mod):
    mfoptions = sys.modules[X.PKG + ".MFOptions"]
    values = {}
    for field, cls in mfoptions.MetroidFusionOptions.__annotations__.items():
        values[field] = cls(OPTION_VALUES.get(field))
    # start_inventory / start_inventory_from_pool are common options the apworld reads
    values["start_inventory"] = types.SimpleNamespace(value={})
    values["start_inventory_from_pool"] = types.SimpleNamespace(value={})
    return types.SimpleNamespace(**values)


class _Item:
    def __init__(self, name, player, classification):
        self.name = name
        self.player = player
        self.classification = classification


class _Location:
    def __init__(self, name, address, item):
        self.name = name
        self.address = address
        self.item = item


class _NoShiny:
    def randint(self, a, b):
        return b  # never 1


def patch_dict(mod, seed: dict, quadm_version: str | None = None) -> dict:
    """The apworld's patch dict for the Fusion part of a QuadM seed file."""
    items_mod = sys.modules[X.PKG + ".Items"]
    item_table = items_mod.item_table
    seed_int = int(seed["seed"], 16)
    players = {1: "Fusion"}  # player 1 = Fusion; other QuadM games get their own numbers
    games = {1: AP_GAMES["m4"]}
    other_games = {}
    locations = []
    for name, p in seed["games"]["m4"]["placements"].items():
        owner, item_name = p["game"], p["item"]
        if owner == "m4":
            item = _Item(item_name, 1, item_table[item_name].classification)
        else:
            player = other_games.setdefault(owner, len(other_games) + 2)
            players[player] = GAME_NAMES.get(owner, owner)
            games[player] = AP_GAMES.get(owner, owner)
            item = _Item(item_name, player, ItemClassification.progression)
        locations.append(_Location(name, 1, item))

    W = mod.MetroidFusionWorld
    world = W.__new__(W)
    world.player = 1
    world.options = options(mod)
    world.random = _NoShiny()
    world.hint_text = None
    world.hint_pairs = None
    world.region_map = {}
    world.spoiler_region_map = {}
    world.starting_location = None
    captured = {}

    class _Patch:
        patch_file_ending = ".apmetfus"

        def __init__(self, *a, **k):
            pass

        def write_file(self, name, data):
            captured["dict"] = json.loads(data)

        def write(self, path):
            pass

    mod.MetroidFusionProcedurePatch = _Patch
    mod.MetroidFusionProcedurePatch.minimum_patch_version = types.SimpleNamespace(as_simple_string=lambda: "-")
    world.multiworld = types.SimpleNamespace(
        seed=seed_int,
        player_name=players,
        precollected_items={1: []},
        worlds={p: types.SimpleNamespace(game=g) for p, g in games.items()},
        get_out_file_name_base=lambda player: "quadm",
    )
    world.player_name = "Fusion"
    world.get_locations = lambda: locations
    world.parse_game_mode_options()
    world.generate_early()
    world.generate_output("")
    d = captured["dict"]
    d["seed_hash"] = seed["seed"][-8:]
    d["rom_name"] = "QDM" + seed["seed"]
    d["title_text"] = [{"text": TITLE_TEXT, "line_num": 12}]
    return d


if __name__ == "__main__":
    mod = load(sys.argv[1])
    with open(sys.argv[2], encoding="utf-8") as f:
        print(json.dumps(patch_dict(mod, json.load(f)), indent=1))
