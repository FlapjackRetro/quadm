"""
Check a seed file against the logic files with the Python reference sweep.

Usage: python -I tools/logic/check_seed.py <seed.json> [logic dir] [sm package dir]

For each game: every pool item placed exactly as the logic file's pool says (random fills
summed), early items in sphere 1, filler only in excluded locations, and a playthrough that
reaches the goal and every location.
"""

from __future__ import annotations

import json
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import sweep as SW  # noqa: E402


def main():
    seed = json.loads(Path(sys.argv[1]).read_text(encoding="utf-8"))
    logic_dir = Path(sys.argv[2] if len(sys.argv) > 2 else "data/logic")
    if len(sys.argv) > 3:
        SW.NATIVE = SW.varia_native(sys.argv[3])
    ok = True
    for tag, game in seed["games"].items():
        doc = json.loads((logic_dir / game["logic"]["file"]).read_text(encoding="utf-8"))
        placed = {loc: p["item"] for loc, p in game["placements"].items()}
        locs = doc["locations"]
        problems = []
        item_locs = [n for n, l in locs.items() if l["id"] is not None]
        if sorted(placed) != sorted(item_locs):
            problems.append("placements do not cover exactly the item locations")
        counts = {}
        for loc, item in placed.items():
            if "locked" in locs[loc]:
                if item != locs[loc]["locked"]:
                    problems.append(f"locked {loc} holds {item}")
                continue
            counts[item] = counts.get(item, 0) + 1
        expect = dict(doc["items"]["pool"])
        for n in doc["items"].get("early", []):
            expect[n] = expect.get(n, 0) + 1
        rf = doc["items"].get("random_fill")
        rf_total = sum(counts.get(n, 0) - expect.get(n, 0) for n in (rf or {}).get("weights", {}))
        if rf:
            for n in rf["weights"]:
                expect.pop(n, None)
            counts_rf = {n: counts.pop(n, 0) for n in rf["weights"]}
            base = {n: doc["items"]["pool"].get(n, 0) for n in rf["weights"]}
            if any(counts_rf[n] < base[n] for n in base) or rf_total != rf["count"]:
                problems.append(f"random fill counts off: {counts_rf}")
        if counts != expect:
            diff = {k: (counts.get(k, 0), expect.get(k, 0)) for k in set(counts) | set(expect)
                    if counts.get(k, 0) != expect.get(k, 0)}
            problems.append(f"item counts differ (placed, expected): {diff}")
        prog = progression(doc)
        for loc, item in placed.items():
            if locs[loc].get("excluded") and item in prog:
                problems.append(f"progression {item} in excluded {loc}")

        # playthrough
        regions, reached, inv = playthrough(doc, placed)
        if inv.get(doc["goal"]["item"], 0) <= 0:
            problems.append("goal not reached")
        missing = set(item_locs) - reached
        if missing:
            problems.append(f"{len(missing)} locations unreachable, e.g. {sorted(missing)[:3]}")
        print(f"{tag}: {'OK' if not problems else 'FAIL'}" + "".join(f"\n  {p}" for p in problems))
        ok = ok and not problems
    sys.exit(0 if ok else 1)


def progression(doc):
    names = set()

    def walk(n):
        if isinstance(n, dict):
            if "item" in n:
                names.add(n["item"])
            for k in ("and", "or"):
                for m in n.get(k, []):
                    walk(m)
            names.update(n.get("sum", {}))
    for r in doc["regions"].values():
        for e in r["exits"]:
            walk(e["rule"])
    for l in doc["locations"].values():
        walk(l["rule"])
    for h in doc.get("helpers", {}).values():
        walk(h)
    names.add(doc["goal"]["item"])
    return names


def playthrough(doc, placed):
    """sweep.sweep, but items at reached locations are collected as the seed placed them."""
    view = json.loads(json.dumps(doc))
    for loc, item in placed.items():
        if "locked" not in view["locations"][loc]:
            view["locations"][loc]["locked"] = item
    return SW.sweep(view, {})


if __name__ == "__main__":
    main()
