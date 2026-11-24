"""
Reachability sweep over a QuadM logic file: a reference for the C++ fill, and a sanity check.

Usage: python -I tools/logic/sweep.py data/logic/<game>.json [sm package dir]

Super Metroid's file has native boss leaves; pass the SM apworld package dir so VARIA's own
boss code can answer them.

Reports how many locations are reachable from the start with the starting inventory (where
`early` items can go), and checks that with the whole pool every location and the goal are
reachable.
"""

from __future__ import annotations

import json
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from logic_eval import evaluate  # noqa: E402


NATIVE = None  # (name, inventory) -> difficulty or None; set up by main() for Super Metroid


def sweep(doc, inventory: dict[str, int]):
    """Collect events as they become reachable; return (regions, locations, inventory)."""
    inv = dict(inventory)
    for name in doc["start"]["inventory"]:
        inv[name] = inv.get(name, 0) + 1
    regions, exits, locs = {doc["start"]["region"]}, set(), set()

    def reach(kind, name):
        return name in {"loc": locs, "exit": exits, "region": regions}[kind]

    helpers = doc.get("helpers", {})
    changed = True
    while changed:
        changed = False
        memo = {}
        native = (lambda n: NATIVE(n, inv)) if NATIVE else None
        for rname in list(regions):
            for ex in doc["regions"][rname]["exits"]:
                if ex["name"] in exits and ex["to"] in regions:
                    continue
                if evaluate(ex["rule"], inv, reach, helpers, native, memo):
                    if ex["name"] is not None and ex["name"] not in exits:
                        exits.add(ex["name"])
                        changed = True
                    if ex["to"] not in regions:
                        regions.add(ex["to"])
                        changed = True
        for lname, loc in doc["locations"].items():
            if lname in locs or loc["region"] not in regions:
                continue
            if evaluate(loc["rule"], inv, reach, helpers, native, memo):
                locs.add(lname)
                changed = True
                fixed = loc.get("event") or loc.get("locked")  # fixed placements are collected on reach
                if fixed:
                    inv[fixed] = inv.get(fixed, 0) + 1
                    memo = {}
    return regions, locs, inv


def varia_native(pkg_dir, preset="regular"):
    import extract_sm as X
    X.use_preset(preset)   # the logic file's own VARIA preset (DECISIONS.md #49)
    v = X.setup(Path(pkg_dir).resolve())
    sm = v.sm
    by_name = {item.Name: t for t, item in v.items.items()}
    last = {}

    def native(name, inv):
        key = tuple(sorted(inv.items()))
        if last.get("key") != key:
            sm.resetItems()
            v.Cache.reset()
            for item, n in inv.items():
                for _ in range(n):
                    sm.addItem(by_name.get(item, item))
            last["key"] = key
        r = getattr(sm, name)()
        return r.difficulty if r.bool else None
    return native


def main():
    global NATIVE
    doc = json.loads(Path(sys.argv[1]).read_text(encoding="utf-8"))
    if len(sys.argv) > 2:
        NATIVE = varia_native(sys.argv[2], doc.get("preset", {}).get("logic", "regular"))
    items = [n for n, loc in doc["locations"].items() if loc["id"] is not None]

    _, start_locs, _ = sweep(doc, {})
    sphere1 = sorted(n for n in start_locs if doc["locations"][n]["id"] is not None)

    full = dict(doc["items"]["pool"])
    rf = doc["items"].get("random_fill")
    if rf:  # every ammo type could get the whole random fill
        for n in rf["weights"]:
            full[n] = full.get(n, 0) + rf["count"]
    for n in doc["items"].get("early", []) + doc["items"].get("early_one_of", []):
        full[n] = full.get(n, 0) + (0 if n in full else 1)
    regions, locs, inv = sweep(doc, full)
    missing = sorted(set(items) - locs)
    unreached = sorted(set(doc["regions"]) - regions)
    goal = inv.get(doc["goal"]["item"], 0) > 0

    print(f"{doc['game']}: {len(sphere1)} locations in sphere 1; with everything: "
          f"{len(locs & set(items))}/{len(items)} locations, goal {'reached' if goal else 'NOT reached'}")
    for n in missing:
        print(f"  unreachable location: {n}")
    for n in unreached:
        print(f"  unreachable region: {n}")
    sys.exit(0 if goal and not missing else 1)


if __name__ == "__main__":
    main()
