"""
Extract AM2R logic from the AM2R apworld (the one Multisquared plays against) into QuadM's logic
JSON (docs/LOGIC_FORMAT.md).

Usage: python -I tools/logic/extract_am2r.py <apworld package dir> <out.json> [preset]
       python -I tools/logic/extract_am2r.py --apply <hard m2.json> <out.json> <preset>

preset: hard (m2.json: the apworld's own rules, AM2R's logic before presets) or medium
(m2-medium.json, New Game's default; DECISIONS.md #57). Medium adds requirements to some checks
(PRESET_ADDITIONS, ANDed with the apworld's rule) and rewrites others outright where the user
judged a requirement a hard trick or not a real wall (PRESET_REPLACEMENTS). --apply makes a
preset's file from an extracted Hard one, without the apworld.

The package dir is the apworld's `am2r` folder (the one holding rules.py). Its rules are small
lambdas over CollectionState; each is run against a concolic oracle (smconcolic.py) so every
"has" question becomes a tree leaf. The world's __init__ is not imported (it fetches version
metadata over the network); the few steps it performs are mirrored below and listed in the
output. Options are the apworld defaults (DECISIONS.md #17); QuadM's presets (#57) add to them.
"""

from __future__ import annotations

import importlib
import json
import math
import sys
import types
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import symlogic as S  # noqa: E402
import smconcolic as C  # noqa: E402

PKG = "worlds.am2r"  # items.py imports `worlds.am2r.options`
GOAL_ITEM = "The Galaxy is at Peace"
GOAL_LOCATION = "The Last Metroid is in Captivity"
A6_METROIDS = ["Deep Caves: Lil' Bro", "Deep Caves: Big Sis", "Omega Nest: SA-X Queen Lucina",
               "Omega Nest: Epsilon", "Omega Nest: Druid"]
A6_EXCLUDED = ["Deep Caves: Drivel Ballspark", "Deep Caves: Ramulken Lava Pool", "Deep Caves: After Omega"]
# Multisquared opens the Omega Nest (A6) only after MetroidsRequired Metroids; the apworld leaves
# that to the game. QuadM's fill must not count on A6 earlier, so the entrance gets the count.
METROID_GATE = ("Main Caves", "Deep Caves")
# QuadM's AM2R presets (DECISIONS.md #57). PRESET_ADDITIONS: requirements ANDed with the apworld's
# rule; PRESET_REPLACEMENTS: the whole rule, replacing the apworld's. Hard has none (the apworld).
def _any(*names):
    return S.or_(*[S.item(n) for n in names])


PRESET_ADDITIONS = {
    "hard": {},
    "medium": {   # the user, 2026-11-21 (The Tower first)
        "The Tower: After Tester": S.and_(S.item("Power Bomb", 3), S.item("Energy Tank", 3), S.item("Super Missile")),
                "The Tower: Variable \"GUH\"": _any("Space Jump", "Spider Ball"),
        "The Tower: Slagathor, the Ruler": S.and_(_any("Spider Ball", "Space Jump"), S.item("Super Missile")),
        "The Tower: Xander": S.and_(S.item("Space Jump"), S.item("Super Missile")),
        "The Tower: Anakin": S.item("Super Missile"),
        "The Tower: Mr.Sandman": S.and_(S.or_(S.item("Space Jump"), S.and_(S.item("Hi Jump"), S.item("Speed Booster"))),
                                        S.item("Super Missile")),
        "The Tower: Plasma Beam": S.and_(S.item("Power Bomb", 3), S.item("Energy Tank", 3), S.item("Super Missile")),
    },
}
# Bombs-only routes the user rates a hard trick (Patricia), and walls Hard over-asks for
_MAZE = S.and_(S.or_(S.item("Bombs"), S.item("Power Bomb", 4)),   # beating the maze
               _any("Spider Ball", "Space Jump"))                  # getting into it
PRESET_REPLACEMENTS = {
    "hard": {},
    "medium": {
        "The Tower: Patricia": S.and_(_any("Space Jump", "Spider Ball"), S.item("Super Missile")),
        "The Tower: Dark Maze": _MAZE,
        "The Tower: After Dark Maze": _MAZE,
        "The Tower: In the Ceiling": S.or_(S.and_(S.item("Power Bomb", 2), _any("Space Jump", "Spider Ball")),
                                           S.and_(S.item("Spider Ball"), S.item("Bombs"))),
    },
}
PRESETS = list(PRESET_ADDITIONS)


def apply_preset(doc: dict, preset: str) -> dict:
    """The Hard doc with `preset`'s additions; records the preset and lists what it added."""
    if preset not in PRESET_ADDITIONS:
        sys.exit(f"unknown preset {preset!r}: one of {', '.join(PRESETS)}")
    for name, extra in PRESET_ADDITIONS[preset].items():
        if name not in doc["locations"]:
            sys.exit(f"{preset}: no location {name!r}")
        doc["locations"][name]["rule"] = S.and_(doc["locations"][name]["rule"], extra)
        doc["source"]["quadm_additions"].append(f"{preset}: {name} also needs {json.dumps(extra, sort_keys=True)}")
    for name, rule in PRESET_REPLACEMENTS[preset].items():
        if name not in doc["locations"] or name in PRESET_ADDITIONS[preset]:
            sys.exit(f"{preset}: no location {name!r}, or it is also in PRESET_ADDITIONS")
        doc["locations"][name]["rule"] = rule
        doc["source"]["quadm_additions"].append(f"{preset}: {name} needs {json.dumps(rule, sort_keys=True)} (replaced)")
    doc["preset"] = {"logic": preset}
    return doc


def logic_file_name(preset: str) -> str:
    return "m2.json" if preset == "hard" else f"m2-{preset}.json"


COUNT_MAX = {"Metroid": 100, "Missile": 200, "Super Missile": 100, "Power Bomb": 100, "Energy Tank": 50}


# ---------------------------------------------------------------- AP stubs


class Option:
    default = 0

    def __init__(self, value=None):
        self.value = self.default if value is None else value

    def _v(self, o):
        return o.value if isinstance(o, Option) else o

    def __eq__(self, o): return self.value == self._v(o)
    def __ne__(self, o): return self.value != self._v(o)
    def __lt__(self, o): return self.value < self._v(o)
    def __le__(self, o): return self.value <= self._v(o)
    def __gt__(self, o): return self.value > self._v(o)
    def __ge__(self, o): return self.value >= self._v(o)
    def __sub__(self, o): return self.value - self._v(o)
    def __rtruediv__(self, o): return o / self.value
    def __truediv__(self, o): return self.value / self._v(o)
    def __int__(self): return int(self.value)
    def __index__(self): return int(self.value)
    def __bool__(self): return bool(self.value)
    __hash__ = object.__hash__


class Region:
    def __init__(self, name, player, world, hint=None):
        self.name = name
        self.locations = []
        self.exits = []

    def connect(self, target, name=None, rule=None):
        self.exits.append((target.name, rule))


class Location:
    def __init__(self, player, name, address, parent):
        self.name, self.address, self.parent = name, address, parent
        self.access_rule = None


class MultiWorld:
    def __init__(self):
        self.regions = []

    def get_region(self, name, player):
        for r in self.regions:
            if r.name == name:
                return r
        raise KeyError(name)


def install_stubs(pkg_dir: Path):
    opts = types.ModuleType("Options")
    for name in ["Choice", "Range", "Toggle", "DeathLink", "FreeText", "OptionList", "NamedRange"]:
        setattr(opts, name, type(name, (Option,), {}))
    opts.Option = Option
    opts.PerGameCommonOptions = type("PerGameCommonOptions", (), {})
    opts.Visibility = types.SimpleNamespace(none=0, template=1, simple_ui=2, complex_ui=4, spoiler=8, all=15)
    sys.modules["Options"] = opts
    base = types.ModuleType("BaseClasses")
    base.CollectionState = object
    base.Region, base.Location = Region, Location
    base.Item = type("Item", (), {"__init__": lambda self, *a, **k: None})
    base.ItemClassification = types.SimpleNamespace(progression=1, useful=2, filler=0, trap=4,
                                                    progression_skip_balancing=9)
    sys.modules["BaseClasses"] = base
    worlds = sys.modules.get("worlds") or types.ModuleType("worlds")
    worlds.__path__ = []
    sys.modules["worlds"] = worlds
    pkg = types.ModuleType(PKG)
    pkg.__path__ = [str(pkg_dir)]
    sys.modules[PKG] = pkg


def imp(name):
    return importlib.import_module(f"{PKG}.{name}")


# ---------------------------------------------------------------- symbolic state


class SymState:
    oracle: C.Oracle = None

    def has(self, name, player, count=1):
        return self.oracle.ge({name: 1}, count, False) if count != 1 or name in COUNT_MAX else \
            self.oracle.has(name)

    def has_any(self, names, player):
        return any(self.has(n, player) for n in sorted(names))

    def has_all(self, names, player):
        return all(self.has(n, player) for n in sorted(names))

    def can_reach(self, name, kind="Region", player=None):
        if kind != "Region":
            raise ValueError(f"can_reach {kind}")
        return self.oracle.ask(("region", name))


STATE = SymState()


def rule_tree(fn) -> object:
    if fn is None:
        return S.TRUE
    C.COUNT_MAX.clear()
    C.COUNT_MAX.update(COUNT_MAX)

    def run(o):
        STATE.oracle = o
        return bool(fn(STATE))
    paths = C.explore(run)
    sets = sorted({frozenset(l) for l, ok in paths if ok}, key=len)
    minimal = []
    for s in sets:
        if not any(m <= s for m in minimal):
            minimal.append(s)
    return S.or_(*(S.and_(*(literal(x) for x in sorted(m, key=repr))) for m in minimal))


def literal(lit):
    if lit[0] == "has":
        return S.item(lit[1])
    if lit[0] == "region":
        return {"region": lit[1]}
    if lit[0] == "ge":
        (name, c), = lit[1]
        return S.item(name, int(-(-lit[2] // c)))
    raise ValueError(lit)


# ---------------------------------------------------------------- extraction


def extract(pkg_dir: Path) -> dict:
    install_stubs(pkg_dir)
    options = imp("options")
    items = imp("items")
    regions_mod = imp("regions")
    locations_mod = imp("locations")
    meta = json.loads((pkg_dir / "archipelago.json").read_text(encoding="utf-8"))
    o = {name: cls() for name, cls in options.AM2ROptions.__annotations__.items()}
    o = types.SimpleNamespace(**o)
    settings = o.LocationSettings.value
    if settings != options.LocationSettings.option_add_metroids_no_A6:
        sys.exit("only LocationSettings add_metroids_no_A6 (the default) is supported")
    if o.TrapFillPercentage.value:
        sys.exit("traps are not supported")

    mw = MultiWorld()
    regions_mod.create_regions_and_locations(mw, 1)

    out_regions, out_locs = {}, {}
    for r in mw.regions:
        out_regions[r.name] = {"hint": None, "exits": []}
    for r in mw.regions:
        for target, rule in r.exits:
            tree = rule_tree(rule)
            if (r.name, target) == METROID_GATE:
                tree = S.and_(tree, S.item("Metroid", o.MetroidsRequired.value))
            out_regions[r.name]["exits"].append({"name": f"{r.name} -> {target}", "to": target, "rule": tree})
        for loc in r.locations:
            entry = {"region": r.name, "id": loc.address, "rule": rule_tree(loc.access_rule)}
            out_locs[loc.name] = entry
    data = {d.name: d for d in locations_mod.get_location_datas(None, 1)}
    for name, entry in out_locs.items():
        if entry["id"] is not None:
            entry["game_id"] = data[name].game_id
    out_locs[GOAL_LOCATION]["event"] = GOAL_ITEM
    # The Lab is also reachable from Hydro Station in the apworld's graph; the goal is still a
    # Metroid hunt, so it too asks for the count.
    out_locs[GOAL_LOCATION]["rule"] = S.and_(out_locs[GOAL_LOCATION]["rule"],
                                             S.item("Metroid", o.MetroidsRequired.value))
    for name in A6_METROIDS:
        out_locs[name]["locked"] = "Metroid"
    for name in A6_EXCLUDED:
        out_locs[name]["excluded"] = True

    # items.create_all_items with traps off
    unfilled = sum(1 for e in out_locs.values() if e["id"] is not None and "locked" not in e)
    pool: dict[str, int] = {}
    for name in items.create_fixed_item_pool():
        pool[name] = pool.get(name, 0) + 1
    for name in items.create_metroid_items(o.MetroidsRequired, o.MetroidsInPool, o.LocationSettings):
        pool[name] = pool.get(name, 0) + 1
    remaining = unfilled - sum(pool.values())
    world = types.SimpleNamespace(options=o)
    for name in items.create_random_items(remaining, world):
        pool[name] = pool.get(name, 0) + 1
    if sum(pool.values()) != unfilled:
        sys.exit(f"pool has {sum(pool.values())} items for {unfilled} locations")

    return {
        "format": 1,
        "game": "m2",
        "title": "AM2R",
        "source": {"apworld": "am2r", "world_version": meta.get("world_version"),
                   "options": {"LocationSettings": "add_metroids_no_A6",
                               "MetroidsRequired": o.MetroidsRequired.value,
                               "MetroidsInPool": o.MetroidsInPool.value,
                               "MissileWeight": o.MissileWeight.value,
                               "SuperMissileWeight": o.SuperMissileWeight.value,
                               "PowerBombWeight": o.PowerBombWeight.value,
                               "EnergyTankWeight": o.EnergyTankWeight.value,
                               "TrapFillPercentage": 0},
                   "quadm_additions": [f"{METROID_GATE[0]} -> {METROID_GATE[1]} needs "
                                       f"{o.MetroidsRequired.value} Metroids (the game's Omega Nest gate)",
                                       f"{GOAL_LOCATION} needs {o.MetroidsRequired.value} Metroids"]},
        "start": {"region": "Menu", "inventory": []},
        "goal": {"item": GOAL_ITEM},
        "items": {"pool": pool, "early": [],
                  # Multisquared's own item numbers (ItemData.game_id): what the hub's link sends
                  # in {"cmd":"locations"} and {"cmd":"items"} (the apworld's Client.py).
                  "game_ids": {name: d.game_id for name, d in
                               sorted(items.item_table.items(), key=lambda kv: kv[1].game_id)}},
        "regions": out_regions,
        "locations": out_locs,
    }


def main():
    if len(sys.argv) == 5 and sys.argv[1] == "--apply":
        doc = json.loads(Path(sys.argv[2]).read_text(encoding="utf-8"))
        if doc.get("preset", {}).get("logic", "hard") != "hard":
            sys.exit(f"{sys.argv[2]} is not the Hard file")
        doc.pop("preset", None)
        out = Path(sys.argv[3])
        out.write_text(json.dumps(S.canonical(apply_preset(doc, sys.argv[4])), indent=1) + "\n", encoding="utf-8")
        print(f"{out}: {sys.argv[4]}, {len(PRESET_ADDITIONS[sys.argv[4]])} rules added to, "
              f"{len(PRESET_REPLACEMENTS[sys.argv[4]])} replaced", file=sys.stderr)
        return
    if len(sys.argv) not in (3, 4):
        sys.exit(__doc__)
    pkg_dir, out = Path(sys.argv[1]).resolve(), Path(sys.argv[2])
    doc = apply_preset(extract(pkg_dir), sys.argv[3] if len(sys.argv) == 4 else "hard")
    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_text(json.dumps(S.canonical(doc), indent=1) + "\n", encoding="utf-8")   # stable order
    locs = doc["locations"]
    n_items = sum(1 for e in locs.values() if e["id"] is not None)
    print(f"{out}: {len(doc['regions'])} regions, {n_items} item locations "
          f"({sum(1 for e in locs.values() if 'locked' in e)} locked, "
          f"{sum(1 for e in locs.values() if e.get('excluded'))} excluded), "
          f"{sum(doc['items']['pool'].values())} pool items {doc['items']['pool']}", file=sys.stderr)


if __name__ == "__main__":
    main()
