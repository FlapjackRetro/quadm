"""
Reference evaluator for QuadM logic trees (docs/LOGIC_FORMAT.md). The C++ fill mirrors this.

evaluate(node, inv, reach=None, helpers=None, native=None, memo=None)
  inv      item name -> count held
  reach    reach(kind, name) -> bool for {"loc"} / {"exit"} / {"region"} leaves
  helpers  the logic file's "helpers" table, for {"helper"} leaves
  native   native(name) -> difficulty or None, for {"native", "atMost"} leaves (Super Metroid's
           boss fights; the caller supplies VARIA's own code or a port of it)
  memo     per-inventory cache for helpers and natives
"""

from __future__ import annotations


def evaluate(node, inv, reach=None, helpers=None, native=None, memo=None):
    if memo is None:
        memo = {}
    if node is True or node is False:
        return node
    if "item" in node:
        return inv.get(node["item"], 0) >= node.get("count", 1)
    if "sum" in node:
        return sum(inv.get(n, 0) * w for n, w in node["sum"].items()) >= node["atLeast"] - 1e-9
    if "and" in node:
        return all(evaluate(m, inv, reach, helpers, native, memo) for m in node["and"])
    if "or" in node:
        return any(evaluate(m, inv, reach, helpers, native, memo) for m in node["or"])
    if "loc" in node:
        return reach("loc", node["loc"])
    if "exit" in node:
        return reach("exit", node["exit"])
    if "region" in node:
        return reach("region", node["region"])
    if "helper" in node:
        h = node["helper"]
        if h not in memo:
            memo[h] = evaluate(helpers[h], inv, reach, helpers, native, memo)
        return memo[h]
    if "native" in node:
        key = ("native", node["native"])
        if key not in memo:
            memo[key] = native(node["native"])
        d = memo[key]
        return d is not None and d <= node["atMost"]
    raise ValueError(f"unknown rule node {node}")
