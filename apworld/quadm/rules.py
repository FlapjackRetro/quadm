# SPDX-License-Identifier: GPL-3.0-or-later
"""QuadM's rule trees (docs/LOGIC_FORMAT.md) as Archipelago access rules. Each game's rules are
compiled once into closures over CollectionState; item names become the Archipelago items that
count for them (the game's own, or its shared-majors group)."""

from __future__ import annotations

from typing import TYPE_CHECKING, Callable, Dict, List, Optional, Set

from .varia_bosses import Bosses

if TYPE_CHECKING:
    from BaseClasses import CollectionState

Rule = Callable[["CollectionState"], bool]


def _true(state: "CollectionState") -> bool:
    return True


def _false(state: "CollectionState") -> bool:
    return False


class GameRules:
    """One game's logic file as rules for one player."""

    def __init__(self, tag: str, doc: dict, player: int, item_of: Callable[[str], str],
                 region_of: Callable[[str], str], location_of: Callable[[str], str],
                 exit_of: Callable[[str], str]):
        self.tag = tag
        self.doc = doc
        self.player = player
        self.item_of = item_of          # game item name -> Archipelago item name
        self.region_of = region_of
        self.location_of = location_of
        self.exit_of = exit_of
        self.start = set(doc["start"].get("inventory", []))
        self.helpers: Dict[str, Rule] = {}
        self._building: Set[str] = set()
        self.bosses: Optional[Bosses] = Bosses(doc["native"]) if doc.get("native") else None
        self.used_items: Set[str] = set()   # game item names any rule asks for (progression)
        self._collect_used(doc)
        self._refs: Dict[str, Set[str]] = {}

    # --- what rules ask for

    def _collect_used(self, doc: dict) -> None:
        def walk(node) -> None:
            if isinstance(node, dict):
                if "item" in node:
                    self.used_items.add(node["item"])
                if "sum" in node:
                    self.used_items.update(node["sum"])
                for key in ("and", "or"):
                    for child in node.get(key, []):
                        walk(child)
        for h in doc.get("helpers", {}).values():
            walk(h)
        for r in doc["regions"].values():
            for e in r.get("exits", []):
                walk(e.get("rule", True))
        for loc in doc["locations"].values():
            walk(loc.get("rule", True))
        if self.bosses:   # the boss fights count these
            self.used_items.update(n for n in self.bosses.items.values() if n)
        goal = doc.get("goal", {}).get("item")
        if goal:
            self.used_items.add(goal)

    def regions_used(self, node) -> Set[str]:
        """Game regions a rule depends on by reachability ({"region"}, {"loc"}, {"exit"}, through
        helpers): an exit with such a rule needs indirect conditions."""
        if not isinstance(node, dict):
            return set()
        if "region" in node:
            return {node["region"]}
        if "loc" in node:
            return {self.doc["locations"][node["loc"]]["region"]}
        if "exit" in node:
            return {self._exit_region(node["exit"])}
        if "helper" in node:
            name = node["helper"]
            if name not in self._refs:
                self._refs[name] = set()   # a cycle adds nothing
                self._refs[name] = self.regions_used(self.doc["helpers"][name])
            return self._refs[name]
        out: Set[str] = set()
        for key in ("and", "or"):
            for child in node.get(key, []):
                out |= self.regions_used(child)
        return out

    def _exit_region(self, exit_name: str) -> str:
        for rname, r in self.doc["regions"].items():
            for e in r.get("exits", []):
                if e["name"] == exit_name:
                    return rname
        raise KeyError(f"{self.tag}: no exit {exit_name}")

    # --- compiling

    def compile(self, node) -> Rule:
        if node is True or node is None:
            return _true
        if node is False:
            return _false
        p = self.player
        if "and" in node:
            parts = [self.compile(c) for c in node["and"]]
            parts = [c for c in parts if c is not _true]
            if any(c is _false for c in parts):
                return _false
            if not parts:
                return _true
            if len(parts) == 1:
                return parts[0]
            return lambda s: all(c(s) for c in parts)
        if "or" in node:
            parts = [self.compile(c) for c in node["or"]]
            if any(c is _true for c in parts):
                return _true
            parts = [c for c in parts if c is not _false]
            if not parts:
                return _false
            if len(parts) == 1:
                return parts[0]
            return lambda s: any(c(s) for c in parts)
        if "item" in node:
            item, n = node["item"], int(node.get("count", 1))
            if item in self.start and n <= 1:   # rules treat the start inventory as held
                return _true
            name = self.item_of(item)
            if n <= 1:
                return lambda s: s.has(name, p)
            return lambda s: s.has(name, p, n)
        if "sum" in node:
            weights = [(self.item_of(i), w) for i, w in node["sum"].items()]
            need = node["atLeast"]
            return lambda s: sum(w * s.count(i, p) for i, w in weights) >= need
        if "loc" in node:
            loc = self.location_of(node["loc"])
            return lambda s: s.can_reach_location(loc, p)
        if "exit" in node:
            ent = self.exit_of(node["exit"])
            return lambda s: s.can_reach_entrance(ent, p)
        if "region" in node:
            reg = self.region_of(node["region"])
            return lambda s: s.can_reach_region(reg, p)
        if "helper" in node:
            return self._helper(node["helper"])
        if "native" in node:
            return self._native(node["native"], node["atMost"])
        raise ValueError(f"{self.tag}: unknown rule {node}")

    def _helper(self, name: str) -> Rule:
        if name in self.helpers:
            return self.helpers[name]
        if name in self._building:   # a helper reached again while it's being built: look it up later
            helpers = self.helpers
            return lambda s: helpers[name](s)
        self._building.add(name)
        rule = self.compile(self.doc["helpers"][name])
        self._building.discard(name)
        self.helpers[name] = rule
        return rule

    def _native(self, name: str, at_most: float) -> Rule:
        if self.bosses is None:
            raise ValueError(f"{self.tag}: native rule {name} without a native section")
        bosses, p, item_of = self.bosses, self.player, self.item_of

        def rule(s: "CollectionState") -> bool:
            d = bosses.run(name, lambda item: s.count(item_of(item), p))
            return d is not None and d <= at_most
        return rule


def all_of(rules: List[Rule]) -> Rule:
    return lambda s: all(r(s) for r in rules)
