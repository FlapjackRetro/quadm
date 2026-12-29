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
foreach ($name in 'visible-door-markers', 'cross-game-markers', 'offline-batches') {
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

# Pin four batches per upstream pool so seed generation stays offline and reproducible.
$pools = [ordered]@{
    small = @(
        '2BD442740EA0CDA383BBA0A05DD122F920C794279A227758BF4ACEA185F332E0'
        '9DAB8ED7CF019E0B27076AAB0814E4E5F4360E44EA54411DDF75D64597C7AF98'
        '8F02B4D2AE72A1C1503F6655853BE38DE99DCB854FE48EDAE643373AE62347D2'
        '21D747BBEDEF3B34632BBD203A72F620C4E82886BCC7FFA33FCEC516E6D1A102'
    )
    standard = @(
        '8034591B91B2B9C390AD6601E07D1D089A1D35D7A5436B4907F8C0AD93C6DC62'
        'C416DCB302B0BA55D397402679A6F447A82E40BE58D40716190B22832A72AE15'
        '8C2BE15406E3153F484967AB1755F390F473FD1C51667C55D053328DDA258081'
        '0837777084E33722988BCE4B7A2D1CEFB471F2717C7B664C04442FFB464FE859'
    )
    wild = @(
        '7E38D27FA352D20A16A710E6274424E2136AA8BE43B1AFEF762458ACFA45ABAB'
        '2D28AC86C1FAC9FA76DF285D50558E18D55DF54109D086B46744B72A6CBEB8D0'
        'D32726762166C74B58B1ED227CB01D0883FC51C43A9F2CFC1B8A99BC4DDC0F87'
        'A2FD1E7BD42FD7FB50F7ECF3F8E63D291FA8E4DA94F3A4915DDF7B6A2AB1497C'
    )
}
foreach ($layout in $pools.Keys) {
    $pool = Join-Path $upstream "maps/quadm-v119-$layout"
    New-Item -ItemType Directory -Force $pool | Out-Null
    $hashes = $pools[$layout]
    $files = for ($i = 0; $i -lt $hashes.Count; $i++) {
        $name = "maps-$i.avro"
        $file = Join-Path $pool $name
        if (!(Test-Path $file) -or (Get-FileHash $file).Hash -ne $hashes[$i]) {
            $url = "https://map-rando-artifacts.s3.us-west-004.backblazeb2.com/maps/v119-$layout-avro-100/$name"
            curl.exe --fail --location --retry 2 --output "$file.part" $url
            if ($LASTEXITCODE -or (Get-FileHash "$file.part").Hash -ne $hashes[$i]) {
                throw "$layout layout batch $name failed verification."
            }
            Move-Item -LiteralPath "$file.part" -Destination $file -Force
        }
        $name
    }
    @{ files = $files; maps_per_file = 100 } | ConvertTo-Json | Set-Content (Join-Path $pool 'manifest.json') -Encoding ascii
}

# Familiar has no upstream offline pool. Install QuadM's validated Fresh layouts.
$familiar = Join-Path $upstream 'maps/quadm-v124-familiar'
New-Item -ItemType Directory -Force $familiar | Out-Null
foreach ($file in 'maps-0.avro', 'manifest.json') {
    Copy-Item -LiteralPath (Join-Path $repo "tools/maprando/familiar/$file") -Destination $familiar -Force
}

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
    # Keep crate notices with the binary so the release machine doesn't need Cargo.
    $cargoDir = if ($env:CARGO_HOME) { $env:CARGO_HOME } else { Join-Path $env:USERPROFILE '.cargo' }
    $crates = cargo tree --locked --offline --manifest-path $manifest --edges normal --prefix none --format '{p}|{l}'
    if ($LASTEXITCODE) { throw 'Could not list the MapRandomizer runtime dependencies.' }
    $notices = foreach ($line in ($crates | Sort-Object -Unique)) {
        if ($line -notmatch '^([\w-]+) v([^ |]+)\|([^|]*?)$' -or $line.EndsWith(' (*)')) { continue }
        $crate, $ver, $license = $Matches[1], $Matches[2], $Matches[3]
        "$crate $ver ($license) - https://crates.io/crates/$crate/$ver"
        $dir = Get-Item "$cargoDir/registry/src/*/$crate-$ver" | Select-Object -First 1
        Get-ChildItem -LiteralPath $dir.FullName -File | Where-Object {
            $_.Name -match '^(LICENSE|LICENCE|COPYING|COPYRIGHT|NOTICE|UNLICENSE)([-._].*)?$'
        } | Sort-Object Name | ForEach-Object {
            $_.Name
            [IO.File]::ReadAllText($_.FullName)
        }
        ''
    }
    [IO.File]::WriteAllLines("$build/maprando-crate-notices.txt", [string[]]$notices)
    Copy-Item "$target/release/quadm-maprando.exe" "$build/quadm-maprando.exe" -Force
} finally {
    $env:Path = $oldPath
    $env:CARGO_HOME = $oldCargo
    $env:RUSTUP_HOME = $oldRustup
}
