"""
Extract Metroid Fusion logic from the Fusion apworld into QuadM's logic JSON (docs/LOGIC_FORMAT.md).

Usage: python -I tools/logic/extract_fusion.py <apworld package dir> <out.json> [preset]

preset: easy (m4.json, the default before presets), medium (m4-medium.json, New Game's default) or
hard (m4-hard.json); DECISIONS.md #50.

The package dir is the apworld's `metroidfusion` folder (the one holding Logic.py). The few
Archipelago modules it imports are stubbed. Fusion's rules are already data: each Requirement
unpacks (upstream code, unchanged) into alternatives of item sets plus energy, missile and power
bomb amounts, which LogicObject.logic_rule then scales by the options. This script applies the
same scaling and writes the alternatives as an or-of-ands tree. Options are DECISIONS.md #17.
"""

from __future__ import annotations

import importlib
import json
import sys
import types
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import symlogic as S  # noqa: E402

PKG = "worlds.metroidfusion"  # the apworld imports itself under this name (StartingLocations.py)

OPTION_VALUES = {  # DECISIONS.md #17; anything not listed keeps the apworld default
    "GameMode": 0,                  # vanilla: Docking Bay start, keycard-locked elevators
    "EarlyProgression": 1,          # normal
    "SectorTubeShuffle": 0,
    "ElevatorShuffle": 0,
    "PointOfNoReturnsInLogic": 0,   # off
    "ShinesparkTrickDifficulty": 0,
    "WallJumpTrickDifficulty": 0,
    "CombatDifficulty": 0,          # beginner
}

EVENTS = {  # data/items.py `events`: location -> item
    "Victory": "Victory",
    "Pump Control": "Pump Control Activated",
}
GOAL_ITEM = "Victory"

# DECISIONS.md #50: the presets set the three trick options; everything else stays as above
PRESETS = {
    "easy": {"WallJumpTrickDifficulty": 0, "ShinesparkTrickDifficulty": 0, "CombatDifficulty": 0},
    "medium": {"WallJumpTrickDifficulty": 1, "ShinesparkTrickDifficulty": 1, "CombatDifficulty": 1},
    "hard": {"WallJumpTrickDifficulty": 2, "ShinesparkTrickDifficulty": 2, "CombatDifficulty": 2},
}
CHOSEN = "easy"


def use_preset(preset="easy"):
    global CHOSEN
    if preset not in PRESETS:
        sys.exit(f"unknown preset {preset!r}: one of {', '.join(PRESETS)}")
    CHOSEN = preset
    OPTION_VALUES.update(PRESETS[preset])

# ---------------------------------------------------------------- AP stubs


class Option:
    default = 0

    def __init__(self, value=None):
        self.value = self.default if value is None else value

    def _v(self, other):
        return other.value if isinstance(other, Option) else other

    def __eq__(self, o): return self.value == self._v(o)
    def __ne__(self, o): return self.value != self._v(o)
    def __lt__(self, o): return self.value < self._v(o)
    def __le__(self, o): return self.value <= self._v(o)
    def __gt__(self, o): return self.value > self._v(o)
    def __ge__(self, o): return self.value >= self._v(o)
    def __bool__(self): return bool(self.value)
    def __int__(self): return int(self.value)
    def __index__(self): return int(self.value)
    __hash__ = object.__hash__


class Toggle(Option):
    default = 0


class DefaultOnToggle(Option):
    default = 1


class Choice(Option):
    pass


class Range(Option):
    pass


class ItemSet(Option):
    default: list = []

    def __init__(self, value=None):
        self.value = set(self.default if value is None else value)


class Removed(Option):
    default = ""

    def __init__(self, value=None):
        self.value = value or ""


class StartInventoryPool(Option):
    def __init__(self, value=None):
        self.value = dict(value or {})


DeathLink = Toggle


class PerGameCommonOptions:
    pass


class OptionGroup:
    def __init__(self, *a, **k):
        pass


class _Classification(type):
    def __getattr__(cls, name):
        return 1


class ItemClassification(metaclass=_Classification):
    pass


def install_stubs(pkg_dir: Path):
    opts = types.ModuleType("Options")
    for name, obj in dict(Option=Option, Toggle=Toggle, DefaultOnToggle=DefaultOnToggle, Choice=Choice,
                          Range=Range, ItemSet=ItemSet, Removed=Removed, StartInventoryPool=StartInventoryPool,
                          DeathLink=DeathLink, PerGameCommonOptions=PerGameCommonOptions,
                          OptionGroup=OptionGroup).items():
        setattr(opts, name, obj)
    sys.modules["Options"] = opts

    base = types.ModuleType("BaseClasses")
    base.CollectionState = object
    base.ItemClassification = ItemClassification
    base.Location = type("Location", (), {})
    sys.modules["BaseClasses"] = base

    worlds = sys.modules.get("worlds") or types.ModuleType("worlds")
    worlds.__path__ = []
    sys.modules["worlds"] = worlds
    pkg = types.ModuleType(PKG)
    pkg.__path__ = [str(pkg_dir)]
    sys.modules[PKG] = pkg


def imp(name):
    return importlib.import_module(f"{PKG}.{name}")


def make_options(mfoptions):
    values = {}
    for field, cls in mfoptions.MetroidFusionOptions.__annotations__.items():
        values[field] = cls(OPTION_VALUES.get(field))
    return types.SimpleNamespace(**values)


# ---------------------------------------------------------------- rules


def to_tree(requirements, options, logic, items_mod):
    """Mirror of Logic.LogicObject.logic_rule, building a tree instead of testing a state."""
    reqs, etanks, missiles, pbs, enabled = logic.create_logic_rule_for_list(requirements, options)
    if not reqs:
        return S.TRUE
    alternatives = []
    for items, e, m, p, on in zip(reqs, etanks, missiles, pbs, enabled):
        if not on:
            continue
        items = set(items) - items_mod.placeholder_names
        if e > 0:
            if options.ElevatorShuffle.value > 0:
                e //= 2
            if options.CombatDifficulty >= 2:
                e //= 2
        if m > 0:
            if options.CombatDifficulty.value == 0:
                m = -int(-(m * 1.25) // 1)
            elif options.CombatDifficulty.value == 1:
                m = -int(-(m * 1.1) // 1)
            m -= options.MissileDataAmmo.value
            if options.MissileTankAmmo.value > 0:
                m = -int(-(m / options.MissileTankAmmo.value) // 1)
        if p > 0:
            p -= options.PowerBombDataAmmo.value
            if options.PowerBombTankAmmo.value > 0:
                p = -int(-(p / options.PowerBombTankAmmo.value) // 1)
        alternatives.append(S.and_(*(S.item(i) for i in sorted(items)),
                                   S.item("Energy Tank", e),
                                   S.item("Missile Tank", m),
                                   S.item("Power Bomb Tank", p)))
    return S.or_(*alternatives)


def victory_rule(options, init_src: str):
    """MetroidFusionWorld.set_rules adds these to Victory as lambdas; they are copied here, and the
    source check below fails the extraction if upstream changes them."""
    expected = [
        'state.has("Infant Metroid", self.player, infant_metroids_required)',
        'and state.has("Charge Beam", self.player)',
        'and state.has("Missile Data", self.player)',
        'and state.has("Energy Tank", self.player, 3)',
        'and (state.has("Space Jump", self.player) or state.has("Hi-Jump", self.player)))',
        'if self.options.CombatDifficulty < self.options.CombatDifficulty.option_expert:',
        'lambda state: state.has("Plasma Beam", self.player)',
        'and state.has("Varia Suit", self.player)',
        'and state.has("Energy Tank", self.player, 6))',
        'if self.options.CombatDifficulty < self.options.CombatDifficulty.option_advanced:',
        'lambda state: state.has("Wide Beam", self.player)',
        'and state.has("Super Missile", self.player)',
        'and state.has("Energy Tank", self.player, 10))',
    ]
    for line in expected:
        if line not in init_src:
            sys.exit(f"Fusion set_rules changed (missing {line!r}); update victory_rule in extract_fusion.py")
    required = min(options.InfantMetroidsRequired.value, options.InfantMetroidsInPool.value)
    parts = [S.item("Infant Metroid", required), S.item("Charge Beam"), S.item("Missile Data"),
             S.item("Energy Tank", 3), S.or_(S.item("Space Jump"), S.item("Hi-Jump"))]
    if options.CombatDifficulty < 2:
        parts += [S.item("Plasma Beam"), S.item("Varia Suit"), S.item("Energy Tank", 6)]
    if options.CombatDifficulty < 1:
        parts += [S.item("Wide Beam"), S.item("Super Missile"), S.item("Energy Tank", 10)]
    return S.and_(*parts)


# ---------------------------------------------------------------- extraction


def load(pkg_dir: Path):
    install_stubs(pkg_dir)
    mfoptions = imp("MFOptions")
    sys.modules[PKG].MetroidFusionOptions = mfoptions.MetroidFusionOptions
    options = make_options(mfoptions)
    m = types.SimpleNamespace(
        options=options,
        logic=imp("Logic"),
        items=imp("Items"),
        locations=imp("Locations"),
        regions=imp("data.locations"),
        start=imp("StartingLocations"),
        variable=imp("data.logic.VariableConnection"),
    )
    return m


def start_for(options, start_mod):
    if options.GameMode.value != 0:
        sys.exit("only GameMode vanilla is supported (DECISIONS.md #17)")
    return "Main Deck Hub", start_mod.main_deck_hub


def extract(pkg_dir: Path) -> dict:
    m = load(pkg_dir)
    o = m.options
    if o.SectorTubeShuffle or o.ElevatorShuffle.value:
        sys.exit("tube and elevator shuffle are not supported")

    start_region, start_obj = start_for(o, m.start)
    regions = {"Menu": {"hint": None, "exits": [{"name": None, "to": start_region, "rule": S.TRUE}]}}
    for r in m.regions.fusion_regions:
        regions[r.name] = {"hint": None, "exits": []}
    locs = {}
    ids = {loc.name: loc.ap_id for loc in m.locations.all_locations}

    for r in m.regions.fusion_regions:
        for c in r.connections:
            rule = to_tree(c.requirements, o, m.logic, m.items)
            dest = c.destination.name
            if isinstance(c, m.variable.VariableConnection):
                name = f"{r.name} Destination"
            else:
                name = f"{r.name} to {dest}"
            regions[r.name]["exits"].append({"name": name, "to": dest, "rule": rule})
            if not c.one_way:
                regions[dest]["exits"].append({"name": f"{r.name} from {dest}", "to": r.name, "rule": rule})
        for loc in r.locations:
            locs[loc.name] = {"region": r.name, "id": ids[loc.name],
                              "rule": to_tree(loc.requirements, o, m.logic, m.items)}

    init_src = (pkg_dir / "__init__.py").read_text(encoding="utf-8")
    for loc_name, item_name, region in [(e[0], e[3], e[2]) for e in m.items.events]:
        rule = victory_rule(o, init_src) if loc_name == "Victory" else S.TRUE
        locs[loc_name] = {"region": region, "id": None, "rule": rule, "event": item_name}
    if {k: v["event"] for k, v in locs.items() if "event" in v} != EVENTS:
        sys.exit("Fusion events changed; update EVENTS in extract_fusion.py")

    # MetroidFusionWorld.create_items with InfantMetroidLocations anywhere (no boss pre-placement)
    quantities = dict(m.items.default_item_quantities)
    metroids = o.InfantMetroidsInPool.value
    quantities["Infant Metroid"] = metroids
    quantities["Power Bomb Tank"] -= metroids
    pool = {}
    for name in m.items.item_table:
        n = quantities.get(name, 1)
        if n:
            pool[name] = n
    location_count = sum(1 for v in locs.values() if v["id"] is not None)
    if sum(pool.values()) != location_count:
        sys.exit(f"pool has {sum(pool.values())} items for {location_count} locations")

    early_one_of = list(start_obj.get_sphere_1(bool(o.PointOfNoReturnsInLogic)))
    early_one_of += start_obj.get_additional_items(o)
    if start_obj.get_sphere_0(bool(o.PointOfNoReturnsInLogic)):
        sys.exit("this start gives a sphere-0 item; add it to start.inventory")

    return {
        "format": 1,
        "game": "m4",
        "title": "Metroid Fusion",
        "source": {
            "apworld": "metroidfusion",
            "world_version": _world_version(init_src),
            "options": {k: getattr(o, k).value for k in OPTION_VALUES} | {
                "InfantMetroidsInPool": o.InfantMetroidsInPool.value,
                "InfantMetroidsRequired": o.InfantMetroidsRequired.value,
                "MissileDataAmmo": o.MissileDataAmmo.value, "MissileTankAmmo": o.MissileTankAmmo.value,
                "PowerBombDataAmmo": o.PowerBombDataAmmo.value, "PowerBombTankAmmo": o.PowerBombTankAmmo.value,
            },
        },
        "preset": {"logic": CHOSEN},
        "start": {"region": "Menu", "inventory": []},
        "goal": {"item": GOAL_ITEM},
        "items": {"pool": pool, "early": [], "early_one_of": early_one_of},
        "regions": regions,
        "locations": locs,
    }


def _world_version(init_src: str):
    for line in init_src.splitlines():
        line = line.strip()
        if line.startswith("version = "):
            return line.split("=", 1)[1].strip().strip('"')
    return None


def main():
    if len(sys.argv) not in (3, 4):
        sys.exit(__doc__)
    pkg_dir, out = Path(sys.argv[1]).resolve(), Path(sys.argv[2])
    use_preset(*sys.argv[3:4])
    doc = extract(pkg_dir)
    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_text(json.dumps(doc, indent=1) + "\n", encoding="utf-8")
    locs = doc["locations"]
    n_items = sum(1 for e in locs.values() if e["id"] is not None)
    n_exits = sum(len(r["exits"]) for r in doc["regions"].values())
    n_rules = sum(S.stats(e["rule"])["nodes"] for e in locs.values())
    print(f"{out}: {len(doc['regions'])} regions, {n_exits} exits, {n_items} item locations, "
          f"{len(locs) - n_items} events, {sum(doc['items']['pool'].values())} pool items, "
          f"{n_rules} location rule nodes", file=sys.stderr)


if __name__ == "__main__":
    main()
