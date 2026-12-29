# SPDX-License-Identifier: GPL-3.0-or-later
"""Stage MapRandomizer's pinned runtime files for the portable Windows release."""
import io
import json
from pathlib import Path
import shutil
import subprocess
import sys
import zipfile


def export(git, repo, revision, dest, paths, extensions):
    # Read committed files. A developer's extra rooms, images or ROMs can never
    # be picked up just because they live under the upstream checkout.
    archive = subprocess.check_output(
        [git, "-C", str(repo), "archive", "--format=zip", revision, "--", *paths]
    )
    with zipfile.ZipFile(io.BytesIO(archive)) as files:
        for entry in files.infolist():
            if not entry.is_dir() and Path(entry.filename).suffix in extensions:
                files.extract(entry, dest)


def stage(repo, dest, git):
    revision = "dbeaac351c4e758970c51db5951c11ac9299ca4c"
    export(git, repo, revision, dest, [
        "room_geometry.json", "maps/vanilla/vanilla_map.json", "TitleScreen/Images",
        "gfx/title/maprando.png", "patches/ips", "rust/data/presets",
        *["rust/data/" + name for name in (
            "escape_timings.json", "map_tiles.json", "notable_data.json", "reduced_flashing.json",
            "room_name_font.png", "start_locations.json", "strat_videos.json", "tech_data.json",
        )],
    ], {".json", ".png", ".ips", ".md"})
    logic_revision = subprocess.check_output(
        [git, "-C", str(repo), "rev-parse", revision + ":sm-json-data"], text=True
    ).strip()
    export(git, repo / "sm-json-data", logic_revision, dest / "sm-json-data", [
        "connection", "enemies", "region", "weapons", "helpers.json", "items.json",
        "numerics.json", "tech.json", "LICENSE.md", "LICENSE.txt",
    ], {".json", ".md", ".txt"})
    (dest / "REVISION").write_text(revision + "\n", encoding="ascii")

    # The prepared pools aren't git files. Copy precisely the batches in each
    # manifest and reject a truncated install or a path outside its pool.
    for layout in ("small", "standard", "wild", "familiar"):
        familiar = layout == "familiar"
        name = "quadm-v124-familiar" if familiar else "quadm-v119-" + layout
        source = repo / "maps" / name
        manifest = source / "manifest.json"
        files = json.loads(manifest.read_text(encoding="utf-8"))["files"]
        expected = [f"maps-{i}.avro" for i in range(1 if familiar else 4)]
        if files != expected:
            raise ValueError(f"Incomplete or unexpected map batches in {manifest}")
        target = dest / "maps" / name
        target.mkdir(parents=True)
        for file in ["manifest.json", *files]:
            shutil.copyfile(source / file, target / file)


if __name__ == "__main__":
    stage(Path(sys.argv[1]), Path(sys.argv[2]), sys.argv[3])
