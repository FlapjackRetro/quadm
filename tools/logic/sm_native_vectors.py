"""
Reference results for Super Metroid's native boss leaves, from VARIA's own code.

Usage: python -I tools/logic/sm_native_vectors.py <sm package dir> <out.json> [cases] [preset]

Random inventories (weighted toward the items and counts the fights look at) and, for each,
every boss helper's result: its difficulty, or null when the fight fails. The C++ port
(src/varia_bosses.cpp) is tested against this file (tests/host_test.cpp).
"""

from __future__ import annotations

import json
import random
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import extract_sm as X  # noqa: E402

BOOLS = ["Charge", "Ice", "Wave", "Spazer", "Plasma", "Varia", "Gravity", "Morph", "ScrewAttack", "Grapple",
         "XRayScope", "SpeedBooster"]
COUNTS = {"Missile": 45, "Super": 30, "PowerBomb": 20, "ETank": 14, "Reserve": 4}


def main():
    pkg_dir, out = Path(sys.argv[1]).resolve(), Path(sys.argv[2])
    n = int(sys.argv[3]) if len(sys.argv) > 3 else 600
    X.use_preset(*sys.argv[4:5])   # each preset has its own boss settings (DECISIONS.md #49)
    v = X.setup(pkg_dir)
    sm = X.X_real_manager(v)
    helpers = sorted(X.NATIVE_HELPERS)
    rng = random.Random(20261115)
    cases = []
    for i in range(n):
        density = rng.random()
        inv = {t: 1 for t in BOOLS if rng.random() < density}
        for t, top in COUNTS.items():
            if rng.random() < max(density, 0.3):
                inv[t] = rng.randint(0, top if rng.random() < 0.2 else min(top, 6))
        sm.resetItems()
        v.Cache.reset()
        for t, c in inv.items():
            for _ in range(c):
                sm.addItem(t)
        results = {}
        for h in helpers:
            r = getattr(sm, h)()
            results[h] = r.difficulty if r.bool else None
        cases.append({"inv": {v.items[t].Name: c for t, c in sorted(inv.items()) if c},
                      "results": results})
    out.write_text(json.dumps({"source": "VARIA via the SM apworld", "cases": cases}, indent=0) + "\n",
                   encoding="utf-8")
    passed = sum(1 for c in cases for r in c["results"].values() if r is not None)
    print(f"{out}: {len(cases)} inventories, {passed} passing fights", file=sys.stderr)


if __name__ == "__main__":
    main()
