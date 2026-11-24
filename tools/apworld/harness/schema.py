# SPDX-License-Identifier: GPL-3.0-or-later
# Harness stand-in (tools/apworld/test_quadm.py) for a package Archipelago needs to import but
# generation never uses here: none of these are shipped or used by QuadM itself.
# Minimal stand-in for the `schema` package (harness only): validation is skipped.
class SchemaError(Exception): pass
class _S:
    def __init__(self, *a, **k): self.args = a
    def validate(self, data, **k): return data
    def is_valid(self, data, **k): return True
class Schema(_S):
    def __init__(self, schema=None, *a, **k): self.schema = schema
class And(_S): pass
class Or(_S): pass
class Optional(_S):
    def __init__(self, key=None, *a, **k): self.key = key; self.schema = key
    def __hash__(self): return hash(self.key)
    def __eq__(self, o): return isinstance(o, Optional) and o.key == self.key
class Use(_S): pass
class Regex(_S): pass
class Literal(_S): pass
class Forbidden(_S): pass
