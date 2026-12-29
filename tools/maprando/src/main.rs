// SPDX-License-Identifier: GPL-3.0-or-later
mod map_pool;
mod pickup_messages;
mod title;
use anyhow::{Context, Result, ensure};
use maprando::customize::{ControllerButton, ControllerConfig, CustomizeSettings, TileTheme};
use maprando::difficulty::{get_full_global, get_link_difficulty_length};
use maprando::map_repository::{
    HttpMapRepository, MapPoolConfig, MapPoolsConfig, MapRepository, PregeneratedMapRepository,
};
use maprando::patch::{Rom, apply_ips_patch, get_room_state_ptrs, make_rom_with_pickups, snes2pc};
use maprando::preset::PresetData;
use maprando::randomize::{
    Randomization, Randomizer, assign_map_areas, get_difficulty_tiers, get_objectives,
    randomize_doors,
};
use maprando::settings::{MapPreset, RandomizerSettings, StartLocationMode};
use maprando_game::{GameData, Item};
use rand::seq::SliceRandom;
use rand::{RngCore, SeedableRng};
use serde_json::{Value, json};
use std::{
    collections::{BTreeMap, BTreeSet},
    fs,
    path::Path,
};

const REVISION: &str = "dbeaac351c4e758970c51db5951c11ac9299ca4c";

fn read_json(path: &Path) -> Result<Value> {
    Ok(serde_json::from_slice(
        &fs::read(path).with_context(|| path.display().to_string())?,
    )?)
}

fn item_name(item: Item) -> Result<&'static str> {
    Ok(match item {
        Item::Nothing => "Nothing",
        Item::Bombs => "Bomb",
        Item::HiJump => "Hi-Jump Boots",
        Item::XRayScope => "X-Ray Scope",
        other => other
            .display_name()
            .context("Unexpected empty pickup in Normal progression")?,
    })
}

fn inventory_rule(inventory: &BTreeMap<String, usize>) -> Value {
    let terms: Vec<_> = inventory
        .iter()
        .map(|(name, count)| json!({"item":name, "count":count}))
        .collect();
    json!({"and":terms})
}

// Keep QuadM's existing check names for hint triggers, tracking and delivery.
fn generate(
    data: &mut GameData,
    seed: u64,
    skill: &str,
    progression: &str,
    addresses: &Value,
    options: &Value,
) -> Result<Value> {
    let mut presets = PresetData::load(
        Path::new("data/tech_data.json"),
        Path::new("data/notable_data.json"),
        Path::new("data/presets"),
        data,
    )?;
    let mut settings = presets.default_preset.clone();
    ensure!(
        matches!(
            skill,
            "Basic" | "Medium" | "Hard" | "Very Hard" | "Expert" | "Extreme"
        ),
        "Unsupported skill preset: {skill}"
    );
    settings.skill_assumption_settings = serde_json::from_value(read_json(
        &Path::new("data/presets/skill-assumptions").join(format!("{skill}.json")),
    )?)?;
    ensure!(
        matches!(progression, "Normal" | "Tricky" | "Technical" | "Challenge"),
        "Unsupported progression preset: {progression}"
    );
    settings.item_progression_settings = serde_json::from_value(read_json(
        &Path::new("data/presets/item-progression").join(format!("{progression}.json")),
    )?)?;
    let layout = options["layout"].as_str().unwrap_or("Vanilla");
    let (preset, pool) = match layout {
        "Vanilla" => (MapPreset::Vanilla, "vanilla"),
        "Small" => (MapPreset::Small, "quadm-v119-small"),
        "Familiar" => (MapPreset::Familiar, "quadm-v124-familiar"),
        "Standard" => (MapPreset::Standard, "quadm-v119-standard"),
        "Wild" => (MapPreset::Wild, "quadm-v119-wild"),
        other => anyhow::bail!("Unsupported map layout: {other}"),
    };
    let shuffled = preset != MapPreset::Vanilla;
    let fresh = match options["source"].as_str().unwrap_or("Local") {
        "Fresh" => true,
        "Local" => false,
        other => anyhow::bail!("Unsupported map source: {other}"),
    };
    ensure!(!fresh || shuffled, "Fresh maps require a shuffled layout");
    if shuffled {
        // Upstream v119 pool area indices acquire their final names during generation.
        // Familiar is already labeled by Fresh. Preserve existing Small seed generation.
        if !fresh && matches!(preset, MapPreset::Standard | MapPreset::Wild) {
            presets.map_pool_presets.insert(preset, pool.into());
            presets.fresh_map_generation = false;
        }
        settings.map_settings = presets.map_settings_from_preset(preset);
        settings.map_settings.source = if fresh { "Fresh" } else { pool }.into();
    } else {
        settings.map_settings.preset = Some(MapPreset::Vanilla);
        settings.map_settings.source = "vanilla".into();
        settings.map_settings.area_assignment = None;
    }
    settings.quality_of_life_settings = presets
        .quality_of_life_presets
        .iter()
        .find(|p| p.preset.as_deref() == options["quality"].as_str())
        .context("Unknown quality-of-life preset")?
        .clone();
    settings.objective_settings = presets
        .objective_presets
        .iter()
        .find(|p| p.preset.as_deref() == options["objectives"].as_str())
        .context("Unknown objectives preset")?
        .clone();
    settings.doors_settings = presets
        .doors_presets
        .iter()
        .find(|p| p.preset.as_deref() == options["doors"].as_str())
        .context("Unknown doors preset")?
        .clone();
    settings.start_location_settings.mode = match options["start"].as_str() {
        Some("Ship") => StartLocationMode::Ship,
        Some("Random") => StartLocationMode::Random,
        _ => anyhow::bail!("Unknown start location"),
    };
    settings.save_animals = serde_json::from_value(options["animals"].clone())?;
    ensure!(
        settings.version == 124,
        "Expected pinned MapRandomizer settings v124"
    );
    let full = get_full_global(data);
    data.make_links_data(&|link, game| get_link_difficulty_length(link, game, &presets, &full));
    let tiers = get_difficulty_tiers(
        &settings,
        &presets.difficulty_tiers,
        data,
        &presets.tech_by_difficulty["Implicit"],
        &presets.notables_by_difficulty["Implicit"],
    );
    let mut rng = rand::rngs::StdRng::seed_from_u64(seed);
    // Basic + Ship can be impossible on a particular shuffled layout. Try other
    // layouts as well as other doors and item placements.
    const FRESH_SERVER: &str = "127.0.0.1:5000";
    let repository: Option<Box<dyn MapRepository>> = if fresh {
        Some(Box::new(HttpMapRepository::new(
            FRESH_SERVER,
            &presets.skill_presets,
        )?))
    } else if shuffled {
        Some(Box::new(
            PregeneratedMapRepository::new(&MapPoolsConfig {
                preset_fallbacks: BTreeMap::new(),
                pools: vec![MapPoolConfig {
                    name: pool.into(),
                    display_name: layout.into(),
                    base_url: None,
                    small_map: preset == MapPreset::Small,
                }],
            })
            .with_context(|| {
                format!("{layout} map pool unavailable; run scripts/build-maprando.ps1")
            })?,
        ))
    } else {
        None
    };
    // A pool read supplies many maps. Fresh returns one candidate per request.
    let (batch_limit, attempts_per_map) = match (shuffled, fresh) {
        (_, true) => (32, 32),
        (true, false) => (4, 8),
        (false, false) => (1, 256),
    };
    let mut personal = if shuffled && !fresh {
        if let Some(dir) = options["pool_dir"].as_str() {
            map_pool::load(Path::new(dir), layout)?
        } else {
            None
        }
    } else {
        None
    };
    let personal_batches = usize::from(personal.is_some());
    let bundled_settings = settings.map_settings.clone();
    let (mut plan, spoiler) = 'placement: {
        for batch in 0..batch_limit + personal_batches {
            let maps = if let Some(mut maps) = personal.take() {
                settings.map_settings = maprando::map_settings::MapSettings::from_preset(preset);
                settings.map_settings.source = map_pool::SOURCE.into();
                maps.shuffle(&mut rng);
                maps
            } else {
                settings.map_settings = bundled_settings.clone();
                let batch_seed = (seed as usize).wrapping_add(batch - personal_batches);
                match &repository {
                    Some(repo) => match repo.get_map_batch(batch_seed, &settings, data) {
                        Ok(maps) => maps,
                        // The pinned HTTP client reports an empty GPU batch as an error.
                        Err(e)
                            if fresh
                                && e.to_string()
                                    == "Map generation server returned no valid maps" =>
                        {
                            continue;
                        }
                        Err(e) if fresh => anyhow::bail!(
                            "Fresh generator at {FRESH_SERVER}: {e:#}. Run scripts/start-fresh-maps.ps1 or choose Local."
                        ),
                        Err(e) => return Err(e),
                    },
                    None => vec![serde_json::from_value(read_json(Path::new(
                        "../maps/vanilla/vanilla_map.json",
                    ))?)?],
                }
            };
            for mut map in maps {
                if shuffled && !assign_map_areas(&mut map, &settings, rng.next_u32() as usize, data)
                {
                    continue;
                }
                // A personal batch is much smaller than a bundled pool. Try more
                // door and item placements before discarding one of its layouts.
                let attempts = if batch < personal_batches {
                    32
                } else {
                    attempts_per_map
                };
                for attempt in 1..=attempts {
                    let objectives = get_objectives(&settings, Some(&map), data, &mut rng);
                    let doors = randomize_doors(
                        data,
                        &map,
                        &settings,
                        &objectives,
                        rng.next_u32() as usize,
                    );
                    let randomizer = Randomizer::new(
                        &map,
                        &doors,
                        objectives,
                        &settings,
                        &tiers,
                        data,
                        &data.base_links_data,
                        &mut rng,
                    );
                    if let Ok(result) = randomizer.randomize(
                        attempt,
                        rng.next_u32() as usize,
                        seed as u32 as usize,
                        false,
                    ) {
                        break 'placement result;
                    }
                }
            }
        }
        anyhow::bail!(
            "MapRandomizer exhausted placement attempts for {skill} / {progression} / {}",
            settings.map_settings.label()
        )
    };
    // The web generator includes wall-clock time in this display name.
    // QuadM regenerates seeds offline; identify this placement deterministically.
    plan.seed_name = format!("QM{:08X}", plan.seed);
    let mut locations = json!({});
    let mut placements = json!({});
    let mut pool = BTreeMap::<String, usize>::new();
    let mut acquired = BTreeMap::<String, usize>::new();
    let mut gates = BTreeMap::new();
    let mut spheres = vec![];
    let mut helpers = json!({});
    // All cross-game checks use the generated route's inventory gates from this origin.
    let origin = if plan.start_location.name == "Ship" {
        "Landing Site"
    } else {
        &plan.start_location.name
    };
    let mut regions = json!({(origin): {"exits": []}});
    let mut goal = None;
    for step in spoiler.summary {
        let gate = format!("MapRando step {}", step.step);
        helpers[&gate] = inventory_rule(&acquired);
        let mut sphere = vec![];
        for check in step.items {
            let node = (check.location.room_id, check.location.node_id);
            let pointer = data.node_ptr_map[&node];
            let record = &addresses[pointer.to_string()];
            let name = record["name"].as_str().context("Unmapped MapRando PLM")?;
            let item: Item = serde_json::from_value(json!(check.item))?;
            let label = item_name(item)?;
            ensure!(
                gates.insert(node, gate.clone()).is_none(),
                "Duplicate check in MapRandomizer route"
            );
            *acquired.entry(label.into()).or_default() += 1;
            sphere.push(format!("m3:{name}"));
        }
        if step
            .flags
            .iter()
            .any(|flag| serde_json::to_value(flag).unwrap()["flag"] == "f_DefeatedMotherBrain")
        {
            goal = Some(gate);
        }
        if !sphere.is_empty() {
            spheres.push(sphere);
        }
    }
    // The spoiler only lists pickups used in progression. The rest are accessible
    // with the final traversal inventory and must never gate that inventory.
    let last = "Final inventory";
    let mut tail = vec![];
    for (i, loc) in spoiler.all_items.iter().enumerate() {
        let key = (loc.location.room_id, loc.location.node_id);
        ensure!(key == data.item_locations[i], "MapRando item order changed");
        if !plan.map.room_mask[data.room_idx_by_id[&key.0]] {
            ensure!(
                plan.item_placement[i] == Item::Nothing,
                "Item placed in an omitted room"
            );
            continue;
        }
        let record = &addresses[data.node_ptr_map[&key].to_string()];
        let name = record["name"]
            .as_str()
            .context("Unmapped MapRandomizer PLM")?;
        ensure!(
            record["maprando_room_id"].as_u64() == Some(key.0 as u64)
                && record["maprando_node_id"].as_u64() == Some(key.1 as u64),
            "Pickup identity disagrees with the room table at {name}"
        );
        let area = &loc.location.area;
        if regions.get(area).is_none() {
            regions[area] = json!({"hint":area,"exits":[]});
            regions[origin]["exits"]
                .as_array_mut()
                .unwrap()
                .push(json!({"name":area,"to":area,"rule":true}));
        }
        let label = item_name(plan.item_placement[i])?;
        let gate = gates.get(&key).map(String::as_str).unwrap_or(last);
        locations[name] = json!({"region":area,"id":record["id"],"rule":{"helper":gate}});
        if gate == last {
            locations[name]["excluded"] = json!(true);
            tail.push(format!("m3:{name}"));
        }
        placements[name] = json!({"game":"m3","item":label});
        *pool.entry(label.into()).or_default() += 1;
    }
    ensure!(
        placements.as_object().unwrap().len()
            == data
                .item_locations
                .iter()
                .filter(|(room, _)| plan.map.room_mask[data.room_idx_by_id[room]])
                .count(),
        "Exported check count differs from physical pickups"
    );
    if !tail.is_empty() {
        helpers[last] = inventory_rule(&acquired);
        spheres.push(tail);
    }
    locations["Mother Brain"] = json!({"id":null,"event":"Mother Brain","region":origin,"rule":{"helper":goal.context("No Mother Brain traversal")?}});
    let logic = json!({"format":1,"game":"m3","title":"Super Metroid","source":{"world_version":"MapRandomizer v124"},
            "start":{"region":origin,"inventory":[]},"goal":{"item":"Mother Brain"},
            "items":{"pool":pool},"helpers":helpers,"regions":regions,"locations":locations});
    Ok(
        json!({"revision":REVISION, "plan":plan, "settings":settings, "logic":logic, "placements":placements, "spheres":spheres}),
    )
}

// Reuse the three upstream item containers reserved for collectible wall jump.
// This profile uses vanilla wall jump. Keep the room flag, sound and shot-block
// behaviour, then jump past the equipment grant. Native SM pickups stay native.
fn install_quadm_pickup(rom: &mut Rom) -> Result<()> {
    let base = snes2pc(0x84f000);
    let size = 0xe2;
    ensure!(
        rom.data[base..base + size].iter().all(|v| *v == 0xff),
        "MapRando collectible PLM space is occupied"
    );
    let mut donor = rom.clone();
    apply_ips_patch(&mut donor, Path::new("../patches/ips/walljump_plm.ips"))?;
    let mut plm = donor.data[base..base + size].to_vec();
    for start in [0x31, 0x6a, 0xa9] {
        ensure!(
            plm[start..start + 5] == [0xb6, 0xf0, 0x00, 0x04, 0x1e],
            "Unexpected MapRando equipment grant"
        );
        // The replacement instruction consumes the same three argument bytes.
        plm[start..start + 2].copy_from_slice(&0xf140u16.to_le_bytes());
    }
    rom.write_n(base, &plm)?;
    // A steady Q marks an item for another game. The PLM reads two frames of
    // four 8x8 tiles from the unused wall-jump sprite in this profile.
    let rows = [
        0x0000u16, 0x1ff8, 0x3ffc, 0x700e, 0x6006, 0x6006, 0x6006, 0x6006, 0x6006, 0x60c6, 0x61e6,
        0x70fe, 0x3ffc, 0x1ffe, 0x0006, 0x0000,
    ];
    let mut gfx = [0u8; 256];
    for frame in 0..2 {
        for (y, row) in rows.iter().enumerate() {
            for x_tile in 0..2 {
                let bits = (row >> (8 * (1 - x_tile))) as u8;
                let off = frame * 128 + (y / 8 * 2 + x_tile) * 32 + y % 8 * 2;
                // Palette row 1: index 12 is white and 13 is gold.
                gfx[off + 16] = bits;
                gfx[off + 17] = bits;
                if y >= 10 {
                    gfx[off] = bits;
                }
            }
        }
    }
    rom.write_n(snes2pc(0x899100), &gfx)
}

fn update_checksum(rom: &mut Rom) -> Result<()> {
    // The header's checksum and complement always contribute a total of 510.
    let sum = rom
        .data
        .iter()
        .fold(0u16, |sum, &v| sum.wrapping_add(v as u16));
    rom.write_u16(0x7fdc, (!sum) as isize)?;
    rom.write_u16(0x7fde, sum as isize)
}

// A PLM's check bit is shared across room states. Record all the tilesets in which
// the foreign item can appear, including states with a separate copy of the PLM.
fn foreign_tilesets(rom: &Rom, data: &GameData) -> Result<BTreeMap<isize, BTreeSet<isize>>> {
    let mut sets = BTreeMap::<_, BTreeSet<_>>::new();
    for room in &data.room_geometry {
        for ptr in [Some(room.rom_address), room.twin_rom_address]
            .into_iter()
            .flatten()
        {
            for (_, state) in get_room_state_ptrs(rom, ptr)? {
                let set = rom.read_u8(state + 3)?;
                let mut plm = 0x70000 + rom.read_u16(state + 20)? as usize;
                loop {
                    match rom.read_u16(plm)? {
                        0 => break,
                        0xf000 | 0xf004 | 0xf008 => {
                            sets.entry(rom.read_u16(plm + 4)?).or_default().insert(set);
                        }
                        _ => {}
                    }
                    plm += 6;
                }
            }
        }
    }
    Ok(sets)
}

// SM draws foreign pickups using the native marker class for their owner and item.
fn foreign_marker(owner: &str, item: &str) -> Item {
    match (owner, item) {
        ("none", _) | ("m2", "Metroid" | "Metroid DNA") | ("m4", "Infant Metroid") => Item::Nothing,
        (_, "Missile" | "Missile Tank") => Item::Missile,
        (_, "Energy Tank") => Item::ETank,
        (_, "Reserve Tank") => Item::ReserveTank,
        ("m2", "Super Missile") | (_, "Super Missile Tank") => Item::Super,
        (_, "Power Bomb" | "Power Bomb Tank") => Item::PowerBomb,
        // Equipment, keycards and data upgrades are unique. In particular,
        // Fusion's Super Missile unlocks an ability rather than adding ammo.
        _ => Item::WallJump,
    }
}

#[cfg(test)]
mod marker_tests {
    use super::*;

    #[test]
    fn owner_and_item_determine_the_marker() {
        for (owner, item, expected) in [
            ("m1", "Long Beam", Item::WallJump),
            ("m1", "Power Grip", Item::WallJump),
            ("m2", "Spider Ball", Item::WallJump),
            ("m1", "Super Missile Tank", Item::Super),
            ("m2", "Super Missile", Item::Super),
            ("m4", "Super Missile", Item::WallJump),
            ("m4", "Power Bomb Tank", Item::PowerBomb),
            ("m4", "Power Bomb Data", Item::WallJump),
            ("m4", "Missile Tank", Item::Missile),
            ("m4", "Missile Data", Item::WallJump),
            ("m4", "Ice Missile", Item::WallJump),
            ("m4", "Diffusion Missile", Item::WallJump),
            ("m4", "Level 4 Keycard", Item::WallJump),
            ("m2", "Energy Tank", Item::ETank),
            ("m2", "Metroid", Item::Nothing),
            ("m2", "Metroid DNA", Item::Nothing),
            ("m4", "Infant Metroid", Item::Nothing),
            ("none", "Nothing", Item::Nothing),
        ] {
            assert_eq!(foreign_marker(owner, item), expected, "{owner}: {item}");
        }
    }
}

fn main() -> Result<()> {
    let args: Vec<_> = std::env::args_os().collect();
    if args.get(1).is_some_and(|op| op == "refresh-pools") {
        ensure!(
            args.len() == 4,
            "Expected QuadM root and map pool directory"
        );
        if let Err(error) = map_pool::refresh(Path::new(&args[2]), Path::new(&args[3])) {
            eprintln!("Refresh failed: {error}");
            std::process::exit(1);
        }
        return Ok(());
    }
    ensure!(
        args.len() == 8,
        "Expected data directory, work directory, address table, operation, seed, skill and progression"
    );
    let work = Path::new(&args[2]);
    let addresses = read_json(Path::new(&args[3]))?;
    std::env::set_current_dir(&args[1])?;
    let mut data = GameData::load(Path::new("."))?;
    if args[4] == "generate" {
        let seed = u64::from_str_radix(args[5].to_str().context("Invalid seed")?, 16)?;
        let result = generate(
            &mut data,
            seed,
            args[6].to_str().context("Invalid skill")?,
            args[7].to_str().context("Invalid progression")?,
            &addresses,
            &read_json(&work.join("options.json"))?,
        )?;
        fs::write(work.join("result.json"), serde_json::to_vec(&result)?)?;
    } else {
        ensure!(args[4] == "patch", "Unknown operation");
        #[cfg(windows)]
        {
            let installer = Path::new("../install-maprando-base.ps1");
            if installer.is_file() && !Path::new("../patches/mosaic/tilesets.bps").is_file() {
                let status = std::process::Command::new("powershell.exe")
                    .args(["-NoProfile", "-NonInteractive", "-ExecutionPolicy", "Bypass", "-File"])
                    .arg(installer)
                    .status()
                    .context("Starting the MapRandomizer base patch installer")?;
                ensure!(status.success(), "Base patch setup failed. Run MapRandomizer/install-maprando-base.ps1 to retry.");
            }
        }
        let seed = read_json(&work.join("game.json"))?;
        ensure!(
            seed["maprando"]["revision"] == REVISION,
            "MapRandomizer revision differs from the one stored in this seed"
        );
        let mut plan: Randomization = serde_json::from_value(seed["maprando"]["plan"].clone())?;
        let settings: RandomizerSettings =
            serde_json::from_value(seed["maprando"]["settings"].clone())?;
        ensure!(
            settings.version == 124
                && (settings.map_settings.is_vanilla()
                    || matches!(
                        settings.map_settings.source.as_str(),
                        map_pool::SOURCE
                            | "Fresh"
                            | "quadm-v119-small"
                            | "quadm-v124-familiar"
                            | "quadm-v119-standard"
                            | "quadm-v119-wild"
                    )),
            "Incompatible MapRandomizer seed"
        );
        if let Some(rows) = seed["credits"].as_object() {
            for info in &mut plan.essential_spoiler_data.item_spoiler_info {
                if let Some(row) = rows.get(item_name(info.item)?) {
                    info.step = row["step"].as_u64().map(|n| n as usize);
                    info.area = row["area"].as_str().map(str::to_owned);
                } else {
                    info.step = None;
                    info.area = None;
                }
            }
        }
        let mut foreign = false;
        let mut pickups = Vec::with_capacity(data.item_locations.len());
        ensure!(
            plan.item_placement.len() == data.item_locations.len(),
            "Incomplete MapRandomizer item plan"
        );
        for (i, loc) in data.item_locations.iter().enumerate() {
            if plan.map.room_mask.get(data.room_idx_by_id[&loc.0]) == Some(&false) {
                ensure!(
                    plan.item_placement[i] == Item::Nothing,
                    "Omitted room contains a pickup"
                );
                pickups.push(Item::Nothing);
                continue;
            }
            let key = data.node_ptr_map[loc].to_string();
            let name = addresses[&key]["name"].as_str().context("Missing check")?;
            let p = &seed["placements"][name];
            ensure!(p.is_object(), "Missing placement at {name}");
            let owner = p["game"].as_str().context("Missing pickup owner")?;
            let item = p["item"].as_str().context("Missing pickup item")?;
            if owner == "m3" && item == "Nothing" {
                plan.item_placement[i] = Item::Nothing;
                pickups.push(Item::Nothing);
            } else if owner != "m3" {
                foreign = true;
                plan.item_placement[i] = foreign_marker(owner, item);
                pickups.push(Item::WallJump);
            } else {
                let native = (0..=20)
                    .map(|i| Item::try_from(i as usize).unwrap())
                    .find(|i| item_name(*i).ok() == Some(item))
                    .context("Unknown SM item")?;
                plan.item_placement[i] = native;
                pickups.push(native);
            }
        }
        let customize = CustomizeSettings {
            samus_sprite: None,
            tile_theme: TileTheme::Vanilla,
            // An empty quick-reload binding disables the shortcut in the ROM.
            controller_config: ControllerConfig {
                quick_reload_buttons: vec![
                    ControllerButton::L,
                    ControllerButton::R,
                    ControllerButton::Select,
                    ControllerButton::Start,
                ],
                ..Default::default()
            },
            ..Default::default()
        };
        let mut rom = Rom::load(&work.join("input.sfc"))?;
        rom.data.resize(0x400000, 0);
        let mut output = make_rom_with_pickups(
            &rom,
            &settings,
            &customize,
            &plan,
            &data,
            &[],
            &[],
            &pickups,
        )?;
        title::install(&rom, &mut output)?;
        let tilesets = if foreign {
            install_quadm_pickup(&mut output)?;
            pickup_messages::install(&mut output, &seed)?;
            foreign_tilesets(&output, &data)?
        } else {
            BTreeMap::new()
        };
        fs::write(work.join("tilesets.json"), serde_json::to_vec(&tilesets)?)?;
        update_checksum(&mut output)?;
        output.save(&work.join("output.sfc"))?;
    }
    Ok(())
}
