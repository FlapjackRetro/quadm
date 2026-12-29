# Build the native backend for the local Super Metroid experiment.
[CmdletBinding()]
param()
$ErrorActionPreference = 'Stop'
$repo = Split-Path $PSScriptRoot -Parent
$upstream = Join-Path (Split-Path $repo -Parent) 'MapRandomizer'
$revision = 'dbeaac351c4e758970c51db5951c11ac9299ca4c'
$mosaicId = '21d91680-5b23-45eb-807a-c048fbe236ff'

if ((git -C $upstream rev-parse HEAD) -ne $revision) {
    throw "The sibling MapRandomizer checkout must be at $revision for this build."
}
git -C $upstream submodule update --init --depth 1 -- sm-json-data rust/lznint
if ($LASTEXITCODE) { throw 'MapRandomizer submodule setup failed.' }

# Apply QuadM's patches to the pinned checkout, including on repeat builds.
foreach ($name in 'visible-door-markers', 'cross-game-markers') {
    $patch = Join-Path $repo "tools/maprando/$name.patch"
    git -C $upstream apply --reverse --check --quiet $patch
    if ($LASTEXITCODE) {
        git -C $upstream apply $patch
        if ($LASTEXITCODE) { throw "Could not apply QuadM patch $name." }
    }
}

$build = Join-Path $repo 'build'
New-Item -ItemType Directory -Force $build | Out-Null
$mosaic = Join-Path $upstream 'patches/mosaic'
$archive = Join-Path $build 'maprando-mosaic.tar.zst'
$digest = '9BC7870187A3A07786155CCDDFD7346D68F89D30D50DA3215FCE58D18E42CAD8'
if (!(Test-Path $archive) -or (Get-FileHash $archive -Algorithm SHA256).Hash -ne $digest) {
    $url = "https://map-rando-artifacts.s3.us-west-004.backblazeb2.com/Mosaic/Mosaic-$mosaicId.tar.zstd"
    curl.exe --fail --location --retry 2 --output "$archive.part" $url
    if ($LASTEXITCODE -or (Get-FileHash "$archive.part" -Algorithm SHA256).Hash -ne $digest) {
        throw 'Mosaic download failed verification.'
    }
    Move-Item -LiteralPath "$archive.part" -Destination $archive -Force
}
New-Item -ItemType Directory -Force $mosaic | Out-Null
tar.exe -xf $archive -C $mosaic './tilesets.bps' './Base-*.bps'
if ($LASTEXITCODE) { throw 'Could not extract the vanilla Mosaic patches.' }

$manifest = Join-Path $repo 'tools/maprando/Cargo.toml'
$target = Join-Path $build 'maprando-target'
# Also support a workspace-local rustup installation.
$oldPath = $env:Path
$oldCargo = $env:CARGO_HOME
$oldRustup = $env:RUSTUP_HOME
try {
    if (Test-Path "$build/cargo/bin/cargo.exe") {
        $env:CARGO_HOME = "$build/cargo"
        $env:RUSTUP_HOME = "$build/rustup"
        $env:Path = "$build/cargo/bin;$env:Path"
    }
    if (Test-Path 'C:/msys64/ucrt64/bin/gcc.exe') { $env:Path = "C:/msys64/ucrt64/bin;$env:Path" }
    cargo build --locked --release --manifest-path $manifest --target-dir $target
    if ($LASTEXITCODE) { throw 'MapRandomizer compilation failed.' }
    Copy-Item "$target/release/quadm-maprando.exe" "$build/quadm-maprando.exe" -Force
} finally {
    $env:Path = $oldPath
    $env:CARGO_HOME = $oldCargo
    $env:RUSTUP_HOME = $oldRustup
}
