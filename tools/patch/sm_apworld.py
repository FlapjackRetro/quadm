# SPDX-License-Identifier: GPL-3.0-or-later
"""
Runs the Super Metroid apworld's own ROM writer (worlds/sm: VariaRandomizer.PatchRom with the
apworld's APPrePatchRom / APPostPatchRom) on a QuadM seed, with Archipelago's framework modules
stubbed, and returns the token writes and the patched ROM. Dev tool only (test oracle).

QuadM's options are the apworld defaults (DECISIONS.md #17, #20).
QuadM overrides (DECISIONS.md #20):
  - VARIA's Random only picks the pause-screen objective verbs; QuadM's stand-in gives the
    objectives the first synonyms in order.
  - The world's seed is the QuadM seed as an integer (VARIA writes two words derived from it).
  - ROM name (SNES header title and the apworld's copy at 0x1C4F00): "QDM" + the seed
    (upstream: "SM<ap version>_<player>_<seed>").
  - Missile/Super/Power Bomb "advancement" (the multiworld table's progression flag) follows the
    apworld's create_items: the first 3 Missiles, 2 Supers and 3 Power Bombs in placement order.
"""

from __future__ import annotations

import enum
import importlib.util
import json
import sys
import types
from pathlib import Path

PKG = "worlds.sm"
GAME_NAMES = {"m1": "Zero Mission", "m2": "AM2R", "m3": "Super Metroid", "m4": "Fusion"}


class ItemClassification(enum.IntFlag):
    filler = 0
    progression = 1
    useful = 2
    trap = 4
    skip_balancing = 8
    deprioritized = 16


def _auto_module(name):
    mod = types.ModuleType(name)
    mod.__path__ = []

    def ga(n):
        if n.startswith("__"):
            raise AttributeError(n)
        cls = type(n, (object,), {"__init__": lambda self, *a, **k: None,
                                  "__class_getitem__": classmethod(lambda c, i: c)})
        setattr(mod, n, cls)
        return cls
    mod.__getattr__ = ga
    sys.modules[name] = mod
    return mod


def _options_module():
    """Options with defaults, enough for worlds/sm/Options.py and VARIA's loadRandoPreset."""
    m = types.ModuleType("Options")

    class Option:
        default = 0

        def __init__(self, value=None):
            self.value = self.default if value is None else value

        @property
        def current_key(self):
            for k, v in type(self).__dict__.items():
                pass
            for cls in type(self).__mro__:
                for k, v in cls.__dict__.items():
                    if k.startswith("option_") and v == self.value:
                        return k[len("option_"):].lower()
            return str(self.value)

    class Choice(Option):
        pass

    class Toggle(Option):
        default = 0

    class DefaultOnToggle(Toggle):
        default = 1

    class Range(Option):
        range_start = 0

        def __init__(self, value=None):
            d = getattr(type(self), "default", None)
            super().__init__(self.range_start if value is None and d is None else value)

    class OptionDict(Option):
        default = {}

    class OptionList(Option):
        default = []

    class OptionSet(Option):
        default = set()

        def __init__(self, value=None):
            super().__init__(set(self.default) if value is None else value)

    class OptionGroup:
        def __init__(self, *a, **k):
            pass

    class PerGameCommonOptions:
        pass

    class Accessibility(Choice):
        option_full = 0
        option_minimal = 2

    for c in (Option, Choice, Toggle, DefaultOnToggle, Range, OptionDict, OptionList, OptionSet, OptionGroup,
              PerGameCommonOptions, Accessibility):
        setattr(m, c.__name__, c)
    sys.modules["Options"] = m
    return m


def load(pkg_dir: str | Path):
    pkg = Path(pkg_dir)
    for n in ["BaseClasses", "Utils", "settings", "worlds.AutoWorld", "worlds.generic", "worlds.generic.Rules",
              "Fill", "NetUtils", "worlds.LauncherComponents", "worlds.Files", "worlds.AutoSNIClient"]:
        _auto_module(n)
    sys.modules["Utils"].__version__ = "0.6.8"
    sys.modules["Utils"].read_snes_rom = lambda stream, strip_header=True: bytearray(stream.read())
    base = sys.modules["BaseClasses"]
    base.ItemClassification = ItemClassification

    class Item:
        def __init__(self, name, classification, code, player):
            self.name = name
            self.classification = classification
            self.code = code
            self.player = player

        @property
        def advancement(self):
            return bool(self.classification & ItemClassification.progression)

    class Location:
        def __init__(self, player, name, address=None, parent=None):
            self.player = player
            self.name = name
            self.address = address
            self.item = None

    base.Item = Item
    base.Location = Location
    _options_module()
    worlds = types.ModuleType("worlds")
    worlds.__path__ = []
    sys.modules["worlds"] = worlds
    spec = importlib.util.spec_from_file_location(PKG, str(pkg / "__init__.py"), submodule_search_locations=[str(pkg)])
    mod = importlib.util.module_from_spec(spec)
    sys.modules[PKG] = mod
    spec.loader.exec_module(mod)
    return mod


def options(mod):
    opts = sys.modules[PKG + ".Options"]
    values = {}
    for field, cls in opts.SMOptions.__annotations__.items():
        if isinstance(cls, str):
            cls = getattr(opts, cls)
        values[field] = cls()
    values["local_items"] = types.SimpleNamespace(value=set())
    values["accessibility"] = types.SimpleNamespace(value=0)
    values["start_inventory"] = types.SimpleNamespace(value={})
    ns = types.SimpleNamespace(**values)
    ns.as_dict = lambda *names: {n: getattr(ns, n).value for n in names}
    return ns


class _FirstChoice:
    """Stand-in for VARIA's Random while writing the ROM. Only the objectives' verbs use it
    (Synonyms.getVerb, which redraws until the verb is unused): the nth call returns seq[n], so
    the four G4 objectives get the first four synonyms in order."""

    def __init__(self):
        self.n = 0

    def choice(self, seq):
        v = seq[self.n % len(seq)]
        self.n += 1
        return v


def build(mod, seed: dict):
    """Returns (world, patch_dict): the apworld's token writes for the m3 part of a QuadM seed."""
    import random as _random
    W = mod.SMWorld
    seed_int = int(seed["seed"], 16)
    players = {1: "Super Metroid"}
    other = {}
    world = W.__new__(W)
    world.__file__ = mod.__file__  # AutoWorldRegister sets this on real world classes
    world.player = 1
    world.options = options(mod)
    world.random = _random.Random(seed_int)
    world.locations = {}
    world.rom_name_available_event = types.SimpleNamespace(set=lambda: None, wait=lambda: None)
    world.multiworld = types.SimpleNamespace(seed=seed_int, player_name=players, groups={},
                                             state=types.SimpleNamespace(smbm={}),
                                             local_early_items={1: {}}, precollected_items={1: []},
                                             is_race=False)
    world.multiworld.get_player_name = lambda p: players[p]
    world.generate_early()

    ItemManager = sys.modules[PKG + ".variaRandomizer.rando.Items"].ItemManager
    locationsDict = sys.modules[PKG + ".variaRandomizer.graph.vanilla.graph_locations"].locationsDict
    SMItem, SMLocation = mod.SMItem, mod.SMLocation
    name_to_type = {v.Name: k for k, v in ItemManager.Items.items()}
    counts = {"Missile": 0, "Super": 0, "PowerBomb": 0}
    limits = {"Missile": 3, "Super": 2, "PowerBomb": 3}
    locs = []
    for name, p in seed["games"]["m3"]["placements"].items():
        owner, item_name = p["game"], p["item"]
        if owner == "m3":
            t = name_to_type[item_name]
            adv = True
            if t in counts:
                counts[t] += 1
                adv = counts[t] <= limits[t]
            elif ItemManager.Items[t].Category == "Nothing":
                adv = False
            cls = ItemClassification.progression if adv else ItemClassification.filler
            item = SMItem(item_name, cls, t, None, 1)
            item.game = "Super Metroid"
        else:
            player = other.setdefault(owner, len(other) + 2)
            players[player] = GAME_NAMES.get(owner, owner)
            item = sys.modules["BaseClasses"].Item(item_name, ItemClassification.progression, None, player)
            item.game = owner
        loc = SMLocation(1, name, None, None)
        loc.item = item
        loc.game = "Super Metroid"
        locs.append(loc)
    # boss events: the locked boss items create_items places (item Name == location name)
    boss_items = {v.Name: k for k, v in ItemManager.Items.items() if v.Class == "Boss"}
    for name in locationsDict:
        if name in boss_items and name not in seed["games"]["m3"]["placements"]:
            item = SMItem(name, ItemClassification.progression, boss_items[name], None, 1)
            item.game = "Super Metroid"
            loc = SMLocation(1, name, None, None)
            loc.item = item
            loc.game = "Super Metroid"
            locs.append(loc)
    world.multiworld.get_locations = lambda player=None: locs
    world.startItems = []
    world.multiworld.get_spheres = lambda: [locs]
    world.post_fill()
    world.variaRando.random = _FirstChoice()

    captured = {}

    class _Patch:
        patch_file_ending = ".apsm"

        def __init__(self, *a, **k):
            pass

        def write_tokens(self, patches):
            captured["patches"] = patches

        def write(self, path):
            pass

    mod.SMProcedurePatch = _Patch
    world.multiworld.get_out_file_name_base = lambda player: "quadm"
    # RomPatcher takes VARIA's random through PatchRom; swap it in for the objectives text
    orig_patch = world.variaRando.PatchRom

    def patch_rom(pre, post):
        rp_mod = sys.modules[PKG + ".variaRandomizer.rom.rompatcher"]
        orig_init = rp_mod.RomPatcher.__init__

        def init(self, *a, **k):
            k["random"] = _FirstChoice()
            orig_init(self, *a, **k)
        rp_mod.RomPatcher.__init__ = init
        try:
            return orig_patch(pre, post)
        finally:
            rp_mod.RomPatcher.__init__ = orig_init
    world.variaRando.PatchRom = patch_rom
    world.generate_output("")
    patches = captured["patches"]
    # QuadM's ROM name (upstream: f"SM{ap version}_{player}_{seed:11}"), in the same two places
    name = rom_name(seed["seed"])
    for addr in (0x1C4F00, 0x007FC0):
        # toDict keeps a longer earlier record at the same address and overwrites its first bytes
        assert len(patches[addr]) >= 21, ("ROMName record moved", hex(addr))
        patches[addr][:21] = list(name)
    return world, patches


def rom_name(seed_hex: str) -> bytes:
    """21 bytes: "QDM" + the 16-digit seed, zero-padded."""
    b = ("QDM" + seed_hex).encode()[:21]
    return b + bytes(21 - len(b))


def apply(rom: bytes, patches: dict) -> bytes:
    """SMProcedurePatch: apply_tokens (Python slice assignment) then write_crc."""
    if len(rom) % 0x400 == 0x200:
        rom = rom[0x200:]
    data = bytearray(rom)
    for addr, values in patches.items():
        b = bytes(values)
        data[addr:addr + len(b)] = b

    def checksum_mirror_sum(start, length, mask=0x800000):
        while not (length & mask) and mask:
            mask >>= 1
        part1 = sum(start[:mask]) & 0xFFFF
        part2 = 0
        next_length = length - mask
        if next_length:
            part2 = checksum_mirror_sum(start[mask:], next_length, mask >> 1)
            while next_length < mask:
                next_length += next_length
                part2 += part2
        return (part1 + part2) & 0xFFFF
    crc = checksum_mirror_sum(data, len(data))
    inv = crc ^ 0xFFFF
    data[0x7FDC:0x7FE0] = bytes([inv & 0xFF, (inv >> 8) & 0xFF, crc & 0xFF, (crc >> 8) & 0xFF])
    return bytes(data)


if __name__ == "__main__":
    mod = load(sys.argv[1])
    with open(sys.argv[2], encoding="utf-8") as f:
        seed = json.load(f)
    _, patches = build(mod, seed)
    print(len(patches), sum(len(v) for v in patches.values()))
