"""
Check extract_mzm.py against the unmodified MZM apworld.

Usage: python -I tools/logic/check_mzm.py <apworld package dir> [trials] [preset] [goal]

Loads the apworld twice: once through the extractor (symbolic trees) and once as is (real rule
lambdas), with the same options and trick list. Then, for random inventories and random answers
to "is location/exit X reachable", evaluates every location and exit rule both ways and reports
any disagreement. This tests the extraction (tree building and option folding), not region
reachability, which is the fill's job.
"""

from __future__ import annotations

import importlib
import random
import sys
import types
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import extract_mzm as X  # noqa: E402
import logic_eval  # noqa: E402


def evaluate(node, inv, reach):
    return logic_eval.evaluate(node, inv, reach)


class RealState:
    def __init__(self, inv, reach):
        self.inv, self.reach = inv, reach

    def has(self, name, player, count=1):
        return self.inv.get(name, 0) >= count

    def count(self, name, player):
        return self.inv.get(name, 0)

    def can_reach_location(self, name, player):
        return self.reach("loc", name)

    def can_reach_entrance(self, name, player):
        return self.reach("exit", name)


def load_reference(pkg_dir: Path):
    name = "mzmref"
    pkg = types.ModuleType(name)
    pkg.__path__ = [str(pkg_dir)]
    sys.modules[name] = pkg
    patcher = types.ModuleType(f"{name}.patcher")
    patcher.__path__ = [str(pkg_dir / "patcher")]
    sys.modules[f"{name}.patcher"] = patcher
    world = X.World()
    world.trick_allow_list = X.WORLD.trick_allow_list
    world.sequence_break_tricks = []
    rules = importlib.import_module(f"{name}.rules")
    regions = importlib.import_module(f"{name}.regions")
    locations = importlib.import_module(f"{name}.locations")
    regions.create_regions_and_connections(world)
    rules.set_location_rules(world, locations.full_location_table)
    return world


def main():
    pkg_dir = Path(sys.argv[1]).resolve()
    trials = int(sys.argv[2]) if len(sys.argv) > 2 else 3000
    X.use_options(*sys.argv[3:5])
    doc = X.extract(pkg_dir)
    ref = load_reference(pkg_dir)

    items = list(doc["items"]["pool"]) + doc["items"]["early"] + ["SEQUENCE BREAKS"]
    items += [e["event"] for e in doc["locations"].values() if "event" in e]
    pool = doc["items"]["pool"]
    rng = random.Random(1)

    checks = []  # (label, tree, real callable)
    for r in ref.multiworld.regions:
        sym_r = doc["regions"][r.name]
        for ex_ref, ex_sym in zip(r.exits, sym_r["exits"], strict=True):
            assert ex_ref["name"] == ex_sym["name"] and ex_ref["to"] == ex_sym["to"]
            checks.append((f"exit {ex_ref['name']}", ex_sym["rule"], ex_ref["rule"]))
        for loc in r.locations:
            checks.append((f"loc {loc.name}", doc["locations"][loc.name]["rule"], loc.rule))

    bad: dict[str, int] = {}
    for t in range(trials):
        density = rng.random()
        inv = {}
        for name in items:
            if rng.random() < density:
                top = pool.get(name, 1)
                inv[name] = rng.randint(1, top) if top > 1 else 1
        inv["SEQUENCE BREAKS"] = 0  # never held during generation
        for name in X.START_INVENTORY:
            inv[name] = 1
        salt = rng.random()
        reach = lambda kind, n, s=salt, d=density: random.Random(f"{kind}{n}{s}").random() < d  # noqa: E731
        state = RealState(inv, reach)
        for label, tree, real in checks:
            want = True if real is True else bool(real(state))
            got = evaluate(tree, inv, reach)
            if want != got:
                bad[label] = bad.get(label, 0) + 1

    print(f"{len(checks)} rules x {trials} trials: {len(bad)} mismatched", file=sys.stderr)
    for label, n in sorted(bad.items()):
        print(f"  {label}: {n}", file=sys.stderr)
    sys.exit(1 if bad else 0)


if __name__ == "__main__":
    main()
