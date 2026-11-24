"""
Extract Zero Mission logic from the MZM apworld into QuadM's logic JSON (docs/LOGIC_FORMAT.md).

Usage: python -I tools/logic/extract_mzm.py <apworld package dir> <out.json> [preset] [goal]

preset: easy | medium (the default: DECISIONS.md #17's options) | hard; goal: mecha_ridley (the
default) | bosses (DECISIONS.md #48). Each combination is its own file: m1.json is medium with
Mecha Ridley open, the others m1-<preset>[-bosses].json (logic_file_name below).

The package dir is the apworld's `mzm` folder (the one holding logic.py), as fetched by setup.
Nothing from Archipelago is needed: the few AP modules the logic files import are stubbed, and
logic.py's rule builders are swapped for symbolic ones before it runs. Options are the ones in
DECISIONS.md #17, folded in here, so the output holds items and reachability only.
"""

from __future__ import annotations

import importlib.util
import json
import sys
import types
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import symlogic as S  # noqa: E402

PKG = "mzm"

# ---------------------------------------------------------------- options (DECISIONS.md #17)


class Opt(int):
    """An option value that compares equal to its number or its name, like AP's Choice."""

    def __new__(cls, value: int, name: str = ""):
        o = int.__new__(cls, value)
        o.name = name
        return o

    @property
    def value(self):
        return int(self)

    def __eq__(self, other):
        if isinstance(other, str):
            return self.name == other
        return int(self) == other

    __hash__ = int.__hash__


OPTIONS = {
    "goal": Opt(0, "mecha_ridley"),          # QuadM's own goal sits above the games; see LOGIC_FORMAT.md
    "metroid_dna_required": Opt(0),
    "metroid_dna_available": Opt(0),
    "game_difficulty": Opt(0, "normal"),
    "chozodia_access": Opt(0, "open"),
    "layout_patches": Opt(1, "true"),
    "selected_patches": set(),
    "morph_ball": Opt(1, "early"),
    "fully_powered_suit": Opt(2, "start_with"),
    "walljumps": Opt(2, "enabled_not_logical"),
    "spring_ball": False,
    "logic_difficulty": Opt(1, "normal"),
    "combat_logic_difficulty": Opt(1, "normal"),
    "ibj_in_logic": Opt(0, "none"),
    "hazard_runs": Opt(0, "disabled"),
    "tricky_shinesparks": False,
    "tricks_allowed": set(),
    "tricks_denied": set(),
}

# Logic presets (DECISIONS.md #48): the options each changes from OPTIONS above (which is Medium).
PRESETS = {
    "easy": {
        "logic_difficulty": Opt(0, "simple"),
        "combat_logic_difficulty": Opt(0, "relaxed"),
    },
    "medium": {},
    "hard": {
        "logic_difficulty": Opt(2, "advanced"),
        "ibj_in_logic": Opt(2, "horizontal_and_vertical"),
        "hazard_runs": Opt(1, "normal"),
        "walljumps": Opt(3, "enabled"),
        "tricky_shinesparks": True,
    },
}
GOALS = {"mecha_ridley": Opt(0, "mecha_ridley"), "bosses": Opt(1, "bosses")}
CHOSEN = ["medium", "mecha_ridley"]


def logic_file_name(preset: str, goal: str) -> str:
    return "m1" + ("" if preset == "medium" else "-" + preset) + ("-bosses" if goal == "bosses" else "") + ".json"


def use_options(preset: str = "medium", goal: str = "mecha_ridley"):
    """Sets OPTIONS (and the stub world's) to a preset and goal, before extracting or checking."""
    if preset not in PRESETS or goal not in GOALS:
        sys.exit(f"unknown preset or goal: {preset} {goal}")
    OPTIONS.update(PRESETS[preset])
    OPTIONS["goal"] = GOALS[goal]
    CHOSEN[:] = [preset, goal]
    WORLD.options = types.SimpleNamespace(**OPTIONS)


# Items the player starts with (generate_early), and the generator-only item that is never held.
START_INVENTORY = ["Fully Powered Suit", "Wall Jump"]
FIXED = {name: True for name in START_INVENTORY}
FIXED["SEQUENCE BREAKS"] = False
if not OPTIONS["spring_ball"]:
    FIXED["Spring Ball"] = False  # removed from the pool; Hi-Jump gives spring ball instead

EVENTS = {  # MZMWorld.create_regions -> place_event(item, location)
    "Kraid Zipline Activator": "Ziplines Activated",
    "Kraid": "Kraid Defeated",
    "Ridley": "Ridley Defeated",
    "Mother Brain": "Mother Brain Defeated",
    "Chozo Ghost": "Chozo Ghost Defeated",
    "Mecha Ridley": "Mecha Ridley Defeated",
    "Chozodia Space Pirate's Ship": "Mission Accomplished!",
}
GOAL_ITEM = "Mission Accomplished!"

# ---------------------------------------------------------------- stubs


class World:
    player = 1
    glitches_item_name = "SEQUENCE BREAKS"

    def __init__(self):
        self.options = types.SimpleNamespace(**OPTIONS)
        self.trick_allow_list: list[str] = []
        self.sequence_break_tricks: list[str] = []
        self.multiworld = MultiWorld()

    def is_universal_tracker(self):
        return False


class SymState:
    def has(self, name, player, count=1):
        return S.item(name, count, FIXED)

    def count(self, name, player):
        if name in FIXED:
            return S.Count({}, 1 if FIXED[name] else 0)
        return S.Count({name: 1})

    def can_reach_location(self, name, player):
        return {"loc": name}

    def can_reach_entrance(self, name, player):
        return {"exit": name}




class SymRequirement:
    """Base for the apworld's Requirement: evaluates each rule lambda once, symbolically."""

    def __init__(self, rule=None, tree=None):
        if tree is None:
            tree = rule(WORLD, STATE)
            if not isinstance(tree, (bool, dict)):
                raise TypeError(f"rule produced {type(tree).__name__}, not a tree")
        self.tree = tree

    def create_rule(self, world):
        return self.tree

    @property
    def rule(self):
        raise RuntimeError("symbolic Requirement has no callable rule")


def sym_all(args):
    return _make(S.and_(*(a.tree for a in args)))


def sym_any(args):
    return _make(S.or_(*(a.tree for a in args)))


def _req():
    return sys.modules[f"{PKG}.logic"].Requirement


def _make(tree):
    r = object.__new__(_req())
    SymRequirement.__init__(r, tree=tree)
    return r


class Region:
    def __init__(self, name, player, multiworld, hint=None):
        self.name, self.hint = name, hint
        self.locations: list[Location] = []
        self.exits: list[dict] = []

    def connect(self, target, name=None, rule=None):
        self.exits.append({"name": name, "to": target.name, "rule": S.TRUE if rule is None else rule})


class Location:
    def __init__(self, player, name, address, parent):
        self.name, self.address, self.parent = name, address, parent
        self.rule = S.TRUE
        self.game = None


class MultiWorld:
    def __init__(self):
        self.regions: list[Region] = []
        self.game = {1: "Metroid: Zero Mission"}

    def get_region(self, name, player):
        for r in self.regions:
            if r.name == name:
                return r
        raise KeyError(name)

    def get_location(self, name, player):
        for r in self.regions:
            for loc in r.locations:
                if loc.name == name:
                    return loc
        raise KeyError(name)


def add_rule(location, rule, combine="and"):
    if callable(rule):  # reference (unmodified) apworld, used by check_logic.py
        prev = location.rule
        if prev is S.TRUE:
            location.rule = rule
        elif combine == "and":
            location.rule = lambda state, a=prev, b=rule: a(state) and b(state)
        else:
            location.rule = lambda state, a=prev, b=rule: a(state) or b(state)
        return
    location.rule = S.and_(location.rule, rule) if combine == "and" else S.or_(location.rule, rule)


class ItemClassification:
    progression = "progression"
    filler = "filler"
    useful = "useful"
    trap = "trap"
    progression_skip_balancing = "progression_skip_balancing"


WORLD = World()
STATE = SymState()


def install_stubs(pkg_dir: Path):
    base = types.ModuleType("BaseClasses")
    base.CollectionState = object
    base.Region, base.Location, base.MultiWorld = Region, Location, MultiWorld
    base.Item = type("Item", (), {})
    base.ItemClassification = ItemClassification
    sys.modules["BaseClasses"] = base

    worlds = types.ModuleType("worlds")
    worlds.__path__ = []
    generic = types.ModuleType("worlds.generic")
    generic.__path__ = []
    rules = types.ModuleType("worlds.generic.Rules")
    rules.add_rule = add_rule
    sys.modules.update({"worlds": worlds, "worlds.generic": generic, "worlds.generic.Rules": rules})

    pkg = types.ModuleType(PKG)
    pkg.__path__ = [str(pkg_dir)]
    sys.modules[PKG] = pkg
    patcher = types.ModuleType(f"{PKG}.patcher")  # skip patcher/__init__ (ROM patching, bsdiff4)
    patcher.__path__ = [str(pkg_dir / "patcher")]
    sys.modules[f"{PKG}.patcher"] = patcher


def load_logic(pkg_dir: Path):
    src = (pkg_dir / "logic.py").read_text(encoding="utf-8")
    swaps = [
        ("class Requirement(NamedTuple):\n    rule: Callable[[MZMWorld, CollectionState], bool]\n",
         "class Requirement(_SymRequirement):\n"),
        ("    def create_rule(self, world: MZMWorld):\n        return functools.partial(self.rule, world)\n",
         ""),
        ("return Requirement(lambda world, state: builtins.all(req.rule(world, state) for req in args))",
         "return _sym_all(args)"),
        ("return Requirement(lambda world, state: builtins.any(req.rule(world, state) for req in args))",
         "return _sym_any(args)"),
    ]
    for old, new in swaps:
        if src.count(old) != 1:
            sys.exit(f"logic.py no longer matches the extractor (looking for {old.splitlines()[0]!r}); "
                     "update extract_mzm.py for this apworld version")
        src = src.replace(old, new)
    name = f"{PKG}.logic"
    mod = types.ModuleType(name)
    mod.__file__ = str(pkg_dir / "logic.py")
    mod.__package__ = PKG
    mod._SymRequirement, mod._sym_all, mod._sym_any = SymRequirement, sym_all, sym_any
    sys.modules[name] = mod
    exec(compile(src, mod.__file__, "exec"), mod.__dict__)
    return mod


def imp(name):
    return importlib.import_module(f"{PKG}.{name}")


# ---------------------------------------------------------------- extraction


def allowed_tricks(tricks):
    """MZMWorld.generate_early's trick list for our options (no universal tracker)."""
    o = WORLD.options
    allowed: set[str] = set()
    if o.logic_difficulty >= 1:
        allowed.update(tricks.tricks_normal)
    if o.logic_difficulty >= 2:
        allowed.update(tricks.tricks_advanced)
    if o.hazard_runs == 1:
        allowed.update(tricks.hazard_runs_normal)
    if o.hazard_runs == 2:
        allowed.update(tricks.hazard_runs_minimal)
    if o.tricky_shinesparks:
        allowed.update(tricks.tricky_shinesparks)
    for name in o.tricks_allowed:
        allowed.update(tricks.trick_groups.get(name, {name}))
    for name in o.tricks_denied:
        allowed.difference_update(tricks.trick_groups.get(name, {name}))
    return sorted(allowed)


def item_pool(items, location_count: int) -> tuple[dict[str, int], list[str]]:
    """MZMWorld.create_items for our options. Returns (pool, early items placed in sphere 1)."""
    o = WORLD.options
    early = ["Morph Ball"] if o.morph_ball == "early" else []
    removed = set(START_INVENTORY) | set(early)
    if not o.spring_ball:
        removed.add("Spring Ball")
    if o.walljumps == "disabled":
        removed.add("Wall Jump")
    pool: dict[str, int] = {}
    for name in items.major_item_data_table:
        if name not in removed:
            pool[name] = 1
    if o.goal == "metroid_dna":
        pool["Metroid DNA"] = int(o.metroid_dna_available)
    pool["Energy Tank"] = 12
    pool["Power Bomb Tank"] = 9
    pool["Super Missile Tank"] = 15
    pool["Missile Tank"] = 50
    size = location_count - len(early)  # fully_powered_suit start_with locks nothing
    total = sum(pool.values())
    if total > size:  # upstream trims the last (missile) tanks
        pool["Missile Tank"] -= total - size
    elif total < size:
        pool["Missile Tank"] += size - total  # filler; junk_fill_weights default is missiles-heavy
        # TODO: mirror junk_fill_weights exactly once we decide QuadM's filler policy
    return pool, early


def extract(pkg_dir: Path) -> dict:
    install_stubs(pkg_dir)
    load_logic(pkg_dir)
    tricks = imp("tricks")
    WORLD.trick_allow_list = allowed_tricks(tricks)
    rules = imp("rules")
    regions = imp("regions")
    locations = imp("locations")
    items = imp("items")
    meta = json.loads((pkg_dir / "archipelago.json").read_text(encoding="utf-8"))

    regions.create_regions_and_connections(WORLD)
    rules.set_location_rules(WORLD, locations.full_location_table)

    out_regions, out_locs = {}, {}
    for r in WORLD.multiworld.regions:
        out_regions[r.name] = {"hint": r.hint, "exits": r.exits}
        for loc in r.locations:
            data = locations.full_location_table[loc.name]
            entry = {"region": r.name, "id": data.id, "rule": loc.rule}
            if loc.name in EVENTS:
                entry["event"] = EVENTS[loc.name]
            out_locs[loc.name] = entry

    missing = set(EVENTS) - set(out_locs)
    if missing:
        sys.exit(f"event locations not found: {sorted(missing)}")

    location_count = sum(1 for e in out_locs.values() if e["id"] is not None)
    pool, early = item_pool(items, location_count)

    return {
        "format": 1,
        "game": "m1",
        "title": meta["game"],
        "source": {
            "apworld": "mzm",
            "world_version": meta.get("world_version"),
            "options": {k: (sorted(v) if isinstance(v, set) else
                            (v.name or int(v)) if isinstance(v, Opt) else v)
                        for k, v in OPTIONS.items()},
            "tricks_in_logic": WORLD.trick_allow_list,
        },
        "preset": {"logic": CHOSEN[0], "goal": CHOSEN[1]},
        "start": {"region": "Menu", "inventory": START_INVENTORY},
        "goal": {"item": GOAL_ITEM},
        "items": {"pool": pool, "early": early},
        "regions": out_regions,
        "locations": out_locs,
    }


def main():
    if len(sys.argv) not in (3, 4, 5):
        sys.exit(__doc__)
    use_options(*sys.argv[3:5])
    pkg_dir, out = Path(sys.argv[1]).resolve(), Path(sys.argv[2])
    doc = extract(pkg_dir)
    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_text(json.dumps(doc, indent=1) + "\n", encoding="utf-8")
    locs = doc["locations"]
    n_items = sum(1 for e in locs.values() if e["id"] is not None)
    n_rules = sum(S.stats(e["rule"])["nodes"] for e in locs.values())
    print(f"{out}: {len(doc['regions'])} regions, {n_items} item locations, "
          f"{len(locs) - n_items} events, {sum(doc['items']['pool'].values())} pool items, "
          f"{len(doc['source']['tricks_in_logic'])} tricks in logic, {n_rules} location rule nodes",
          file=sys.stderr)


if __name__ == "__main__":
    main()
