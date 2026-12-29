// SPDX-License-Identifier: GPL-3.0-or-later
use anyhow::{Context, Result, ensure};
use maprando::map_repository::HttpMapRepository;
use maprando::map_settings::MapSettings;
use maprando::preset::PresetData;
use maprando::settings::{MapPreset, StartLocationMode};
use maprando_game::{GameData, Map};
use serde_json::{Value, json};
use std::{
    collections::BTreeMap,
    fs,
    io::ErrorKind,
    path::{Path, PathBuf},
    process::Command,
    time::{Duration, Instant},
};

pub const SOURCE: &str = "quadm-refresh-v1";
const FILE: &str = "pool-v1.json";
const GENERATOR: &str = "8babbcc07d66033cc14f4c7c18a53e32401c5a77";
const COUNT: usize = 16;
const LAYOUTS: [(&str, MapPreset); 4] = [
    ("Small", MapPreset::Small),
    ("Familiar", MapPreset::Familiar),
    ("Standard", MapPreset::Standard),
    ("Wild", MapPreset::Wild),
];

pub fn load(dir: &Path, layout: &str) -> Result<Option<Vec<Map>>> {
    let bytes = match fs::read(dir.join(FILE)) {
        Ok(bytes) => bytes,
        Err(e) if e.kind() == ErrorKind::NotFound => return Ok(None),
        Err(e) => return Err(e.into()),
    };
    let mut pools: BTreeMap<String, Vec<Map>> = serde_json::from_slice(&bytes)?;
    let maps = pools
        .remove(layout)
        .context("Layout missing from refreshed pool")?;
    ensure!(maps.len() == COUNT, "Incomplete refreshed map pool");
    Ok(Some(maps))
}

// The final rename is on the same filesystem and publishes all four layouts together.
struct Stage(PathBuf);
impl Drop for Stage {
    fn drop(&mut self) {
        let _ = fs::remove_dir_all(&self.0);
    }
}

fn worker(root: &Path, stage: &Path) -> Result<Duration> {
    let worker = root.join("tools/maprando/refresh_pool.py");
    let native = root.join("build/map-gen-runtime.json");
    let mut cmd;
    if native.is_file() {
        let cfg = super::read_json(&native)?;
        let path = |key: &str| {
            cfg[key]
                .as_str()
                .with_context(|| format!("Missing runtime path {key}"))
        };
        cmd = Command::new(path("python")?);
        cmd.current_dir(path("source")?)
            .arg("-u")
            .arg(worker)
            .arg(stage)
            .arg(path("model")?);
        if let Some(dir) = cfg["dll_dir"].as_str() {
            cmd.env("QUADM_MAP_GEN_DLL_DIR", dir);
        }
    } else {
        let image = format!("quadm-map-gen:{GENERATOR}");
        let inspect = Command::new("docker")
            .args(["image", "ls", "--quiet", &image])
            .output()
            .context("Start Docker with NVIDIA GPU support to refresh maps")?;
        ensure!(
            inspect.status.success(),
            "Start Docker with NVIDIA GPU support to refresh maps"
        );
        if inspect.stdout.is_empty() {
            println!("First setup: downloading GPU tools and model");
            let built = Command::new("docker")
                .args([
                    "build",
                    "--tag",
                    &image,
                    &format!("https://github.com/blkerby/map-gen.git#{GENERATOR}"),
                ])
                .status()?;
            ensure!(
                built.success(),
                "GPU image build failed; check Docker output"
            );
        }
        fs::copy(worker, stage.join("refresh_pool.py"))?;
        cmd = Command::new("docker");
        cmd.args([
            "run",
            "--rm",
            "--gpus",
            "all",
            "--volume",
            &format!("{}:/job", stage.display()),
            &image,
            "python",
            "-u",
            "/job/refresh_pool.py",
            "/job",
            "/workspace/models/model.safetensors",
        ]);
    }
    println!("Starting GPU. Allow several minutes.");
    let started = Instant::now();
    ensure!(
        cmd.status()?.success(),
        "GPU refresh failed; see the terminal for details"
    );
    Ok(started.elapsed())
}

pub fn refresh(root: &Path, dir: &Path) -> Result<()> {
    let root = root.canonicalize()?;
    fs::create_dir_all(dir)?;
    let dir = std::path::absolute(dir)?;
    let stage = dir.join(format!("work-{:016x}", rand::random::<u64>()));
    fs::create_dir(&stage)?;
    let stage = Stage(stage);
    let runtime_root = if root.join("MapRandomizer").is_dir() {
        root.as_path()
    } else {
        root.parent().context("Missing workspace")?
    };
    std::env::set_current_dir(runtime_root.join("MapRandomizer/rust"))?;
    let data = GameData::load(Path::new("."))?;
    let presets = PresetData::load(
        Path::new("data/tech_data.json"),
        Path::new("data/notable_data.json"),
        Path::new("data/presets"),
        &data,
    )?;
    // Use upstream's request encoder and response decoder without running an HTTP server.
    let codec = HttpMapRepository::new("localhost:5000", &presets.skill_presets)?;
    let mut settings = presets.default_preset;
    settings.start_location_settings.mode = StartLocationMode::Ship;
    settings.skill_assumption_settings = presets
        .skill_presets
        .iter()
        .find(|p| p.preset.as_deref() == Some("Basic"))
        .context("Missing Basic preset")?
        .clone();
    let mut requests = BTreeMap::new();
    for (name, preset) in LAYOUTS {
        settings.map_settings = MapSettings::from_preset(preset);
        let mut request = codec.batch_request(&settings)?;
        request["max_num_maps"] = json!(COUNT);
        requests.insert(name, request);
    }
    fs::write(
        stage.0.join("requests.json"),
        serde_json::to_vec(&requests)?,
    )?;
    let mut config = super::read_json(&root.join("tools/maprando/fresh-serving.json"))?;
    config["prefetch_capacity"] = json!(0);
    config["prefetch_max_queues"] = json!(0);
    fs::write(stage.0.join("serving.json"), serde_json::to_vec(&config)?)?;
    let duration = worker(&root, &stage.0)?;
    println!("Checking and saving 64 maps");
    let mut pools = BTreeMap::new();
    for (name, _) in LAYOUTS {
        let batches: Vec<Value> =
            serde_json::from_slice(&fs::read(stage.0.join(format!("{name}.json")))?)?;
        let mut maps = Vec::new();
        for batch in batches {
            maps.extend(HttpMapRepository::batch_maps(batch, &data)?);
        }
        ensure!(maps.len() == COUNT, "Incomplete {name} batch");
        pools.insert(name, maps);
    }
    let next = stage.0.join(FILE);
    fs::write(&next, serde_json::to_vec(&pools)?)?;
    fs::rename(next, dir.join(FILE)).context("Could not install the refreshed pools")?;
    // Timing is advisory and should never turn a successful refresh into a failure.
    let timing = stage.0.join("last-refresh-seconds");
    if fs::write(&timing, duration.as_secs().to_string()).is_ok() {
        let _ = fs::rename(timing, dir.join("last-refresh-seconds"));
    }
    println!("64 new SM maps ready");
    Ok(())
}
