#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Builds quadm.apworld (DECISIONS.md #60): the world's code from apworld/quadm, QuadM's logic
files from data/logic (the same ones the offline fill reads; not the test vectors) and the
manifest Archipelago 0.6.4+ reads.

    tools/apworld/build.py [--out build/quadm.apworld] [--dir DIR]

--dir writes the world unzipped into DIR/quadm instead (for an Archipelago checkout's worlds/).
"""

import argparse
import json
import pathlib
import shutil
import sys
import zipfile

ROOT = pathlib.Path(__file__).resolve().parents[2]
WORLD_VERSION = "0.4.0"        # the apworld's own version, kept equal to QuadM's (CMakeLists.txt); bump on any change
MINIMUM_AP_VERSION = "0.6.8"   # the Archipelago it is built and tested against (deps.lock)


def files():
    """(path inside the world folder, source path) for everything the world needs."""
    src = ROOT / "apworld" / "quadm"
    for p in sorted(src.rglob("*")):
        if p.is_file() and "__pycache__" not in p.parts and p.suffix != ".pyc":
            yield p.relative_to(src).as_posix(), p
    logic = ROOT / "data" / "logic"
    for p in sorted(logic.glob("*.json")):
        if not p.name.endswith("_native_vectors.json"):
            yield "data/logic/" + p.name, p


def manifest():
    return {"game": "QuadM", "world_version": WORLD_VERSION, "minimum_ap_version": MINIMUM_AP_VERSION,
            "authors": ["FlapjackRetro"], "compatible_version": 7, "version": 7}


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--out", default=str(ROOT / "build" / "quadm.apworld"))
    ap.add_argument("--dir", help="write the world unzipped into DIR/quadm")
    args = ap.parse_args()
    if args.dir:
        dest = pathlib.Path(args.dir) / "quadm"
        shutil.rmtree(dest, ignore_errors=True)
        for rel, p in files():
            (dest / rel).parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(p, dest / rel)
        (dest / "archipelago.json").write_text(json.dumps(manifest(), indent=2) + "\n")
        print(f"wrote {dest}")
        return 0
    out = pathlib.Path(args.out)
    out.parent.mkdir(parents=True, exist_ok=True)
    with zipfile.ZipFile(out, "w", zipfile.ZIP_DEFLATED, compresslevel=9) as z:
        for rel, p in files():
            z.write(p, "quadm/" + rel)
        z.writestr("quadm/archipelago.json", json.dumps(manifest(), indent=2) + "\n")
    print(f"wrote {out}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
