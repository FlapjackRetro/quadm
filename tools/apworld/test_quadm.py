#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Tests for quadm.apworld (DECISIONS.md #60).

    python tools/apworld/test_quadm.py [--ap deps/ap-ref] [--seeds 3]

1. The Python port of Super Metroid's boss math against VARIA's own results
   (data/logic/m3*_native_vectors.json), as the C++ port is tested.
2. The apworld's compiled rules against the reference sweep (tools/logic/sweep.py) on random
   inventories, for every preset (tools/apworld/equivalence.py).
3. Generation through Archipelago's own Generate.py (the pinned 0.6.8 source, a full clone at
   --ap) for each mode and option, solo and with other players. Archipelago's packages that
   generation never really uses (schema, pathspec, bsdiff4) are replaced by stand-ins from
   tools/apworld/harness when they aren't installed.
4. Each solo seed's .apquadm checked with QuadM's own reference sweep (tools/logic/sweep.py,
   independent of the apworld's rule code): every location and every game's goal reachable,
   the pool as the logic files say, Zero Mission's Morph Ball where the option puts it, and
   shared majors placed once; and the seed in slot_data (which the hub downloads) the same.
"""

from __future__ import annotations

import argparse
import glob
import importlib.util
import json
import os
import pathlib
import shutil
import subprocess
import sys
import tempfile
import zipfile
from collections import Counter

ROOT = pathlib.Path(__file__).resolve().parents[2]
LOGIC = ROOT / "data" / "logic"
sys.path.insert(0, str(ROOT / "tools" / "logic"))
import sweep as SW  # noqa: E402
_spec = importlib.util.spec_from_file_location("quadm_varia_bosses", ROOT / "apworld" / "quadm" / "varia_bosses.py")
_varia = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(_varia)
Bosses = _varia.Bosses

TAGS = ("m1", "m2", "m3", "m4")
TITLES = {"m1": "Zero Mission", "m2": "AM2R", "m3": "Super Metroid", "m4": "Fusion"}
failures = 0


def fail(msg: str) -> None:
    global failures
    failures += 1
    print("FAIL " + msg)


# --- 1. boss math

def test_bosses() -> None:
    for vf in sorted(LOGIC.glob("m3*_native_vectors.json")):
        base = vf.name[: -len("_native_vectors.json")]
        bosses = Bosses(json.loads((LOGIC / (base + ".json")).read_text())["native"])
        checked = bad = 0
        for case in json.loads(vf.read_text())["cases"]:
            inv = case["inv"]
            for helper, want in case["results"].items():
                got = bosses.run(helper, lambda n: inv.get(n, 0))
                same = got is None if want is None else got is not None and abs(got - want) < 1e-9
                if not same:
                    bad += 1
                    if bad <= 3:
                        print(f"  {base} {helper}: want {want} got {got} ({inv})")
                checked += 1
        if bad or checked < 1000:
            fail(f"boss math {base}: {bad} of {checked} differ from VARIA")
    print("boss math: matches VARIA")


# --- 2. generation

CORE = ["BaseClasses.py", "Fill.py", "Generate.py", "Main.py", "Options.py", "Utils.py", "NetUtils.py",
        "settings.py", "Patch.py", "entrance_rando.py", "worlds/__init__.py", "worlds/AutoWorld.py",
        "worlds/Files.py", "worlds/LauncherComponents.py", "worlds/generic", "worlds/checksfinder",
        "rule_builder"]


def needed_packages(ap: pathlib.Path) -> list[tuple[str, str]]:
    """The packages generation really imports (the rest have stand-ins), as (module, pip pin) with
    the versions Archipelago's requirements.txt pins."""
    pins = {}
    for line in (ap / "requirements.txt").read_text().splitlines():
        line = line.split("#")[0].strip()
        if "==" in line:
            name = line.split("==")[0].strip().lower()
            pins[name] = line.split()[0]
    return [("yaml", pins.get("pyyaml", "PyYAML")), ("typing_extensions", pins.get("typing_extensions", "typing_extensions"))]


def make_harness(ap: pathlib.Path, root: pathlib.Path) -> dict:
    """A minimal Archipelago tree in `root`: the core files, ChecksFinder (a second game for
    multiworld seeds), QuadM from this checkout, and a ModuleUpdate that doesn't pip-install."""
    for rel in CORE:
        src, dst = ap / rel, root / rel
        dst.parent.mkdir(parents=True, exist_ok=True)
        if src.is_dir():
            shutil.copytree(src, dst)
        else:
            shutil.copyfile(src, dst)
    (root / "ModuleUpdate.py").write_text("def update(*a, **k):\n    pass\n")
    subprocess.run([sys.executable, str(ROOT / "tools" / "apworld" / "build.py"), "--dir", str(root / "worlds")],
                   check=True, stdout=subprocess.DEVNULL)
    stubs = root / "_stubs"
    stubs.mkdir()
    for mod in ("schema", "pathspec", "bsdiff4"):
        if importlib.util.find_spec(mod) is None:
            shutil.copyfile(ROOT / "tools" / "apworld" / "harness" / f"{mod}.py", stubs / f"{mod}.py")
    env = dict(os.environ)
    env["PYTHONPATH"] = str(stubs) + os.pathsep + env.get("PYTHONPATH", "")
    return env


def generate(root: pathlib.Path, env: dict, players: list[dict], seed: int, name: str) -> pathlib.Path:
    """Generates; returns the output folder (the archive unzipped)."""
    work = root / "runs" / name
    pdir, out = work / "players", work / "out"
    pdir.mkdir(parents=True)
    out.mkdir()
    for i, p in enumerate(players):
        (pdir / f"p{i}.yaml").write_text(json.dumps(p))   # JSON is YAML
    r = subprocess.run([sys.executable, "Generate.py", "--player_files_path", str(pdir), "--outputpath", str(out),
                        "--seed", str(seed)], cwd=root, env=env, capture_output=True, text=True, timeout=900)
    if r.returncode != 0:
        fail(f"{name}: generation failed\n{r.stdout[-3000:]}\n{r.stderr[-3000:]}")
        return out
    for z in out.glob("*.zip"):
        with zipfile.ZipFile(z) as zf:
            zf.extractall(out)
    return out


def slot_data(root: pathlib.Path, env: dict, out: pathlib.Path) -> dict:
    """Every slot's slot_data from the run's .archipelago file (what the server sends on connect)."""
    files = list(out.glob("*.archipelago"))
    if len(files) != 1:
        fail(f"{out}: {len(files)} .archipelago files")
        return {}
    code = ("import json, sys, zlib, Utils\n"
            "raw = open(sys.argv[1], 'rb').read()\n"
            "data = Utils.restricted_loads(zlib.decompress(raw[1:]))\n"
            "print(json.dumps({str(k): v for k, v in data['slot_data'].items()}))\n")
    r = subprocess.run([sys.executable, "-c", code, str(files[0])], cwd=root, env=env, capture_output=True, text=True)
    if r.returncode != 0:
        fail(f"reading {files[0].name}: {r.stderr[-2000:]}")
        return {}
    return {int(k): v for k, v in json.loads(r.stdout.splitlines()[-1]).items()}


def check_slot_data(name: str, root: pathlib.Path, env: dict, out: pathlib.Path) -> None:
    """The seed the hub downloads (slot_data) is the .apquadm's seed (DECISIONS.md #61)."""
    data = slot_data(root, env, out)
    for f in sorted(out.glob("*.apquadm")):
        seed = read_seed(f)
        sd = data.get(seed["archipelago"]["player"], {})
        if sd.get("seed") != seed or sd.get("seed_format") != seed["format"]:
            fail(f"{name}: slot_data's seed differs from {f.name}")


def read_seed(path: pathlib.Path) -> dict:
    with zipfile.ZipFile(path) as z:
        manifest = json.loads(z.read("archipelago.json"))
        seed = json.loads(z.read("seed.json"))
    if manifest.get("game") != "QuadM" or manifest.get("patch_file_ending") != ".apquadm":
        fail(f"{path.name}: manifest {manifest}")
    return seed


# --- 3. checking a solo seed with the reference sweep

def check_seed(name: str, seed: dict, options: dict) -> None:
    games = [t for t in TAGS if seed["games"][t].get("randomized")]
    docs = {t: json.loads((LOGIC / seed["games"][t]["logic"]["file"]).read_text()) for t in games}
    shared = seed.get("shared_majors", {})
    placements = {t: seed["games"][t]["placements"] for t in games}

    for t in games:   # every item location placed
        item_locs = {n for n, l in docs[t]["locations"].items() if l.get("id") is not None}
        if set(placements[t]) != item_locs:
            fail(f"{name}: {t} placements don't cover its item locations")

    # pool: every QuadM item placed as often as the logic files say
    placed = Counter()
    for t in games:
        for p in placements[t].values():
            if p["game"] == "ap":
                fail(f"{name}: another player's item in a solo seed")
            elif "shared" in p:
                placed[("shared", p["shared"])] += 1
            else:
                placed[(p["game"], p["item"])] += 1
    dropped = Counter()
    for members in shared.values():
        for t in [t for t in TAGS if t in members][1:]:
            dropped[(t, members[t])] += 1
    for t in games:
        it = docs[t]["items"]
        want = Counter({(t, i): n for i, n in it["pool"].items()})
        for i in it.get("early") or []:
            want[(t, i)] += 1
        for l in docs[t]["locations"].values():
            if l.get("locked"):
                want[(t, l["locked"])] += 1
        rf = it.get("random_fill")
        for key, n in want.items():
            item = key[1]
            group = next((g for g, m in shared.items() if m.get(t) == item), None)
            expect = n - dropped[key] if group is None else 0
            if group is not None and [x for x in TAGS if x in shared[group]][0] == t:
                expect = 0
                if placed[("shared", group)] != 1:
                    fail(f"{name}: shared {group} placed {placed[('shared', group)]} times")
            got = placed[key]
            if rf and item in rf["weights"]:
                if got < expect:
                    fail(f"{name}: {t} {item}: {got}, at least {expect} expected")
            elif item not in (it.get("early_one_of") or []) and got != expect and not (
                    seed.get("freed_checks") == "ammo" and item in seed_ammo(t)):
                fail(f"{name}: {t} {item} placed {got} times, {expect} expected")
    nothing = sum(1 for t in games for p in placements[t].values() if p["game"] == "none")
    freed = sum(dropped.values())
    if seed.get("freed_checks", "empty") == "empty" and nothing != freed:
        fail(f"{name}: {nothing} empty checks for {freed} dropped copies")
    if seed.get("freed_checks") == "ammo" and nothing != 0:
        fail(f"{name}: empty checks with freed_checks ammo")

    # Zero Mission's Morph Ball in its own sphere 1 when the option says so
    if "m1" in games and seed["early_items"] == "own_game_m1":
        _, start_locs, _ = SW.sweep(docs["m1"], {})
        morph = [n for n, p in placements["m1"].items()
                 if (p["game"] == "m1" and p["item"] == "Morph Ball") or
                 (p.get("shared") and shared[p["shared"]].get("m1") == "Morph Ball")]
        if not morph or morph[0] not in start_locs:
            fail(f"{name}: Zero Mission's Morph Ball not in its own sphere 1 ({morph})")

    # the playthrough: sweep every game, collect what its newly reached checks hold, repeat
    inv = {t: Counter() for t in games}
    checked = {t: set() for t in games}
    goals = {}
    natives = {t: Bosses(docs[t]["native"]) for t in games if docs[t].get("native")}
    spheres = 0
    while True:
        new = []
        for t in games:
            SW.NATIVE = (lambda n, i, b=natives[t]: b.run(n, lambda x: i.get(x, 0))) if t in natives else None
            _, locs, held = SW.sweep(docs[t], dict(inv[t]))
            goals[t] = held.get(docs[t]["goal"]["item"], 0) > 0
            for loc in locs:
                if docs[t]["locations"][loc].get("id") is not None and loc not in checked[t]:
                    new.append((t, loc))
        if not new:
            break
        spheres += 1
        for t, loc in new:
            checked[t].add(loc)
            if docs[t]["locations"][loc].get("locked"):
                continue   # the sweep collects locked items itself
            p = placements[t][loc]
            if "shared" in p:
                for mt, m in shared[p["shared"]].items():
                    inv[mt][m] += 1
            elif p["game"] in inv:
                inv[p["game"]][p["item"]] += 1
    for t in games:
        missing = len(placements[t]) - len(checked[t])
        if missing:
            fail(f"{name}: {t}: {missing} locations never reached")
        if not goals[t]:
            fail(f"{name}: {t}: goal not reached")
    print(f"  {name}: {sum(len(c) for c in checked.values())} locations in {spheres} rounds, all goals reached")


def seed_ammo(tag: str) -> set:
    return set(json.loads((LOGIC / "shared_majors.json").read_text())["ammo"].get(tag, {}))


# --- the runs

def quadm(name: str, **options) -> dict:
    return {"name": name, "game": "QuadM", "QuadM": options}


SOLO = [
    ("multi-defaults", {}),
    ("multi-easy-anywhere", {"zero_mission_logic": "easy", "super_metroid_logic": "newbie", "fusion_logic": "easy",
                             "am2r_logic": "hard", "morph_ball_placement": "any_games_sphere_1"}),
    ("multi-hard-bosses", {"zero_mission_logic": "hard", "zero_mission_bosses": "true",
                           "super_metroid_logic": "master", "fusion_logic": "hard"}),
    ("multi-m3m4", {"games": ["Super Metroid", "Fusion"]}),
    ("shared-defaults", {"mode": "shared_majors"}),
    ("shared-ammo", {"mode": "shared_majors", "freed_checks": "ammo"}),
    ("shared-m2m3", {"mode": "shared_majors", "games": ["AM2R", "Super Metroid"]}),
    ("shared-m1m4-anywhere", {"mode": "shared_majors", "games": ["Zero Mission", "Fusion"],
                              "morph_ball_placement": "any_games_sphere_1"}),
]


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--ap", default=str(ROOT / "deps" / "ap-ref"), help="Archipelago 0.6.8 source (a full clone)")
    ap.add_argument("--seeds", type=int, default=2, help="seeds per solo configuration")
    ap.add_argument("--inventories", type=int, default=200, help="random inventories per preset (rules check)")
    ap.add_argument("--keep", action="store_true", help="keep the harness folder")
    args = ap.parse_args()

    test_bosses()
    apdir = pathlib.Path(args.ap)
    if not (apdir / "Generate.py").exists():
        print(f"no Archipelago source at {apdir}: generation not tested")
        return 1 if failures else 0
    missing = [pin for mod, pin in needed_packages(apdir) if importlib.util.find_spec(mod) is None]
    if missing:
        print("Archipelago needs these Python packages for generation (versions from its requirements.txt):")
        print(f"    {sys.executable} -m pip install " + " ".join(missing))
        print("FAILED: generation not tested")
        return 1
    root = pathlib.Path(tempfile.mkdtemp(prefix="quadm-ap-"))
    try:
        env = make_harness(apdir, root)
        print(f"rules against the reference sweep, {args.inventories} random inventories per preset:")
        r = subprocess.run([sys.executable, str(ROOT / "tools" / "apworld" / "equivalence.py"), str(ROOT),
                            str(args.inventories)], cwd=root, env=env, capture_output=True, text=True, timeout=3600)
        print("\n".join(l for l in r.stdout.splitlines() if l.startswith("  ")))
        if r.returncode != 0:
            fail("the apworld's rules and the reference sweep disagree" + ("" if r.stdout else "\n" + r.stderr[-3000:]))
        print("solo seeds, checked with the reference sweep:")
        for name, options in SOLO:
            for s in range(args.seeds):
                out = generate(root, env, [quadm("Samus", **options)], 1000 + s, f"{name}-{s}")
                files = sorted(out.glob("*.apquadm"))
                if len(files) != 1:
                    fail(f"{name}-{s}: {len(files)} .apquadm files")
                    continue
                check_seed(f"{name}-{s}", read_seed(files[0]), options)
                if s == 0:
                    check_slot_data(f"{name}-{s}", root, env, out)
        print("multiworlds (Archipelago's own playthrough):")
        multi = [
            ("with-checksfinder", [quadm("Samus"), {"name": "Other", "game": "ChecksFinder", "ChecksFinder": {}}]),
            ("two-quadm", [quadm("Samus"), quadm("Adam", mode="shared_majors", games=["Zero Mission", "AM2R"])]),
        ]
        for name, players in multi:
            out = generate(root, env, players, 7, name)
            files = sorted(out.glob("*.apquadm"))
            if len(files) != sum(1 for p in players if p["game"] == "QuadM"):
                fail(f"{name}: {len(files)} .apquadm files")
                continue
            foreign = 0
            for f in files:
                seed = read_seed(f)
                for g in seed["games"].values():
                    for p in g.get("placements", {}).values():
                        if p["game"] == "ap":
                            foreign += 1
                            if not p.get("player") or not p.get("item"):
                                fail(f"{name}: foreign item without player or name: {p}")
            if not foreign:
                fail(f"{name}: no other player's items in QuadM")
            check_slot_data(name, root, env, out)
            if not list(out.glob("*_Spoiler.txt")):
                fail(f"{name}: no spoiler (playthrough)")
            print(f"  {name}: {len(files)} QuadM slot(s), {foreign} other players' items in QuadM")
    finally:
        if args.keep:
            print(f"harness kept at {root}")
        else:
            shutil.rmtree(root, ignore_errors=True)
    print("FAILED" if failures else "all apworld tests passed")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
