"""
Check extract_fusion.py against the unmodified Fusion apworld.

Usage: python -I tools/logic/check_fusion.py <apworld package dir> [trials] [preset]

For every connection and location, builds upstream's own LogicObject (Logic.py, unchanged) with
the same options and compares its logic_rule against the extracted tree on random inventories.
Victory's extra rules are copied by hand in the extractor and guarded by a source check there.
"""

from __future__ import annotations

import random
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import extract_fusion as X  # noqa: E402
from logic_eval import evaluate  # noqa: E402


class RealState:
    def __init__(self, inv):
        self.inv = inv

    def has(self, name, player, count=1):
        return self.inv.get(name, 0) >= count

    def has_all(self, names, player):
        return all(self.inv.get(n, 0) >= 1 for n in names)


def main():
    pkg_dir = Path(sys.argv[1]).resolve()
    trials = int(sys.argv[2]) if len(sys.argv) > 2 else 3000
    X.use_preset(*sys.argv[3:4])   # DECISIONS.md #50
    doc = X.extract(pkg_dir)
    logic = sys.modules["worlds.metroidfusion.Logic"]
    regions = sys.modules["worlds.metroidfusion.data.locations"].fusion_regions
    opts = X.make_options(sys.modules["worlds.metroidfusion.MFOptions"])

    def upstream(requirements):
        lo = logic.LogicObject(1, opts)
        (lo.requirements, lo.energy_tanks, lo.missile_ammo, lo.power_bomb_ammo,
         lo.yaml_enabled) = logic.create_logic_rule_for_list(requirements, opts)
        return lo.logic_rule

    checks = []
    for r in regions:
        exits = {e["name"]: e for e in doc["regions"][r.name]["exits"]}
        for c in r.connections:
            name = (f"{r.name} Destination" if c.__class__.__name__ == "VariableConnection"
                    else f"{r.name} to {c.destination.name}")
            checks.append((f"exit {name}", exits[name]["rule"], upstream(c.requirements)))
        for loc in r.locations:
            checks.append((f"loc {loc.name}", doc["locations"][loc.name]["rule"], upstream(loc.requirements)))

    pool = doc["items"]["pool"]
    names = list(pool) + [e["event"] for e in doc["locations"].values() if "event" in e]
    rng = random.Random(1)
    bad: dict[str, int] = {}
    for _ in range(trials):
        density = rng.random()
        inv = {}
        for n in names:
            if rng.random() < density:
                top = pool.get(n, 1)
                inv[n] = rng.randint(1, top) if top > 1 else 1
        state = RealState(inv)
        for label, tree, real in checks:
            if bool(real(state)) != evaluate(tree, inv, None):
                bad[label] = bad.get(label, 0) + 1

    print(f"{len(checks)} rules x {trials} trials: {len(bad)} mismatched", file=sys.stderr)
    for label, n in sorted(bad.items()):
        print(f"  {label}: {n}", file=sys.stderr)
    sys.exit(1 if bad else 0)


if __name__ == "__main__":
    main()
