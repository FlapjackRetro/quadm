"""
Check extract_sm.py against VARIA's unmodified rules.

Usage: python -I tools/logic/check_sm.py <sm package dir> [trials] [preset]

Extracts the logic, then builds a second, untouched SMBoolManager. For random inventories it
evaluates every transition, AccessFrom, Available and PostAvailable rule both ways: VARIA's own
function on the real manager (pass = bool and difficulty <= max difficulty, as the apworld's
evalSMBool does), and the extracted tree. Native boss leaves run VARIA's helper on the real
manager too, so they test the threshold encoding, not the boss math.
"""

from __future__ import annotations

import random
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import extract_sm as X  # noqa: E402
from logic_eval import evaluate  # noqa: E402


def make_evaluator(doc, real):
    """Tree evaluator whose boss leaves run VARIA's own helper on the real manager."""
    def native(name):
        r = getattr(real, name)()
        return r.difficulty if r.bool else None

    def ev(node, inv, memo):
        return evaluate(node, inv, None, doc["helpers"], native, memo)
    return ev


def main():
    pkg_dir = Path(sys.argv[1]).resolve()
    trials = int(sys.argv[2]) if len(sys.argv) > 2 else 300
    X.use_preset(*sys.argv[3:4])   # [preset] (DECISIONS.md #49)
    doc, e = X.extract(pkg_dir, X.COUNT_MAX)
    v = e.v
    real = X.imp("logic.smboolmanager").SMBoolManager(X.PLAYER, v.maxDiff)
    maxd = v.maxDiff
    ev = make_evaluator(doc, real)

    checks = []  # (label, tree, fn(smbm) -> SMBool)
    regions = doc["regions"]

    def exit_rule(src, name):
        for ex in regions[src]["exits"]:
            if ex["name"] == name:
                return ex["rule"]
        raise KeyError(name)

    ap_by_name = {ap.Name: ap for ap in v.Logic.accessPoints}
    for ap in v.Logic.accessPoints:
        if ap.Escape:
            continue
        for dest, fn in ap.intraTransitions.items():
            checks.append((f"{ap.Name}->{dest}", exit_rule(ap.Name, f"{ap.Name}->{dest}"), fn))
    for a, b in list(v.graph_utils.vanillaTransitions) + list(v.graph_utils.vanillaBossesTransitions):
        for src, dst in ((a, b), (b, a)):
            checks.append((f"{src}->{dst}", exit_rule(src, f"{src}->{dst}"), ap_by_name[src].traverse))
    for loc in v.Logic.locations:
        for ap_name, fn in loc.AccessFrom.items():
            checks.append((f"{ap_name}->{loc.Name}", exit_rule(ap_name, f"{ap_name}->{loc.Name}"), fn))
        fns = [loc.Available] + ([loc.PostAvailable] if loc.PostAvailable is not None else [])
        checks.append((f"loc {loc.Name}", doc["locations"][loc.Name]["rule"],
                       lambda sm, fns=fns: _all(sm, fns, maxd)))

    bools = ["Bomb", "Charge", "Ice", "HiJump", "SpeedBooster", "Wave", "Spazer", "SpringBall", "Varia",
             "Plasma", "Grapple", "Morph", "Gravity", "XRayScope", "SpaceJump", "ScrewAttack",
             "Kraid", "Phantoon", "Draygon", "Ridley", "MotherBrain", "SporeSpawn", "Crocomire",
             "Botwoon", "GoldenTorizo"]
    rng = random.Random(1)
    bad: dict[str, int] = {}
    stricter: dict[str, int] = {}  # tree says no where VARIA says yes (allowed for CONSERVATIVE rules)
    cache = v.Cache
    for _ in range(trials):
        density = rng.random()
        types_ = {b: 1 for b in bools if rng.random() < density}
        for c, top in X.COUNT_MAX.items():
            if rng.random() < density:
                types_[c] = rng.randint(1, top if rng.random() < 0.3 else min(top, 12))
        real.resetItems()
        cache.reset()
        for t, n in types_.items():
            for _ in range(n):
                real.addItem(t)
        inv = {e.name(t): n for t, n in types_.items()}
        memo: dict = {}
        for label, tree, fn in checks:
            r = fn(real)
            want = (r is True) or (hasattr(r, "bool") and bool(r.bool) and r.difficulty <= maxd)
            got = ev(tree, inv, memo)
            if want != got:
                if want and not got and label in CONSERVATIVE_RULES:
                    stricter[label] = stricter.get(label, 0) + 1
                else:
                    bad[label] = bad.get(label, 0) + 1

    print(f"{len(checks)} rules x {trials} trials: {len(bad)} mismatched, "
          f"{len(stricter)} stricter by design {stricter}", file=sys.stderr)
    for label, n in sorted(bad.items(), key=lambda kv: -kv[1])[:40]:
        print(f"  {label}: {n}", file=sys.stderr)
    sys.exit(1 if bad else 0)


# Rules that use a CONSERVATIVE_HELPERS helper (extract_sm.py) and may be stricter than VARIA.
CONSERVATIVE_RULES = {"loc Wave Beam"}


def _all(sm, fns, maxd):
    for fn in fns:
        r = fn(sm)
        if not (r.bool and r.difficulty <= maxd):
            return False
    return True


if __name__ == "__main__":
    main()
