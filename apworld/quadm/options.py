# SPDX-License-Identifier: GPL-3.0-or-later
"""QuadM's YAML options: what New Game asks offline (DECISIONS.md #60), less what Archipelago does
itself (release) and Single-world pool, which Archipelago doesn't offer."""

from dataclasses import dataclass

from Options import Choice, OptionGroup, OptionSet, PerGameCommonOptions, Toggle

GAME_TITLES = ("Zero Mission", "AM2R", "Super Metroid", "Fusion")


class Games(OptionSet):
    """The games to play, two or more. Every game played is randomized; beat all of them to win."""
    display_name = "Games"
    valid_keys = frozenset(GAME_TITLES)
    default = frozenset(GAME_TITLES)


class Mode(Choice):
    """Multi-world pool: every game's items are shuffled together (and with the rest of the
    multiworld); an item only works in its own game, so there is one Charge Beam per game.
    Shared majors: a major item that several of the games have (Varia Suit, Space Jump, the
    beams...) is one item: finding it activates it in every game that has it. The checks the
    other copies would have used hold nothing, or extra ammo (Freed Checks)."""
    display_name = "Mode"
    option_multi_world_pool = 0
    option_shared_majors = 1
    default = 0


class ZeroMissionLogic(Choice):
    """Zero Mission's logic. Easy: no wall jump or shinespark tricks, generous Missiles and Energy
    Tanks for bosses. Medium: beginner wall jumps and shinesparks. Hard: advanced tricks and
    expert combat."""
    display_name = "Zero Mission Logic"
    option_easy = 0
    option_medium = 1
    option_hard = 2
    default = 1


class ZeroMissionBosses(Toggle):
    """Zero Mission: Mecha Ridley's door needs every boss beaten."""
    display_name = "Zero Mission Bosses Required"


class AM2RLogic(Choice):
    """AM2R's logic. Medium: QuadM's, without the hard tricks. Hard: the AM2R apworld's own rules."""
    display_name = "AM2R Logic"
    option_medium = 0
    option_hard = 1
    default = 0


class SuperMetroidLogic(Choice):
    """Super Metroid's logic: one of VARIA's presets, easiest first."""
    display_name = "Super Metroid Logic"
    option_newbie = 0
    option_casual = 1
    option_regular = 2
    option_veteran = 3
    option_expert = 4
    option_master = 5
    default = 2


class FusionLogic(Choice):
    """Fusion's logic: the Fusion apworld's Easy, Medium or Hard settings."""
    display_name = "Fusion Logic"
    option_easy = 0
    option_medium = 1
    option_hard = 2
    default = 1


class MorphBallPlacement(Choice):
    """Zero Mission's Morph Ball: in Zero Mission's own first checks (Brinstar Morph Ball, as in
    the original), or in the first checks of any QuadM game."""
    display_name = "Zero Mission Morph Ball"
    option_zero_missions_spot = 0
    option_any_games_sphere_1 = 1
    default = 0


class FreedChecks(Choice):
    """Shared majors: what the checks the extra copies leave behind hold. Empty: nothing.
    Ammo: that game's Missile, Super Missile or Power Bomb packs."""
    display_name = "Freed Checks"
    option_empty = 0
    option_ammo = 1
    default = 0


@dataclass
class QuadMOptions(PerGameCommonOptions):
    games: Games
    mode: Mode
    zero_mission_logic: ZeroMissionLogic
    zero_mission_bosses: ZeroMissionBosses
    am2r_logic: AM2RLogic
    super_metroid_logic: SuperMetroidLogic
    fusion_logic: FusionLogic
    morph_ball_placement: MorphBallPlacement
    freed_checks: FreedChecks


option_groups = [
    OptionGroup("Games and Mode", [Games, Mode, MorphBallPlacement, FreedChecks]),
    OptionGroup("Logic", [ZeroMissionLogic, ZeroMissionBosses, AM2RLogic, SuperMetroidLogic, FusionLogic]),
]
