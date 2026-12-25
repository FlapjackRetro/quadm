# AM2R and Fusion randomizer settings backlog

This is the 0.6.0 baseline for future New Game and QuadM Archipelago options. The inventory covers the game-specific settings declared by the two apworlds QuadM uses, including settings already applied at a fixed value. The values in the **QuadM today** column describe a randomized game. The upstream column gives the choices a future implementation could offer. Versions are pinned in [deps.lock](../deps.lock).

## AM2R

QuadM exposes **Medium** and **Hard** logic. Hard uses the upstream rules, and Medium changes several Tower checks. Both use the same location set, DNA counts, and expansion weights. The pinned generator is AM2R apworld 1.4.6-M2, and the game client is Multisquared 1.4.3. [Upstream options](https://github.com/Ehseezed/Archipelago-Integration/blob/aae5628b74a15d7d9cbb1111703189be12ae42dd/worlds/am2r/options.py) · [QuadM logic extract](../tools/logic/extract_am2r.py) · [Current AM2R logic data](../data/logic/m2.json)

| Upstream setting | QuadM today | Work to expose it |
| --- | --- | --- |
| `LocationSettings` | Fixed at `add_metroids_no_A6`. Five Deep Caves/Omega Nest Metroids retain DNA, and three Area 6 item checks are excluded from progression. | Support the other choices: `items_no_A6`, `items_and_A6`, and `add_metroids_and_A6`. Rebuild locked drops, exclusions, and pool size together. In the items-only modes the Metroid fights retain their vanilla drops. |
| `MetroidsRequired`, `MetroidsInPool` (0–100 each) | 46 required, 46 randomized DNA in the pool with the current location setting. The five locked drops are separate. | Upstream raises the pool to at least the requirement and accounts for vanilla drops by location mode. Use the effective values for the pool, Deep Caves entrance, victory rule, and the link's `metroids` field. Check zero, surplus DNA, and DNA behind the gate. |
| `MissileWeight`, `SuperMissileWeight`, `PowerBombWeight`, `EnergyTankWeight` (0–100 each) | Fixed weights of 44, 10, 10, 10 respectively. | Rebuild the expansion pool at generation time. These are relative fill weights, not guaranteed pickup counts. Check zero weights against ammo and health requirements. |
| `TrapFillPercentage` (0–100) | Fixed at 0. The extractor rejects trap fill. | Generate trap items, balance the remaining pool, and carry trap IDs through placement and cross-game delivery. Verify a received trap fires once across reconnection or resume. |
| `RemoveFloodTrap`, `RemoveTossTrap`, `RemoveShortBeam`, `RemoveEMPTrap`, `RemoveTouhouTrap`, `RemoveOHKOTrap`, `RemoveWrongWarpTrap`, `RemoveIceTrap` | No trap pool. Each upstream removal toggle defaults off. | Apply these filters before choosing traps and define the result when all eight are removed. |
| `WrongWarpTrapSeed` (random or an unsigned 64-bit integer) | QuadM sends a fixed list of 100 eligible rooms because Multisquared expects the list even at zero trap fill. | Generate and retain the ordered destinations for the slot when Wrong Warp is enabled. Reuse them on every launch. |
| `TrapSprites`, `Tozos`, `ForceAprilFoolsSurprise` | QuadM supplies its own item names and stand-in sprites. These upstream client options have no QuadM controls. | Implement the placement-to-display mapping in the AM2R link. The declared sprite choices are All (default), Retro, Chiny, Tricky, Evil, and Vanilla. Tozos use a 0–100 setting (default 0). The seasonal override defaults off and is spoiler-only upstream. Keep actual item ownership and delivery independent of the disguise. |
| `DeathLink`, `DeathlinkMessagePacks`, `CustomDeathLinkMessages` | No QuadM DeathLink support. | Requires Archipelago death events and AM2R client handling. Upstream selects the default message pack initially and supports custom messages with player and enemy substitutions. Treat local cross-game death sharing as a separate design choice. |

The extractor currently accepts one location mode and bakes the pool and gate rules into the logic file. The hub reads the DNA requirement from that file for each launch. When making these per-seed, check the pause-map DNA counter against the actual AM2R placements, including locked drops. [Upstream pool construction](https://github.com/Ehseezed/Archipelago-Integration/blob/aae5628b74a15d7d9cbb1111703189be12ae42dd/worlds/am2r/items.py) · [Upstream client](https://github.com/Ehseezed/Archipelago-Integration/blob/aae5628b74a15d7d9cbb1111703189be12ae42dd/worlds/am2r/Client.py) · [QuadM placement link](../src/am2r.cpp) · [Region hints](../src/hint.cpp)

**AM2R's built-in Random Game+** also has Classic (Power-ups Only or Starting Paths), Split Random, and AM2Random. Its installed `explanations.txt` and `modifiers.ini` describe manual seeds, allowed Bomb/Power Bomb/Screw Attack starting paths, and gameplay modifiers such as E-Tank health and starting missiles. Those are features of AM2R's own generator. For a QuadM seed, any equivalent start or pool restriction must be applied by QuadM's fill, which supplies Multisquared's placements.

## Metroid Fusion

QuadM uses Fusion apworld 1.23.0 and its bundled MARS patcher 0.18.1. **Easy**, **Medium** (default), and **Hard** already select three combinations of wall jumps, shinesparks, and combat assumptions. The other settings below are fixed or absent from the player menu. [Upstream options](https://github.com/StalledStorm/ArchipelagoMine/blob/b7dfcd6ebf4cad9d92c68d9325620684b201dabd/worlds/metroidfusion/MFOptions.py) · [Upstream generation](https://github.com/StalledStorm/ArchipelagoMine/blob/b7dfcd6ebf4cad9d92c68d9325620684b201dabd/worlds/metroidfusion/__init__.py) · [QuadM logic extract](../tools/logic/extract_fusion.py) · [Current ROM template](../data/patch/m4.json)

### Goals, progression, and starting conditions

| Upstream setting | QuadM today | Work to expose it |
| --- | --- | --- |
| `InfantMetroidsInPool`, `InfantMetroidsRequired` (1–20 each) | Five placed, five required. Infants replace Power Bomb Tanks in the pool. | Share the effective requirement between victory logic, the ROM ending gate, and the Ops Deck hint. Cap it at the available pool. With surplus infants, decide which locations the station should reveal. |
| `InfantMetroidLocations` | Anywhere in the pool. | Add Bosses Encouraged and Only Bosses to the fill. Both refer to **Fusion's own bosses**, even in a pooled seed. For Only Bosses, cap the pool and requirement to the available boss checks. |
| `EarlyProgression` | Normal. The Docking Bay start supplies Morph Ball and Missile Data as early-item candidates. | Add None and Advanced to early placement. Advanced expands the candidates to Screw Attack and, with advanced shinesparks, Speed Booster. Resolve shared upgrades through the shared pool. |
| `PointOfNoReturnsInLogic` | Off in QuadM, on by default upstream. | Rebuild access and starting-item rules for the selected value. Check that disabling it gives the player a route out of a required one-way area. |
| `WallJumpTrickDifficulty`, `ShinesparkTrickDifficulty`, `CombatDifficulty` | The three presets set all three indices together to 0, 1, or 2. | Independent choices would allow, for example, advanced wall jumps with beginner combat. Wall jumps and shinesparks each offer None/Beginner/Advanced. Combat offers Beginner/Advanced/Expert. The old `SimpleWallJumpsInRegionLogic` and `TrickyShinesparksInRegionLogic` names are retired upstream. |
| `SectorTubeShuffle`, `ElevatorShuffle` | Fixed connections. The extractor rejects either shuffle. | Tubes are on/off for the glass connections. Elevator choices are None/Sectors/All. Generate one connection map per seed for both graph and ROM, including return paths and elevator-shuffle energy assumptions. The writer already accepts connection tables. |
| `GameMode`, `StartingLocation` | Fusion's Vanilla layout starts at Docking Bay with keycard-locked sector elevators. | Open Sector Hub grants one tank and one random upgrade, opens the sector elevators, and enables station hint locks. Custom allows Docking Bay, Operations Deck, Sector Hub, or Concourse Save Station. Coordinate the ROM start, graph entry, and opening items. |
| `StartingMajorUpgrades` (0–22), `StartingEnergyTanks` (0–20), `FillerItems`, `start_inventory_from_pool` | Zero granted at the default start. Upstream Custom filler defaults to Missile Tank and Power Bomb Tank. | Remove granted items from the pool where applicable, replace the open slots, and record the starting inventory for the solver and delivery client. The writer accepts a start location but rejects a `starting_items` patch. |
| `OpenSectorElevators`, `SectorNavigationRoomHintLocks` | Sector elevators require keycards. Sector entrance hints have no additional card lock. | The Custom mode controls elevator access and sector hint locks independently. Match travel logic to the ROM doors. Hint locks use one level above the sector's vanilla access requirement and apply to upstream station hints. |
| `MissileDataAmmo`, `PowerBombDataAmmo` (5–100 each), `MissileTankAmmo`, `PowerBombTankAmmo` (0–100 each) | Data grants 10 of either ammo type. Missile Tanks add 5 and Power Bomb Tanks add 2. | Use each seed's increments in logic, the ROM's `tank_increments`, and live delivery. The delivery client currently reads the static template. Verify zero-increment tanks and resuming after a cross-game pickup. |

### In-game hints, controls, and presentation

| Upstream setting | QuadM today | Work to expose it |
| --- | --- | --- |
| `EnableHints` | Upstream navigation hints are disabled in QuadM's template. QuadM has its own Ops Deck Infant Metroid and Main Deck Power Bomb Data hints. | Generate upstream hint text from the actual seed and define what the two QuadM stations say when both systems are enabled. Keep the player's Simple/Precise/Off choice meaningful. |
| `RevealHiddenBlocks`, `FastDoorTransitions`, `InstantMorph` | All on. | The writer already handles the three corresponding ROM switches. Supply per-seed values. |
| `AlternateHealthHudLayout`, `SecondaryWeaponToggle`, `NerfGeronWeaknesses` | All off. | The writer handles all three. Check access assumptions if Gerons require their intended weapon weaknesses. |
| `MajorJingles` | Major pickup jingles enabled. | The upstream toggle has inverted wording: enabling it replaces major jingles with minor ones. Apply the choice to both native and cross-game pickup assignments. |
| `PaletteRandomization`, `MusicRando` | Original palettes and music. | The writer rejects palette patches and nonempty music replacement tables. Music offers Vanilla, Type (within categories), and Full. Both features need writer support and reproducible seed data. |
| `death_link` | No QuadM DeathLink support. | Add Fusion death detection and reception to the QuadM Archipelago client if this option is adopted. |

The MARS patch schema also includes lower-level fields such as environmental damage, missile limits, RNG, level/minimap edits, and door locks. These are patch capabilities rather than named Fusion apworld player settings. Several are explicitly rejected by QuadM's writer. [Fusion ROM writer](../src/mf_patch.cpp) · [Template generator](../tools/patch/fusion_template.py) · [Live item delivery](../src/delivery.cpp)

## Carrying an option through a seed

1. Add the choice to the local New Game screen and seed CLI, and to the QuadM apworld if Archipelago seeds should offer it. Store the effective per-game value in the seed so reopening a slot or rebuilding a ROM reproduces it. For older seeds, use the recorded logic file and the 0.6.0 behavior above.
2. Apply options that change reachability or the pool **before filling**. Pass the same resolved settings to the AM2R link or Fusion ROM writer, live item delivery, hints, and spoiler generation wherever they consume that value.
3. Verify the affected boundaries in single-game, Multi-world Pool, and Shared Majors seeds. For AP support, compare the exported slot's values and placements with the local client's interpretation. For pickup quantities, starting items, or traps, also verify save/resume and reconnect behavior.

[Local seed generation](../src/randomize.cpp) · [Local CLI](../src/seedgen_main.cpp) · [Hub](../src/main.cpp) · [QuadM AP options](../apworld/quadm/options.py) · [QuadM AP generation and slot export](../apworld/quadm/__init__.py)
