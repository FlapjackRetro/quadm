# SPDX-License-Identifier: GPL-3.0-or-later
"""The .apquadm file: Archipelago's manifest (archipelago.json: server, slot, player name) plus
seed.json, the same seed file the offline fill writes (docs/LOGIC_FORMAT.md). Players don't need
it: the hub downloads the same seed from the room (slot data, DECISIONS.md #61). It stays for a
room's host to look at, and for tools/apworld/test_quadm.py."""

from __future__ import annotations

import json
import zipfile
from typing import Any, Dict

from worlds.Files import APPatch


class QuadMSeedFile(APPatch):
    game = "QuadM"
    patch_file_ending = ".apquadm"
    seed_path = "seed.json"

    def __init__(self, *args: Any, seed: Dict[str, Any] | None = None, **kwargs: Any):
        super().__init__(*args, **kwargs)
        self.seed = seed or {}

    def write_contents(self, opened_zipfile: zipfile.ZipFile) -> None:
        super().write_contents(opened_zipfile)
        opened_zipfile.writestr(self.seed_path, json.dumps(self.seed, indent=1))

    def read_contents(self, opened_zipfile: zipfile.ZipFile) -> Dict[str, Any]:
        manifest = super().read_contents(opened_zipfile)
        self.seed = json.loads(opened_zipfile.read(self.seed_path).decode("utf-8"))
        return manifest
