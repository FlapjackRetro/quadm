"""Check a generated QuadM seed and its patched Super Metroid ROM.

Usage: python tools/maprando/tests/layout.py SEED.json PATCHED.sfc
"""
import json
from pathlib import Path
import sys


def check(seed_path, rom_path):
    root = Path(__file__).resolve().parents[3]
    game = json.loads(seed_path.read_bytes())["games"]["m3"]
    backend = game["maprando"]
    layout = backend["settings"]["map_settings"]["preset"]
    placements = set(game["placements"])
    locations = backend["logic"]["locations"]
    assert "Mother Brain" in locations
    assert placements == set(locations) - {"Mother Brain"}
    if layout == "Small":
        assert 0 < len(placements) < 100
    else:
        assert len(placements) == 100

    rom = rom_path.read_bytes()
    table = json.loads((root / "data/patch/maprando-locations.json").read_bytes())
    assert placements <= {row["name"] for row in table.values()}
    for address, row in table.items():
        name = row["name"]
        if name in placements:
            assert rom[int(address) + 4] == row["id"] == locations[name]["id"], name

    # The older offline pools store provisional area indices. Check the final map.
    geometry = json.loads((root.parent / "MapRandomizer/room_geometry.json").read_bytes())
    areas = backend["plan"]["map"]["area"]
    by_id = {room["room_id"]: area for room, area in zip(geometry, areas, strict=True)}
    labels = ["Crateria", "Brinstar", "Norfair", "Wrecked Ship", "Maridia", "Tourian"]
    for row in table.values():
        if row["name"] in placements:
            expected = labels[by_id[row["maprando_room_id"]]]
            assert locations[row["name"]]["region"] == expected, row["name"]

    source = backend["settings"]["map_settings"]["source"]
    if layout in ("Familiar", "Standard") or (layout == "Wild" and source not in ("Fresh", "quadm-refresh-v1")):
        by_room = {room["name"]: by_id[room["room_id"]] for room in geometry}
        assert by_room["Landing Site"] == 0 and by_room["Mother Brain Room"] == 5
        if layout == "Familiar":
            bosses = ["Kraid Room", "Ridley's Room", "Phantoon's Room", "Draygon's Room"]
            assert [by_room[name] for name in bosses] == [1, 2, 3, 4]


if __name__ == "__main__":
    check(Path(sys.argv[1]), Path(sys.argv[2]))
