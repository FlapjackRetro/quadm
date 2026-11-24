# SPDX-License-Identifier: GPL-3.0-or-later
# Harness stand-in (tools/apworld/test_quadm.py) for a package Archipelago needs to import but
# generation never uses here: none of these are shipped or used by QuadM itself.
class PathSpec:
    @classmethod
    def from_lines(cls, *a, **k): return cls()
    def match_file(self, *a, **k): return False
class GitIgnoreSpec(PathSpec): pass
