#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Export a vanilla-map Super Metroid playtest preset from a MapRandomizer checkout."""

import argparse
import json
from pathlib import Path


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--maprando", type=Path, default=Path(__file__).resolve().parents[3] / "MapRandomizer",
                        help="MapRandomizer checkout (defaults to the sibling of quadm-randomizer)")
    parser.add_argument("--skill", default="Basic", help="upstream skill preset, e.g. Basic or Very Hard")
    parser.add_argument("--progression", default="Normal", help="upstream progression preset, e.g. Normal or Technical")
    parser.add_argument("--out", type=Path, required=True, help="destination for the full settings JSON")
    args = parser.parse_args()
    presets = args.maprando / "rust/data/presets"

    def load(group, name):
        files = {p.stem: p for p in (presets / group).glob("*.json")}
        if name not in files:
            parser.error(f"No {name!r} preset in {presets / group}. Available: {', '.join(sorted(files)) or 'none'}")
        return json.loads(files[name].read_text(encoding="utf-8"))

    settings = load("full-settings", "Default")
    settings["skill_assumption_settings"] = load("skill-assumptions", args.skill)
    settings["item_progression_settings"] = load("item-progression", args.progression)
    settings["map_settings"].update(preset="Vanilla", source="vanilla", area_assignment=None)
    settings["name"] = f"QuadM Vanilla Map - {args.skill} - {args.progression}"

    args.out.parent.mkdir(parents=True, exist_ok=True)
    args.out.write_text(json.dumps(settings, indent=2) + "\n", encoding="utf-8")
    print(f"Wrote {args.out} (MapRandomizer settings v{settings['version']})")


if __name__ == "__main__":
    main()
