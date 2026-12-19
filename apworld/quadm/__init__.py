# SPDX-License-Identifier: GPL-3.0-or-later
"""QuadM in Archipelago (DECISIONS.md #60): Zero Mission, AM2R, Super Metroid and Fusion as one
slot. The logic is QuadM's own (data/logic, the files the offline fill reads), so a seed means
the same thing here as offline; the output is the same seed file, sent to the hub as slot data
when it joins the room (#61) and written as an .apquadm file too."""

from __future__ import annotations

import os
import threading
from collections import Counter, defaultdict
from typing import Any, Dict, List, Tuple

from BaseClasses import CollectionState, Entrance, Item, ItemClassification, Location, LocationProgressType, \
    Region, Tutorial
from Options import OptionError
from worlds.AutoWorld import WebWorld, World

from . import data
from .options import Mode, MorphBallPlacement, QuadMOptions, option_groups
from .patch import QuadMSeedFile
from .rules import GameRules

SEED_FORMAT = 1


class QuadMItem(Item):
    game = "QuadM"


class QuadMLocation(Location):
    game = "QuadM"


class QuadMWeb(WebWorld):
    theme = "dirt"
    option_groups = option_groups
    tutorials = [Tutorial(
        "Multiworld Setup Guide",
        "Playing QuadM in an Archipelago multiworld.",
        "English",
        "setup_en.md",
        "setup/en",
        ["QuadM"],
    )]


# Every item name -> (game tag, the game's own name); shared-majors groups -> ("shared", group)
ITEM_ORIGIN: Dict[str, Tuple[str, str]] = {}
for _tag in data.TAGS:
    for _item in data.game_items(data.logic(_tag + ".json")):
        ITEM_ORIGIN[data.item_name(_tag, _item)] = (_tag, _item)
for _group in data.shared_table()["groups"]:
    ITEM_ORIGIN[data.shared_name(_group)] = ("shared", _group)


class QuadMWorld(World):
    """Metroid: Zero Mission, AM2R, Super Metroid and Metroid Fusion, randomized together and played
    in one window through the QuadM hub. Items from all four games are shuffled together; in Shared
    Majors, a power-up found in one game works in every game that has it."""

    game = "QuadM"
    web = QuadMWeb()
    options_dataclass = QuadMOptions
    options: QuadMOptions
    topology_present = True
    item_name_to_id = data.ITEM_IDS
    location_name_to_id = data.LOCATION_IDS
    item_name_groups = {
        data.TITLES[t]: {n for n, (tag, _) in ITEM_ORIGIN.items() if tag == t} for t in data.TAGS
    }
    location_name_groups = {
        data.TITLES[t]: {n for n in data.LOCATION_IDS if n.startswith(data.TITLES[t] + " - ")} for t in data.TAGS
    }

    tags: List[str]
    shared: bool
    files: Dict[str, str]
    docs: Dict[str, dict]
    groups: Dict[str, Dict[str, str]]           # shared majors in this seed: group -> {tag: member}
    group_of: Dict[Tuple[str, str], str]         # (tag, member) -> group
    classes: Dict[str, ItemClassification]
    game_locations: Dict[str, List[QuadMLocation]]
    location_origin: Dict[str, Tuple[str, str]]  # location name -> (tag, the game's own name)
    early_home: List[str]                        # placed in their own game's sphere 1 (pre_fill)

    # --- setup

    _seed_doc: Dict[str, Any] | None = None

    def __init__(self, multiworld, player: int):
        super().__init__(multiworld, player)
        self._seed_lock = threading.Lock()

    def generate_early(self) -> None:
        o = self.options
        self.tags = [t for t in data.TAGS if data.TITLES[t] in o.games.value]
        if len(self.tags) < 2:
            raise OptionError(f"QuadM ({self.player_name}): choose two or more games")
        self.shared = o.mode == Mode.option_shared_majors
        presets = {"m1": o.zero_mission_logic.current_key, "m2": o.am2r_logic.current_key,
                   "m3": o.super_metroid_logic.current_key, "m4": o.fusion_logic.current_key}
        self.files = {t: data.logic_file(t, presets[t], bool(o.zero_mission_bosses)) for t in self.tags}
        self.docs = {t: data.logic(self.files[t]) for t in self.tags}
        self.seed_number = self.random.getrandbits(64)

        # shared majors: groups two or more of the games played have (src/randomize.cpp load_shared)
        self.groups, self.group_of = {}, {}
        if self.shared:
            for group, members in data.shared_table()["groups"].items():
                present = {t: members[t] for t in self.tags if t in members}
                if len(present) >= 2:
                    self.groups[group] = present
                    for t, m in present.items():
                        self.group_of[(t, m)] = group

        # progression: what the games' rules ask for
        used = {t: self._rules(t).used_items for t in self.tags}
        self.classes = {data.NOTHING: ItemClassification.filler}
        copies: Counter = Counter()
        for t in self.tags:
            it = self.docs[t]["items"]
            for item, n in it["pool"].items():
                copies[self.item_of(t, item)] += n
            if it.get("random_fill"):
                for item in it["random_fill"]["weights"]:
                    copies[self.item_of(t, item)] += 10
        for name, (t, item) in ITEM_ORIGIN.items():
            if t == "shared":
                prog = any(m in used.get(mt, ()) for mt, m in self.groups.get(item, {}).items())
            else:
                prog = item in used.get(t, ())
            if not prog:
                self.classes[name] = ItemClassification.filler
            elif copies[name] > 4:   # tanks and ammo: plenty of copies, no balancing
                self.classes[name] = ItemClassification.progression_skip_balancing
            else:
                self.classes[name] = ItemClassification.progression

    def item_of(self, tag: str, item: str) -> str:
        """A game's item as the Archipelago item that counts for it."""
        group = self.group_of.get((tag, item))
        return data.shared_name(group) if group else data.item_name(tag, item)

    def _rules(self, tag: str) -> GameRules:
        if not hasattr(self, "_rule_cache"):
            self._rule_cache: Dict[str, GameRules] = {}
        if tag not in self._rule_cache:
            self._rule_cache[tag] = GameRules(
                tag, self.docs[tag], self.player,
                item_of=lambda item, t=tag: self.item_of(t, item),
                region_of=lambda r, t=tag: data.region_name(t, r),
                location_of=lambda loc, t=tag: data.location_name(t, loc),
                exit_of=lambda e, t=tag: f"{data.label(t)} {e}")
        return self._rule_cache[tag]

    def create_item(self, name: str) -> QuadMItem:
        # before generate_early (start inventory, item links) there are no classes yet:
        # progression is the safe guess
        cls = getattr(self, "classes", {}).get(name, ItemClassification.progression)
        return QuadMItem(name, cls, self.item_name_to_id.get(name), self.player)

    def create_event(self, name: str) -> QuadMItem:
        return QuadMItem(name, ItemClassification.progression, None, self.player)

    def get_filler_item_name(self) -> str:
        return data.NOTHING

    # --- regions, items, rules

    def create_regions(self) -> None:
        menu = Region("Menu", self.player, self.multiworld)
        self.multiworld.regions.append(menu)
        self.game_locations = {}
        self.location_origin = {}
        self._regions: Dict[str, Dict[str, Region]] = {}
        self._exits: Dict[str, List[Tuple[Entrance, dict]]] = {}
        for t in self.tags:
            doc = self.docs[t]
            regions = {r: Region(data.region_name(t, r), self.player, self.multiworld) for r in doc["regions"]}
            self.multiworld.regions.extend(regions.values())
            self._regions[t] = regions
            menu.connect(regions[doc["start"]["region"]], f"Start {data.TITLES[t]}")
            self._exits[t] = []
            for rname, r in doc["regions"].items():
                for e in r.get("exits", []):
                    ent = regions[rname].connect(regions[e["to"]], f"{data.label(t)} {e['name']}")
                    self._exits[t].append((ent, e))
            self.game_locations[t] = []
            for lname, loc in doc["locations"].items():
                region = regions[loc["region"]]
                name = data.location_name(t, lname)
                if loc.get("id") is None:   # an event: its fixed item, for rules and the goal
                    ev = QuadMLocation(self.player, name, None, region)
                    ev.place_locked_item(self.create_event(data.item_name(t, loc["event"])))
                    region.locations.append(ev)
                    continue
                l = QuadMLocation(self.player, name, self.location_name_to_id[name], region)
                if loc.get("excluded"):
                    l.progress_type = LocationProgressType.EXCLUDED
                region.locations.append(l)
                self.game_locations[t].append(l)
                self.location_origin[name] = (t, lname)

    def create_items(self) -> None:
        """Each game's pool, as the offline fill builds it (src/fill.cpp attempt_multi): shared
        majors keep the first game's copy and drop the rest, each leaving Nothing (or ammo); the
        random filler drawn per seed; early items to sphere 1."""
        o = self.options
        table = data.shared_table()
        dropped: Counter = Counter()
        for members in self.groups.values():
            for t in [t for t in data.TAGS if t in members][1:]:
                dropped[(t, members[t])] += 1
        pool: List[QuadMItem] = []
        self.early_home = []
        for t in self.tags:
            doc = self.docs[t]
            it = doc["items"]
            ndropped = 0

            def keep(item: str) -> bool:
                nonlocal ndropped
                if dropped[(t, item)] > 0:
                    dropped[(t, item)] -= 1
                    ndropped += 1
                    return False
                return True

            own = [item for item, n in it["pool"].items() for _ in range(n) if keep(item)]
            rf = it.get("random_fill")
            if rf:
                names, weights = list(rf["weights"]), list(rf["weights"].values())
                own += self.random.choices(names, weights, k=rf["count"])
            early = [item for item in it.get("early") or [] if keep(item)]
            # a dropped copy can't be this game's early item
            one_of = [i for i in it.get("early_one_of") or [] if i in own or not self._dropped_member(t, i)]
            if one_of:
                chosen = self.random.choice(one_of)
                own.remove(chosen)
                early.append(chosen)
            ammo = table["ammo"].get(t, {})
            for _ in range(ndropped):   # the checks the dropped copies leave
                if o.freed_checks.value == 1 and ammo:
                    own.append(self.random.choices(list(ammo), list(ammo.values()))[0])
                else:
                    pool.append(self.create_item(data.NOTHING))
            pool += [self.create_item(self.item_of(t, item)) for item in own]
            for item in early:
                name = self.item_of(t, item)
                if t == "m1" and o.morph_ball_placement == MorphBallPlacement.option_zero_missions_spot:
                    self.early_home.append(name)
                else:
                    early_items = self.multiworld.local_early_items[self.player]
                    early_items[name] = early_items.get(name, 0) + 1
                    pool.append(self.create_item(name))
            for lname, loc in doc["locations"].items():
                if loc.get("locked"):
                    self.multiworld.get_location(data.location_name(t, lname), self.player).place_locked_item(
                        self.create_item(self.item_of(t, loc["locked"])))
        open_locations = sum(1 for t in self.tags for l in self.game_locations[t] if l.item is None)
        if len(pool) + len(self.early_home) != open_locations:
            raise RuntimeError(f"QuadM: {len(pool) + len(self.early_home)} items for {open_locations} locations")
        self.multiworld.itempool += pool

    def _dropped_member(self, tag: str, item: str) -> bool:
        """Whether this game's copy of a shared major is one the seed drops (not the first game's)."""
        group = self.group_of.get((tag, item))
        if not group:
            return False
        return [t for t in data.TAGS if t in self.groups[group]][0] != tag

    def set_rules(self) -> None:
        for t in self.tags:
            rules = self._rules(t)
            for ent, e in self._exits[t]:
                ent.access_rule = rules.compile(e.get("rule", True))
                for r in rules.regions_used(e.get("rule", True)):
                    self.multiworld.register_indirect_condition(self._regions[t][r], ent)
            for lname, loc in self.docs[t]["locations"].items():
                self.multiworld.get_location(data.location_name(t, lname), self.player).access_rule = \
                    rules.compile(loc.get("rule", True))
        goals = [data.item_name(t, self.docs[t]["goal"]["item"]) for t in self.tags]
        p = self.player
        self.multiworld.completion_condition[p] = lambda s: all(s.has(g, p) for g in goals)

    def pre_fill(self) -> None:
        """Zero Mission's early items in its own first checks (offline: own_game_m1)."""
        if not self.early_home:
            return
        state = CollectionState(self.multiworld)
        for name in self.early_home:
            spots = [l for l in self.game_locations["m1"] if l.item is None and l.can_reach(state)]
            if not spots:
                raise RuntimeError(f"QuadM: no Zero Mission location for {name} in sphere 1")
            self.random.choice(spots).place_locked_item(self.create_item(name))

    # --- output

    def placement(self, loc: Location) -> Dict[str, Any]:
        """A location's item as the seed file records it (docs/LOGIC_FORMAT.md)."""
        tag = self.location_origin[loc.name][0]
        item = loc.item
        if item.player != self.player:   # another player's item
            return {"game": "ap", "item": item.name, "player": self.multiworld.get_player_name(item.player),
                    "progression": bool(item.advancement)}
        if item.name == data.NOTHING:
            return {"game": "none", "item": data.NOTHING}
        origin, name = ITEM_ORIGIN[item.name]
        p: Dict[str, Any]
        if origin == "shared":   # the location's own game's member when it has one
            members = self.groups[name]
            owner = tag if tag in members else [t for t in data.TAGS if t in members][0]
            p = {"game": owner, "item": members[owner]}
        else:
            owner = origin
            p = {"game": owner, "item": name}
        if owner != tag and item.advancement:
            p["progression"] = True
        if origin == "shared":
            p["shared"] = name
        return p

    def seed_document(self) -> Dict[str, Any]:
        """Built once: generate_output and fill_slot_data run on different threads."""
        with self._seed_lock:
            if self._seed_doc is None:
                self._seed_doc = self._build_seed_document()
            return self._seed_doc

    def _build_seed_document(self) -> Dict[str, Any]:
        o = self.options
        doc: Dict[str, Any] = {
            "format": SEED_FORMAT,
            "seed": f"{self.seed_number:016X}",
            "mode": "shared_majors" if self.shared else "multi_world_pool",
            "travel_logic": "realistic",
            "quadm_version": self.manifest.get("quadm_version", self.world_version.as_simple_string()),
            "early_items": "own_game_m1" if o.morph_ball_placement == MorphBallPlacement.option_zero_missions_spot
            else "anywhere",
            "release": "off",   # Archipelago's server releases, not the hub
            "archipelago": {"seed_name": self.multiworld.seed_name, "player": self.player,
                            "player_name": self.player_name},
        }
        if self.shared:
            doc["freed_checks"] = "ammo" if o.freed_checks.value == 1 else "empty"
            doc["shared_majors"] = self.groups
        games: Dict[str, Any] = {}
        for t in data.TAGS:
            if t not in self.tags:
                games[t] = {"randomized": False, "played": False}
                continue
            placements = {self.location_origin[l.name][1]: self.placement(l) for l in self.game_locations[t]}
            games[t] = {"randomized": True,
                        "logic": {"file": self.files[t],
                                  "world_version": self.docs[t]["source"].get("world_version")},
                        "placements": placements}
        doc["games"] = games
        # this slot's checks in Archipelago's spheres: the order the hub's hints follow (#36, #56)
        spheres = []
        for sphere in self.multiworld.get_spheres():
            mine = sorted(f"{self.location_origin[l.name][0]}:{self.location_origin[l.name][1]}"
                          for l in sphere if l.player == self.player and l.name in self.location_origin)
            if mine:
                spheres.append(mine)
        doc["spheres"] = spheres
        return doc

    def generate_output(self, output_directory: str) -> None:
        path = os.path.join(output_directory,
                            f"{self.multiworld.get_out_file_name_base(self.player)}{QuadMSeedFile.patch_file_ending}")
        QuadMSeedFile(path, player=self.player, player_name=self.player_name, seed=self.seed_document()).write()

    def fill_slot_data(self) -> Dict[str, Any]:
        """The whole seed (DECISIONS.md #61): the hub downloads it when it connects, so a player
        needs only the server's address, their slot name and the password."""
        return {
            "seed_format": SEED_FORMAT,
            "seed": self.seed_document(),
        }
