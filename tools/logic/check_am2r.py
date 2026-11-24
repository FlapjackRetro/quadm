"""
Check extract_am2r.py against the unmodified AM2R apworld rules.

Usage: python -I tools/logic/check_am2r.py <apworld package dir> [trials] [preset]

Runs every region connection and location rule as the apworld wrote it (real lambdas, a plain
inventory state) next to the extracted tree, on random inventories and random region
reachability. QuadM's two Metroid-count additions (extract_am2r.py) are checked separately: the
tree must equal the upstream rule plus the count. A preset's additions (PRESET_ADDITIONS,
DECISIONS.md #57) likewise: the tree must equal the upstream rule AND the addition; a replaced
rule (PRESET_REPLACEMENTS) must equal the replacement.
"""

from __future__ import annotations

import random
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import extract_am2r as X  # noqa: E402
from logic_eval import evaluate  # noqa: E402


class RealState:
    def __init__(self, inv, reach):
        self.inv, self.reach = inv, reach

    def has(self, name, player, count=1):
        return self.inv.get(name, 0) >= count

    def has_any(self, names, player):
        return any(self.inv.get(n, 0) >= 1 for n in names)

    def has_all(self, names, player):
        return all(self.inv.get(n, 0) >= 1 for n in names)

    def can_reach(self, name, kind="Region", player=None):
        return self.reach("region", name)


def main():
    pkg_dir = Path(sys.argv[1]).resolve()
    trials = int(sys.argv[2]) if len(sys.argv) > 2 else 5000
    preset = sys.argv[3] if len(sys.argv) > 3 else "hard"
    doc = X.apply_preset(X.extract(pkg_dir), preset)
    added = X.PRESET_ADDITIONS[preset]
    replaced = X.PRESET_REPLACEMENTS[preset]
    required = doc["source"]["options"]["MetroidsRequired"]
    mw = X.MultiWorld()
    X.imp("regions").create_regions_and_locations(mw, 1)

    checks = []  # (label, tree, real rule, needs metroid count, the preset's addition or None)
    for r in mw.regions:
        exits = {e["name"]: e["rule"] for e in doc["regions"][r.name]["exits"]}
        for target, rule in r.exits:
            checks.append((f"exit {r.name} -> {target}", exits[f"{r.name} -> {target}"], rule,
                           (r.name, target) == X.METROID_GATE, None))
        for loc in r.locations:
            checks.append((f"loc {loc.name}", doc["locations"][loc.name]["rule"], loc.access_rule,
                           loc.name == X.GOAL_LOCATION, added.get(loc.name)))

    names = list(doc["items"]["pool"])
    rng = random.Random(1)
    bad: dict[str, int] = {}
    for _ in range(trials):
        density = rng.random()
        inv = {}
        for n in names:
            if rng.random() < density:
                top = doc["items"]["pool"][n]
                inv[n] = rng.randint(1, top) if top > 1 else 1
        salt = rng.random()
        reach = lambda kind, n, s=salt, d=density: random.Random(f"{kind}{n}{s}").random() < d  # noqa: E731
        state = RealState(inv, reach)
        for label, tree, real, gated, extra in checks:
            want = True if real is None else bool(real(state))
            if label.startswith("loc ") and label[4:] in replaced:
                want = evaluate(replaced[label[4:]], inv, reach)
            if gated:
                want = want and inv.get("Metroid", 0) >= required
            if extra is not None:
                want = want and evaluate(extra, inv, reach)
            if want != evaluate(tree, inv, reach):
                bad[label] = bad.get(label, 0) + 1

    print(f"{len(checks)} rules x {trials} trials: {len(bad)} mismatched", file=sys.stderr)
    for label, n in sorted(bad.items()):
        print(f"  {label}: {n}", file=sys.stderr)
    sys.exit(1 if bad else 0)


if __name__ == "__main__":
    main()
