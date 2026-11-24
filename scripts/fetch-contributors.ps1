# SPDX-License-Identifier: GPL-3.0-or-later
# Pulls the contributor lists for the credits roll (docs/TODO.md, "Credits roll") from GitHub's API
# into data/credits/contributors-raw.tsv: section, source, repo, name, commits. A raw list to edit
# from, not the credits themselves (people who never committed, such as artists and testers, come
# from each project's own credits).
#
#   powershell -ExecutionPolicy Bypass -File scripts\fetch-contributors.ps1
#
# Unauthenticated, GitHub allows 60 requests an hour. Set GITHUB_TOKEN (any token; no scopes
# needed; `gh auth token` prints one) to lift that. A run keeps the sources an earlier run already
# fetched and fetches only the rest (failed or empty ones); -All fetches everything again.
param([switch]$All)
$ErrorActionPreference = "Stop"
$Root = Split-Path -Parent $PSScriptRoot
$OutDir = Join-Path $Root "data\credits"
$Out = Join-Path $OutDir "contributors-raw.tsv"

# section, source, repo, path (only commits touching this path count: for forks of a bigger repo;
# a * in its last part matches a folder's name, any case)
$sources = @(
    @("METROID: ZERO MISSION", "MZM apworld", "lilDavid/Archipelago-Metroid-Zero-Mission", ""),
    @("METROID: ZERO MISSION", "MZM PopTracker pack", "ladybunne/MetroidZeroMission_PopTrackerPack", ""),
    @("METROID: ZERO MISSION", "MZM disassembly", "metroidret/mzm", ""),
    @("AM2R", "AM2R apworld", "Ehseezed/Archipelago-Integration", "worlds/*am2r*"),   # a fork of Archipelago
    @("AM2R", "AM2R Community Updates (patch data)", "AM2R-Community-Developers/AM2R-Autopatcher-Windows", ""),
    @("AM2R", "AM2R Multisquared", "rm-steele/AM2R-Multisquared", ""),
    @("AM2R", "AM2R PopTracker pack", "Ehseezed/AM2R-Tracker", ""),
    @("SUPER METROID", "VARIA Randomizer", "theonlydude/RandomMetroidSolver", ""),
    @("SUPER METROID", "SM PopTracker pack", "Cyb3RGER/sm_ap_tracker", ""),
    @("SUPER METROID", "SM port", "snesrev/sm", ""),
    @("SUPER METROID", "SM disassembly", "InsaneFirebat/sm_disassembly", ""),
    @("SUPER METROID", "SM disassembly", "strager/supermetroid", ""),
    @("METROID FUSION", "Fusion apworld", "StalledStorm/ArchipelagoMine", "worlds/metroidfusion"),
    @("METROID FUSION", "MARS patcher", "MetroidAdvRandomizerSystem/mars-patcher", ""),
    @("METROID FUSION", "Fusion PopTracker pack", "RunInAWeek/Metroid-Fusion-AP-Tracker", ""),
    @("METROID FUSION", "Fusion disassembly", "metroidret/mf", "")
)

$headers = @{ "User-Agent" = "QuadM-credits"; "Accept" = "application/vnd.github+json" }
if ($env:GITHUB_TOKEN) { $headers["Authorization"] = "Bearer $env:GITHUB_TOKEN" }
function Get-Api([string]$url) {
    Invoke-RestMethod -Uri "https://api.github.com/$url" -Headers $headers
}
# Windows PowerShell 5.1 hands a JSON array back as one object: spread it into its items.
function Get-ApiList([string]$url) {
    $r = Get-Api $url
    $items = New-Object System.Collections.ArrayList
    foreach ($x in $r) { [void]$items.Add($x) }
    return ,$items
}

$rows = @("section`tsource`trepo`tname`tcommits")
$notes = @()
# rows an earlier run got, by source and repo (not its errors)
$kept = @{}
if (-not $All -and (Test-Path $Out)) {
    foreach ($line in (Get-Content $Out | Select-Object -Skip 1)) {
        $f = $line -split "`t"
        if ($f.Count -ge 4 -and -not $f[3].StartsWith("ERROR")) {
            $key = "$($f[1])|$($f[2])"
            if (-not $kept.ContainsKey($key)) { $kept[$key] = @() }
            $kept[$key] += $line
        }
    }
}
foreach ($s in $sources) {
    $section = $s[0]; $label = $s[1]; $repo = $s[2]; $path = $s[3]
    if ($kept.ContainsKey("$label|$repo")) {
        $rows += $kept["$label|$repo"]
        Write-Host "==> $label ($repo): kept from the last run"
        continue
    }
    Write-Host "==> $label ($repo$(if ($path) { " $path" }))"
    try {
        $meta = Get-Api "repos/$repo"
        if ($meta.fork -and -not $path) {
            $notes += "$repo is a fork of $($meta.parent.full_name): its list includes the parent's contributors"
        }
        if ($path.Contains("*")) {   # find the folder: e.g. worlds/*am2r*
            $parent = Split-Path $path -Parent
            $pattern = Split-Path $path -Leaf
            $dir = (Get-ApiList "repos/$repo/contents/$($parent -replace '\\', '/')") |
                Where-Object { $_.type -eq "dir" -and $_.name -like $pattern } | Select-Object -First 1
            if (-not $dir) { throw "no folder matching $path" }
            $path = $dir.path
            Write-Host "    folder: $path"
        }
        $counts = [ordered]@{}
        $page = 1
        while ($true) {
            if ($path) {
                $batch = (Get-ApiList "repos/$repo/commits?path=$path&per_page=100&page=$page")
                foreach ($c in $batch) {
                    $n = if ($c.author.login) { $c.author.login } else { $c.commit.author.name }
                    $counts[$n] = 1 + [int]$counts[$n]
                }
            } else {
                $batch = (Get-ApiList "repos/$repo/contributors?per_page=100&anon=1&page=$page")
                foreach ($c in $batch) {
                    $n = if ($c.login) { $c.login } else { "$($c.name) (no GitHub account)" }
                    $counts[$n] = [int]$counts[$n] + [int]$c.contributions
                }
            }
            if ($batch.Count -lt 100) { break }
            $page++
        }
        foreach ($k in ($counts.Keys | Sort-Object { -$counts[$_] })) {
            $rows += "$section`t$label`t$repo`t$k`t$($counts[$k])"
        }
        Write-Host "    $($counts.Count) contributors"
    } catch {
        $msg = $_.Exception.Message
        $rows += "$section`t$label`t$repo`tERROR: $msg`t"
        $notes += "${repo}: $msg"
        Write-Warning "    $msg"
    }
}

New-Item -ItemType Directory -Force -Path $OutDir | Out-Null
[IO.File]::WriteAllLines($Out, [string[]]$rows)
Write-Host "==> wrote $Out ($($rows.Count - 1) rows)"
if ($notes) {
    Write-Host "Notes:"
    $notes | ForEach-Object { Write-Host "  - $_" }
}
