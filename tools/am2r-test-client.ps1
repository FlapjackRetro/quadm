# Development-only stand-in for the Archipelago AM2R client.
#
# Multisquared won't start a new game until a client on 127.0.0.1:64197 sends it a
# "locations" placement. This sends a throwaway placement so a game can start:
#   - each major item location gets its own major (game IDs 0-14 are both slot and item),
#   - every other item location gets a Missile Tank (15),
#   - the 46 Metroid locations (310-355) get Metroids (19).
# It is NOT the vanilla layout. It then polls with empty "items" messages and prints
# every reply, so we can watch what the game reports.
#
# Protocol is from the AM2R apworld's Client.py: one JSON object per line each way;
# the client writes first and the game answers each line.
param(
    [int]$Port = 64197,
    [int]$MetroidsRequired = 41,
    [int]$IntervalMs = 1000
)
$ErrorActionPreference = "Stop"

$locations = @(0,2,3,4,5,6,7,8,9,10,11,12,13,14) + (50..60) + (100..112) + (150..163) +
             (200..215) + (250..259) + (300..309)
$pairs = @()
foreach ($loc in $locations) {
    $item = if ($loc -le 14) { $loc } else { 15 }
    $pairs += "`"$loc`":$item"
}
foreach ($loc in 310..355) { $pairs += "`"$loc`":19" }

# Wrong-warp destinations (only used by Wrong Warp traps, which this placement has none of).
$evil = @(129,236,237,243,244,245,351,357,358,380,381,385,391,392)
$rooms = @(21..393 | Where-Object { $evil -notcontains $_ } | Select-Object -First 100)

$locationsMsg = '{"cmd":"locations","items":{' + ($pairs -join ',') + '},"metroids":' +
                $MetroidsRequired + ',"trapseed":[' + ($rooms -join ',') + ']}'
$itemsMsg = '{"cmd":"items","items":[]}'

while ($true) {
    try {
        Write-Host "==> connecting to AM2R on 127.0.0.1:$Port (start AM2R if it isn't running)"
        $tcp = New-Object System.Net.Sockets.TcpClient
        $tcp.Connect("127.0.0.1", $Port)
        $stream = $tcp.GetStream()
        $stream.ReadTimeout = 5000
        $reader = New-Object System.IO.StreamReader($stream)
        $writer = New-Object System.IO.StreamWriter($stream)
        $writer.NewLine = "`n"
        $writer.AutoFlush = $true
        Write-Host "==> connected"
        $seedSent = $false
        $last = ""
        while ($true) {
            $msg = if ($seedSent) { $itemsMsg } else { $locationsMsg }
            $writer.WriteLine($msg)
            $reply = $reader.ReadLine()
            if ($null -eq $reply) { throw "AM2R closed the connection" }
            if ($reply -ne $last) {
                Write-Host ("[{0}] {1}" -f (Get-Date -Format "HH:mm:ss"), $reply)
                $last = $reply
            }
            $data = $reply | ConvertFrom-Json
            $seedSent = [int]$data.SeedReceived -eq 1
            Start-Sleep -Milliseconds $IntervalMs
        }
    } catch {
        Write-Host "    $($_.Exception.Message); retrying in 2s"
        if ($tcp) { $tcp.Close() }
        Start-Sleep -Seconds 2
    }
}
