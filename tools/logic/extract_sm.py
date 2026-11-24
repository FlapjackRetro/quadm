"""
Extract Super Metroid logic from the SM apworld (VARIA) into QuadM's logic JSON
(docs/LOGIC_FORMAT.md).

Usage: python -I tools/logic/extract_sm.py <sm package dir> <out.json> [preset]

preset: one of VARIA's six skill presets (DECISIONS.md #49): newbie, casual, regular (the
default), veteran, expert, master. m3.json is Regular; the others are m3-<preset>.json.

The package dir is Archipelago's `worlds/sm` folder (source, or the compiled .pyc files of an
installed apworld when run with the same Python version). VARIA's rules are plain Python over an
SMBoolManager, with difficulties and some arithmetic (ammo, energy, boss fights). Instead of
rewriting them, this runs them unchanged against a manager whose inventory questions go to a
concolic oracle (smconcolic.py) and collects every path. Each cached VARIA helper (the
`@Cache.decorator` ones that return an SMBool) becomes a named sub-rule per difficulty it can
pass at, so the trees stay small and difficulties add up the way VARIA adds them.

Settings mirror the apworld's defaults with DECISIONS.md #17: preset Regular, max difficulty
hardcore, vanilla area/boss layout, layout patches on, VARIA tweaks off, gravity Balanced, start
at the Landing Site, objectives "kill all G4", vanilla Tourian.
"""

from __future__ import annotations

import importlib
import json
import sys
import time
import types
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import symlogic as S  # noqa: E402
import smconcolic as C  # noqa: E402

SETTINGS = {
    "preset": "regular",
    "max_difficulty": "hardcore",
    "start_location": "Landing Site",
    "layout_patches": True,
    "varia_tweaks": False,
    "gravity_behaviour": "Balanced",
    "objectives": ["kill all G4"],
    "tourian": "Vanilla",
}
PLAYER = 1
PRESETS = ["newbie", "casual", "regular", "veteran", "expert", "master"]   # DECISIONS.md #49


def use_preset(preset: str = "regular"):
    """Sets the VARIA preset, before setup() (extracting, checking or making boss vectors)."""
    if preset not in PRESETS:
        sys.exit(f"unknown preset {preset!r}; one of {', '.join(PRESETS)}")
    SETTINGS["preset"] = preset


def logic_file_name(preset: str) -> str:
    return "m3.json" if preset == "regular" else f"m3-{preset}.json"
NUMERIC_HELPERS = {"energyReserveCount", "getBeamDamage"}  # cached but return numbers, not SMBools
# Helpers that are not monotone: canExitWaveBeam asks for a second Missile only when the first
# went into the red door ("Missile" in the door's SMBool.items), so 1 Missile + 0 Super fails
# while 0 Missile + 1 Super passes. The tree format has no negation, so wnot() counts as false
# inside these: the rule then always asks for 2 Missiles there (stricter than VARIA, never looser).
CONSERVATIVE_HELPERS = {"canExitWaveBeam"}
# Helpers whose result's .items list other code inspects ("was the red door opened with a
# Missile?"); a named sub-rule cannot carry that, so these run inline.
INLINE_HELPERS = NUMERIC_HELPERS | {"canOpenRedDoors", "canOpenGreenDoors", "canOpenYellowDoors",
                                    "canOpenEyeDoors", "canGrappleEscape"}
# Boss fights simulate damage over time from ammo, beams and energy; enumerating them symbolically
# takes hours. They stay VARIA's own code: the logic file names them as native leaves
# {"native": helper, "atMost": d} ("the fight passes at difficulty <= d"), the checker runs the
# real helper, and the C++ fill carries a port of VARIA's boss math (see LOGIC_FORMAT.md).
NATIVE_HELPERS = {"enoughStuffSporeSpawn", "enoughStuffCroc", "enoughStuffBotwoon", "enoughStuffGT",
                  "enoughStuffsRidley", "enoughStuffsKraid", "enoughStuffsDraygon",
                  "enoughStuffsPhantoon", "enoughStuffsMotherbrain"}


class V:
    """Loaded VARIA modules and the shared manager."""


def install_stubs(pkg_dir: Path):
    for m in ["BaseClasses", "Utils", "Options", "settings", "worlds.AutoWorld", "worlds.generic",
              "worlds.generic.Rules", "Fill", "NetUtils", "worlds.LauncherComponents", "worlds.Files"]:
        mod = types.ModuleType(m)
        mod.__path__ = []

        def ga(n, m=m):
            if n.startswith("__"):
                raise AttributeError(n)
            return type(n, (object,), {"__init__": lambda self, *a, **k: None})
        mod.__getattr__ = ga
        sys.modules[m] = mod
    sys.modules["Utils"].__version__ = "0.6.8"
    worlds = types.ModuleType("worlds")
    worlds.__path__ = []
    sys.modules["worlds"] = worlds
    sm = types.ModuleType("worlds.sm")
    sm.__path__ = [str(pkg_dir)]  # do not run worlds/sm/__init__ (AP world class, client, ROM)
    sys.modules["worlds.sm"] = sm


def imp(name):
    return importlib.import_module("worlds.sm.variaRandomizer." + name)


def setup(pkg_dir: Path):
    install_stubs(pkg_dir)
    v = V()
    v.params = imp("utils.parameters")
    utils = imp("utils.utils")
    utils.PresetLoader.factory(
        str(pkg_dir / "variaRandomizer" / "standard_presets" / f"{SETTINGS['preset']}.json")).load(PLAYER)
    v.maxDiff = v.params.text2diff[SETTINGS["max_difficulty"]]
    v.Logic = imp("logic.logic").Logic
    v.Logic.factory("vanilla")
    rp = imp("rom.rom_patches").RomPatches
    v.GraphUtils = imp("graph.graph_utils").GraphUtils
    v.graph_utils = imp("graph.graph_utils")
    # randomizer.py: ActivePatches for this player
    rp.ActivePatches[PLAYER] = (rp.Total if SETTINGS["layout_patches"] else rp.TotalBase).copy()
    rp.ActivePatches[PLAYER].remove(rp.BlueBrinstarBlueDoor)
    rp.ActivePatches[PLAYER] += v.GraphUtils.getGraphPatches(SETTINGS["start_location"])
    if SETTINGS["gravity_behaviour"] != "Balanced":
        rp.ActivePatches[PLAYER].remove(rp.NoGravityEnvProtection)
    if SETTINGS["gravity_behaviour"] == "Progressive":
        rp.ActivePatches[PLAYER].append(rp.ProgressiveSuits)
    if SETTINGS["varia_tweaks"]:
        rp.ActivePatches[PLAYER] += rp.VariaTweaks
    imp("utils.doorsmanager").DoorsManager.setDoorsColor(PLAYER)
    obj = imp("utils.objectives").Objectives(PLAYER, SETTINGS["tourian"] != "Disabled")
    for goal in SETTINGS["objectives"]:
        obj.addGoal(goal)
    obj.expandGoals()
    v.SMBool = imp("logic.smbool")
    v.Cache = imp("logic.cache").Cache
    v.items = imp("rando.Items").ItemManager.Items
    v.sm = imp("logic.smboolmanager").SMBoolManager(PLAYER, v.maxDiff)
    return v


# ---------------------------------------------------------------- symbolic manager


# graph_helpers.canGrappleEscape reads "InfiniteBombJump" in the knows of a result built from
# canInfiniteBombJump (it tightens the hell run), so that helper's stub returns its knows
KNOWS_HELPERS = {"canInfiniteBombJump"}


class Engine:
    def __init__(self, v, count_max):
        self.v = v
        self.count_max = count_max
        C.COUNT_MAX.clear()
        C.COUNT_MAX.update(count_max)
        self.oracle = None
        self.atoms = {}       # key -> list of difficulties it can pass at (ascending, <= maxDiff)
        self.atom_defs = {}   # helper id -> tree
        self.atom_knows = {}  # key -> {difficulty: knows list}: canGrappleEscape reads IBJ's knows
        self.stats = {}
        sm = v.sm
        smb = v.SMBool

        def have(item):
            o = self.oracle
            ok = o.ge({item: 1}, 1, False) if item in count_max else o.has(item)
            return smb.SMBool(True, items=[item]) if ok else smb.smboolFalse

        def item_count(item):
            return C.SymInt(self.oracle, {item: 1})

        def energy_ok(count, difficulty=0):  # SMBoolManager.energyReserveCountOk minus display text
            if sm.energyReserveCount() >= count:
                return smb.SMBool(True, difficulty)
            return smb.smboolFalse

        sm.haveItem = have
        sm.itemCount = item_count
        sm.energyReserveCountOk = energy_ok

        helpers = sm.helpers
        for cls in type(helpers).__mro__:
            for name, fn in vars(cls).items():
                if (callable(fn) and getattr(fn, "__name__", "") == "_decorator"
                        and name not in INLINE_HELPERS and not hasattr(helpers, f"_atom_{name}")):
                    wrapper = self._atom(name, fn.__get__(helpers))
                    setattr(helpers, name, wrapper)
                    setattr(helpers, f"_atom_{name}", True)
                    if hasattr(sm, name):
                        setattr(sm, name, wrapper)

    def _atom(self, name, orig):
        if name in NATIVE_HELPERS:
            return self._native(name)
        def call(*args):
            key = (name, args)
            if key not in self.atoms:
                self._extract_atom(key, orig)
            if self.atoms[key] is None:  # not an SMBool helper: run it inline
                return orig(*args)
            o = self.oracle
            for d in self.atoms[key]:
                if o.ask(("helper", key, d)):
                    return self.v.SMBool.SMBool(True, d, knows=list(self.atom_knows[key][d]))
            return self.v.SMBool.smboolFalse
        return call

    def _native(self, name):
        # integer thresholds are exact: every other difficulty VARIA adds to a boss fight is an
        # integer, so "boss + rest <= maxDiff" is "boss <= maxDiff - rest" for an integer rest
        steps = list(range(0, int(self.v.maxDiff) + 1))

        def call(*args):
            if args:
                raise ValueError(f"native helper {name} called with arguments")
            o = self.oracle
            for d in steps:
                if o.ask(("native", name, d)):
                    return self.v.SMBool.SMBool(True, d)
            return self.v.SMBool.smboolFalse
        return call

    def _extract_atom(self, key, orig):
        saved = self.oracle
        t0 = time.time()
        probe = C.Oracle([])
        self.oracle = probe
        self.v.Cache.reset()
        if not isinstance(orig(*key[1]), self.v.SMBool.SMBool):
            self.oracle = saved
            self.v.Cache.reset()
            self.atoms[key] = None
            return
        sm = self.v.sm
        if key[0] in CONSERVATIVE_HELPERS:
            sm.wnot = lambda *a: self.v.SMBool.smboolFalse
        try:
            paths = self.explore(lambda: orig(*key[1]), with_knows=True)
        finally:
            sm.__dict__.pop("wnot", None)
        self.oracle = saved
        self.v.Cache.reset()
        diffs = sorted({d for _, (ok, d, _k) in paths if ok and d <= self.v.maxDiff})
        # KNOWS_HELPERS stubs return their knows; every path passing at exactly difficulty d must
        # agree on them for that to be exact
        knows = {}
        for d in diffs:
            ks = {k if key[0] in KNOWS_HELPERS else frozenset()
                  for _, (ok, dd, k) in paths if ok and dd == d}
            if len(ks) != 1:
                raise RuntimeError(f"helper {key} passes at difficulty {d} with differing knows {ks}")
            knows[d] = sorted(next(iter(ks)))
        self.atom_knows[key] = knows
        self.atoms[key] = diffs
        for d in diffs:
            self.atom_defs[helper_id(key, d)] = self.tree(paths, lambda r, d=d: r[0] and r[1] <= d)
        self.stats[helper_id(key)] = (len(paths), round(time.time() - t0, 2))

    def explore(self, fn, with_knows=False):
        def run(o):
            self.oracle = o
            self.v.Cache.reset()
            r = fn()
            if with_knows:
                return (bool(r.bool), r.difficulty, frozenset(r.knows) if r.bool else frozenset())
            return (bool(r.bool), r.difficulty)
        return C.explore(run, limit=2_000_000)

    def rule(self, fn, label):
        t0 = time.time()
        paths = self.explore(fn)
        self.stats[label] = (len(paths), round(time.time() - t0, 2))
        return self.tree(paths, lambda r: r[0] and r[1] <= self.v.maxDiff)

    def tree(self, paths, passes):
        sets = {frozenset(lits) for lits, r in paths if passes(r)}
        # drop supersets early (cheap absorption); S.or_ does the count-aware rest
        ordered = sorted(sets, key=len)
        minimal = []
        for s in ordered:
            if not any(m <= s for m in minimal):
                minimal.append(s)
        return S.or_(*(S.and_(*(self.literal(l) for l in sorted(m, key=repr))) for m in minimal))

    def literal(self, lit):
        kind = lit[0]
        if kind == "has":
            return S.item(self.name(lit[1]))
        if kind == "helper":
            return {"helper": helper_id(lit[1], lit[2])}
        if kind == "native":
            return {"native": lit[1], "atMost": lit[2]}
        if kind == "ge":
            _, terms, t, strict = lit
            if any(c <= 0 for _, c in terms):
                raise ValueError(f"non-monotone count literal {lit}")
            if len(terms) == 1 and float(terms[0][1]).is_integer():
                name, c = terms[0]
                need = -(-t // c) if not strict else (t // c) + 1
                return S.item(self.name(name), int(need))
            at_least = t + (1e-9 if strict else 0)
            return {"sum": {self.name(n): c for n, c in terms}, "atLeast": at_least}
        raise ValueError(lit)

    def name(self, varia_type):
        item = self.v.items.get(varia_type)
        return item.Name if item is not None else varia_type


def helper_id(key, d=None):
    name, args = key
    base = name if not args else f"{name}({','.join(repr(a) for a in args)})"
    return base if d is None else f"{base}@{d:g}"


# ---------------------------------------------------------------- extraction


def extract(pkg_dir: Path, count_max: dict[str, int]) -> dict:
    v = setup(pkg_dir)
    e = Engine(v, count_max)
    sm = v.sm
    Logic = v.Logic

    regions, locs = {}, {}
    aps = [ap for ap in Logic.accessPoints if not ap.Escape]
    ap_by_name = {ap.Name: ap for ap in Logic.accessPoints}
    for ap in aps:
        regions[ap.Name] = {"hint": ap.GraphArea, "exits": []}
    for ap in aps:
        for dest, fn in ap.intraTransitions.items():
            regions[ap.Name]["exits"].append({"name": f"{ap.Name}->{dest}", "to": dest,
                                              "rule": e.rule(lambda fn=fn: fn(sm), f"{ap.Name}->{dest}")})
    # vanilla area and boss transitions, both directions; rule = the source door's traverse
    gu = v.graph_utils
    pairs = list(gu.vanillaTransitions) + list(gu.vanillaBossesTransitions)
    done = set()
    for a, b in pairs:
        for src, dst in ((a, b), (b, a)):
            if (src, dst) in done:
                continue
            done.add((src, dst))
            trav = ap_by_name[src].traverse
            regions[src]["exits"].append({"name": f"{src}->{dst}", "to": dst,
                                          "rule": e.rule(lambda t=trav: t(sm), f"{src}->{dst}")})
    regions["Menu"] = {"hint": None, "exits": [{"name": "StartAP", "to": SETTINGS["start_location"],
                                                "rule": S.TRUE}]}

    for loc in Logic.locations:
        name = loc.Name
        regions[name] = {"hint": loc.GraphArea, "exits": []}
        for ap_name, fn in loc.AccessFrom.items():
            regions[ap_name]["exits"].append({"name": f"{ap_name}->{name}", "to": name,
                                              "rule": e.rule(lambda fn=fn: fn(sm), f"{ap_name}->{name}")})
        rule = e.rule(lambda l=loc: l.Available(sm), f"loc {name}")
        if loc.PostAvailable is not None:
            rule = S.and_(rule, e.rule(lambda l=loc: l.PostAvailable(sm), f"post {name}"))
        entry = {"region": name, "id": None if loc.isBoss() else loc.Id, "rule": rule}
        if loc.isBoss():
            entry["event"] = e.name(loc.BossItemType)
        locs[name] = entry

    return {
        "format": 1,
        "game": "m3",
        "title": "Super Metroid",
        "source": {"apworld": "sm", "varia": SETTINGS},
        "preset": {"logic": SETTINGS["preset"]},
        "start": {"region": "Menu", "inventory": []},
        "goal": {"item": "Mother Brain"},
        "items": items(e),
        "helpers": e.atom_defs,
        "native": native_data(v),
        "regions": regions,
        "locations": locs,
    }, e


def items(e):
    """VARIA's item pool for the apworld's options (majorsSplit Full, energy vanilla, minors 100%,
    ammo 3:2:1, strictMinors off), as ItemPoolGeneratorMajors builds it: the majors and Energy
    and Reserve Tanks, a starter 2 Missiles, 2 Supers and 1 Power Bomb (plus a Missile when the
    preset does not allow the Ice Zebetite skip), then every remaining location gets an ammo tank
    drawn independently at 3:2:1. QuadM keeps that random split (DECISIONS.md #17): the fill draws
    `random_fill` per seed. Cross-checked against VARIA's own generator below."""
    import random as _random
    from collections import Counter
    v = e.v
    sm = X_real_manager(v)
    zeb = sm.knowsIceZebSkip()
    fixed = Counter({"Missile": 2, "Super": 2, "PowerBomb": 1})
    if not (zeb.bool and zeb.difficulty <= v.maxDiff):
        fixed["Missile"] += 1
    gen = imp("rando.Items")
    qty = {"energy": "vanilla", "minors": 100, "ammo": {"Missile": 3.0, "Super": 2.0, "PowerBomb": 1.0},
           "strictMinors": False}
    bosses = [loc.BossItemType for loc in v.Logic.locations if loc.isBoss()]
    n_locs = len(v.Logic.locations)
    pools = []
    for seed in range(50):
        im = gen.ItemManager("Full", qty, sm, n_locs, bosses, v.maxDiff, _random.Random(seed))
        im.createItemPool()
        pools.append(Counter(i.Type for i in im.getItemPool() if i.Type not in bosses))
    ammo = ("Missile", "Super", "PowerBomb")
    for t in pools[0]:
        if t not in ammo:
            fixed[t] = pools[0][t]
            if any(p[t] != pools[0][t] for p in pools):
                raise RuntimeError(f"VARIA pool count of {t} varies; update items() in extract_sm.py")
    total = sum(pools[0].values())
    random_count = total - sum(fixed.values())
    for p in pools:
        if sum(p.values()) != total or any(p[a] < fixed[a] for a in ammo):
            raise RuntimeError("VARIA ammo generation changed; update items() in extract_sm.py")
    fixed["Morph"] -= 1  # placed first, in sphere 1 (morphPlacement early); not in the pool
    pool = {e.name(t): n for t, n in sorted(fixed.items()) if n}
    weights = {e.name(a): w for a, w in qty["ammo"].items()}
    return {"pool": pool, "random_fill": {"count": random_count, "weights": weights},
            "early": ["Morph Ball"]}


NATIVE_KNOWS = ["LowAmmoCroc", "LowStuffBotwoon", "LowStuffGT", "DraygonGrappleKill", "MicrowaveDraygon",
                "DraygonSparkKill", "MicrowavePhantoon"]
NATIVE_PATCHES = ["NoGravityEnvProtection", "ProgressiveSuits", "NerfedCharge", "NerfedRainbowBeam",
                  "TourianSpeedup"]
NATIVE_ITEMS = ["Missile", "Super", "PowerBomb", "ETank", "Reserve", "Charge", "Ice", "Wave", "Spazer",
                "Plasma", "Varia", "Gravity", "Morph", "ScrewAttack", "Grapple", "XRayScope", "SpeedBooster"]


def native_data(v):
    """What src/varia_bosses.cpp needs to run VARIA's boss fights for this preset."""
    sm = X_real_manager(v)
    rp = imp("rom.rom_patches").RomPatches
    S = v.params.Settings
    knows = {}
    for k in NATIVE_KNOWS:
        r = getattr(sm, "knows" + k)()
        knows[k] = {"known": bool(r.bool), "difficulty": r.difficulty}
    bosses = {}
    for name, tbl in S.bossesDifficulty.items():
        bosses[name] = {"rate": tbl.get("Rate"),
                        "energy": sorted([float(k), float(d)] for k, d in tbl.get("Energy", {}).items())}
    return {
        "engine": "varia_bosses",
        "items": {t: v.items[t].Name for t in NATIVE_ITEMS},
        "algo": dict(S.algoSettings),
        "bosses": bosses,
        "knows": knows,
        "patches": {p: bool(rp.has(PLAYER, getattr(rp, p)).bool) for p in NATIVE_PATCHES},
        "easy": v.params.easy,
        "medium": v.params.medium,
    }


def X_real_manager(v):
    """A fresh, unpatched SMBoolManager (the shared one answers to the concolic oracle)."""
    return imp("logic.smboolmanager").SMBoolManager(PLAYER, v.maxDiff)


COUNT_MAX = {"Missile": 66, "Super": 66, "PowerBomb": 66, "ETank": 14, "Reserve": 4}


def main():
    if len(sys.argv) not in (3, 4):
        sys.exit(__doc__)
    use_preset(*sys.argv[3:4])
    pkg_dir, out = Path(sys.argv[1]).resolve(), Path(sys.argv[2])
    t0 = time.time()
    doc, e = extract(pkg_dir, COUNT_MAX)
    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_text(json.dumps(S.canonical(doc), indent=1) + "\n", encoding="utf-8")   # stable order
    slow = sorted(e.stats.items(), key=lambda kv: -kv[1][1])[:8]
    print(f"{out}: {len(doc['regions'])} regions, {len(doc['locations'])} locations, "
          f"{len(doc['helpers'])} helper rules, {time.time() - t0:.0f}s; slowest: {slow}", file=sys.stderr)


if __name__ == "__main__":
    main()
