"""
Symbolic rule trees shared by QuadM's logic extractors.

Extractors load a reference apworld with its rule builders swapped for these, so every rule
comes out as a tree instead of an opaque lambda. Options are folded at extraction time, so a
tree only mentions items, item counts and reachability. See docs/LOGIC_FORMAT.md.

Tree form (also the JSON form):
    true / false
    {"item": name}                        have the item
    {"item": name, "count": n}            have at least n copies
    {"sum": {name: weight, ...}, "atLeast": n}   weighted item count (ammo, energy)
    {"and": [...]} / {"or": [...]}
    {"loc": name}                         a location is reachable
    {"exit": name}                        an exit (entrance) is traversable
"""

from __future__ import annotations

import json

TRUE = True
FALSE = False


def item(name: str, count: int = 1, fixed: dict[str, bool] | None = None):
    if fixed and name in fixed:
        return fixed[name]
    if count <= 0:
        return TRUE
    return {"item": name} if count == 1 else {"item": name, "count": count}


def _key(node) -> str:
    return json.dumps(node, sort_keys=True)


def and_(*nodes):
    out, seen = [], set()
    for n in nodes:
        if n is FALSE:
            return FALSE
        if n is TRUE:
            continue
        for m in (n["and"] if isinstance(n, dict) and "and" in n else [n]):
            k = _key(m)
            if k not in seen:
                seen.add(k)
                out.append(m)
    out = _merge_counts(out, keep_max=True)
    if not out:
        return TRUE
    return out[0] if len(out) == 1 else {"and": out}


def or_(*nodes):
    out, seen = [], set()
    for n in nodes:
        if n is TRUE:
            return TRUE
        if n is FALSE:
            continue
        for m in (n["or"] if isinstance(n, dict) and "or" in n else [n]):
            k = _key(m)
            if k not in seen:
                seen.add(k)
                out.append(m)
    out = _absorb(_merge_counts(out, keep_max=False))
    if not out:
        return FALSE
    return out[0] if len(out) == 1 else {"or": out}


def _merge_counts(nodes, keep_max: bool):
    """Within one and/or, item(x, a) and item(x, b) collapse to the stronger (and) or weaker (or)."""
    best: dict[str, int] = {}
    for n in nodes:
        if isinstance(n, dict) and set(n) <= {"item", "count"}:
            c = n.get("count", 1)
            name = n["item"]
            if name not in best:
                best[name] = c
            else:
                best[name] = max(best[name], c) if keep_max else min(best[name], c)
    out, done = [], set()
    for n in nodes:
        if isinstance(n, dict) and set(n) <= {"item", "count"}:
            name = n["item"]
            if name in done:
                continue
            done.add(name)
            out.append(item(name, best[name]))
        else:
            out.append(n)
    return out


def _atoms(node):
    """An and-node (or a single leaf) as {key: count}; non-item leaves count as 1 under their JSON."""
    parts = node["and"] if isinstance(node, dict) and "and" in node else [node]
    atoms = {}
    for p in parts:
        if isinstance(p, dict) and set(p) <= {"item", "count"}:
            atoms["i:" + p["item"]] = p.get("count", 1)
        else:
            atoms["n:" + _key(p)] = 1
    return atoms


def _absorb(nodes):
    """In an or, drop any alternative that asks for everything another alternative asks for, or more.
    a | (a & b) = a, and item(x, 2) | (item(x, 3) & y) = item(x, 2)."""
    atoms = [_atoms(n) for n in nodes]
    keep = []
    for i, a in enumerate(atoms):
        dominated = False
        for j, b in enumerate(atoms):
            if i == j or len(b) > len(a):
                continue
            if all(k in a and a[k] >= c for k, c in b.items()):
                if a != b or j < i:  # equal sets: keep the first
                    dominated = True
                    break
        if not dominated:
            keep.append(nodes[i])
    return keep


class Count:
    """state.count(...) stand-in: supports the arithmetic apworlds use for ammo and energy."""

    def __init__(self, terms: dict[str, int], const: int = 0):
        self.terms = terms
        self.const = const

    def __mul__(self, k):
        return Count({n: w * k for n, w in self.terms.items()}, self.const * k)

    __rmul__ = __mul__

    def __add__(self, other):
        if isinstance(other, Count):
            t = dict(self.terms)
            for n, w in other.terms.items():
                t[n] = t.get(n, 0) + w
            return Count(t, self.const + other.const)
        return Count(dict(self.terms), self.const + other)

    __radd__ = __add__

    def __ge__(self, n):
        need = n - self.const
        if need <= 0:
            return TRUE
        terms = {k: w for k, w in self.terms.items() if w}
        if not terms:
            return FALSE
        if len(terms) == 1:
            (name, w), = terms.items()
            return item(name, -(-need // w))
        return {"sum": dict(sorted(terms.items())), "atLeast": need}

    def __gt__(self, n):
        return self.__ge__(n + 1)


def stats(node, acc=None):
    acc = acc if acc is not None else {"nodes": 0, "items": set()}
    acc["nodes"] += 1
    if isinstance(node, dict):
        if "item" in node:
            acc["items"].add(node["item"])
        for k in ("and", "or"):
            for m in node.get(k, []):
                stats(m, acc)
        for name in node.get("sum", {}):
            acc["items"].add(name)
    return acc


def canonical(x):
    """Sorts the terms of every and/or rule in a logic document (they commute), so an extraction
    writes the same file on every run. Python's string hashing is randomised per run (`-I` ignores
    PYTHONHASHSEED), and the concolic extractors meet branches in set order."""
    if isinstance(x, dict):
        d = {k: canonical(v) for k, v in x.items()}
        for k in ("and", "or"):
            if isinstance(d.get(k), list):
                d[k] = sorted(d[k], key=lambda t: json.dumps(t, sort_keys=True))
        return d
    if isinstance(x, list):
        return [canonical(v) for v in x]
    return x
