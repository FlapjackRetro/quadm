# SPDX-License-Identifier: GPL-3.0-or-later
# The release puts this installer inside MapRandomizer. Supply an existing
# official archive to install the same files offline.
param(
    [string]$Destination = (Join-Path $PSScriptRoot 'patches\mosaic'),
    [string]$Archive
)
$ErrorActionPreference = 'Stop'
$Destination = [IO.Path]::GetFullPath($Destination)
$parent = Split-Path -Parent $Destination
$work = Join-Path $parent ('.mosaic-' + [guid]::NewGuid().ToString('N'))
$ready = Join-Path $Destination 'tilesets.bps'
if (Test-Path -LiteralPath $ready -PathType Leaf) { return }
$id = '21d91680-5b23-45eb-807a-c048fbe236ff'
$digest = '9BC7870187A3A07786155CCDDFD7346D68F89D30D50DA3215FCE58D18E42CAD8'
try {
    $payload = New-Item -ItemType Directory -Path (Join-Path $work 'patches') -Force
    if (!$Archive) {
        $Archive = Join-Path $work 'mosaic.tar.zst'
        Write-Host 'Downloading the Super Metroid base patches (about 6 MB)...'
        curl.exe --fail --location --connect-timeout 15 --max-time 180 --retry 2 --output $Archive "https://map-rando-artifacts.s3.us-west-004.backblazeb2.com/Mosaic/Mosaic-$id.tar.zstd"
        if ($LASTEXITCODE) { throw 'Could not download the MapRandomizer base patches. Check your connection and retry.' }
    }
    $sha = [Security.Cryptography.SHA256]::Create()
    $inputFile = [IO.File]::OpenRead((Resolve-Path -LiteralPath $Archive).Path)
    try { $actual = [BitConverter]::ToString($sha.ComputeHash($inputFile)).Replace('-', '') }
    finally { $inputFile.Dispose(); $sha.Dispose() }
    if ($actual -ne $digest) {
        throw 'The MapRandomizer base patch archive failed verification.'
    }
    tar.exe -xf $Archive -C $payload.FullName './tilesets.bps' './Base-*.bps'
    if ($LASTEXITCODE -or !(Test-Path (Join-Path $payload.FullName 'tilesets.bps'))) {
        throw 'Could not extract the MapRandomizer base patches.'
    }
    # Publish the verified set together, even when two instances start at once.
    try { [IO.Directory]::Move($payload.FullName, $Destination) }
    catch { if (!(Test-Path -LiteralPath $ready -PathType Leaf)) { throw } }
} finally {
    if ([IO.Path]::GetDirectoryName($work) -eq $parent -and (Test-Path -LiteralPath $work)) {
        Remove-Item -Recurse -Force -LiteralPath $work
    }
}
