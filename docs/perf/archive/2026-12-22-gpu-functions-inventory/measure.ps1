# Inventory measure on one lane (caller holds the lock): bench scenes city/gpu/exports at --scale 2, uncapped,
# $Runs alternating FPS runs, one --packet-stats counters run a scene; then the capture replays (--bench --scale 2),
# $Runs alternating, then one ANY360_DRAW_TIMING run a capture.
param([ValidateSet('A', 'B')][string]$Lane, [int]$Runs = 5, [string]$Out = 'F:\Crackdown\scratch\gpu-inventory\raw',
      [switch]$SkipBench, [switch]$SkipReplays, [string[]]$Captures = @(), [int]$Scale = 2, [string]$Suffix = '')
$ErrorActionPreference = 'Continue'
$bin = 'F:\Any360\any360-gpuinv\out\bench'
$bench = Get-ChildItem $bin -Recurse -Filter any360_bench.exe | Select-Object -First 1 -ExpandProperty FullName
$replay = Get-ChildItem $bin -Recurse -Filter gfx_replay.exe | Select-Object -First 1 -ExpandProperty FullName
if ($Lane -eq 'A') { $mask = '0xF00'; $gpu = 'NVIDIA' } else { $mask = '0x5000'; $gpu = 'Radeon' }
$dir = Join-Path $Out $Lane
New-Item -ItemType Directory -Force $dir | Out-Null
$scenes = @('city', 'gpu', 'exports')
if (-not $Captures.Count) {
    $Captures = @('F:\Crackdown\captures\city.a360cap', 'F:\Split-Second\captures\ss_race.a360cap',
                  'F:\FarCry3\captures\fc3-0.1.968\fc3_ingame_0.1.968.a360cap', 'F:\Mirrorsedge\captures\elev_s1_multi.cap')
}
"lane $Lane mask $mask gpu $gpu bench $bench replay $replay $(Get-Date -Format s)" | Add-Content "$dir\log.txt"

function Start-Bench([string[]]$ArgList, [string]$LogFile) {
    & $bench @ArgList *> $LogFile
}
function Start-Pinned([string]$Exe, [string[]]$ArgList, [string]$LogFile) {
    $hex = $mask.Substring(2)
    $quoted = ($ArgList | ForEach-Object { if ($_ -match ' ') { "`"$_`"" } else { $_ } }) -join ' '
    cmd.exe /c "start `"`" /b /wait /affinity $hex `"$Exe`" $quoted > `"$LogFile`" 2>&1"
}

if (-not $SkipBench) {
    for ($r = 1; $r -le $Runs; $r++) {
        foreach ($s in $scenes) {
            $tag = "$s-r$r"
            Start-Bench @('--bench', 'v2', '--scene', $s, '--scale', '2', '--frames', '600',
                "--any360_cpu_affinity=$mask", "--any360_gpu_device=$gpu", '--json', "$dir\$tag.json") "$dir\$tag.txt"
            "$tag exit $LASTEXITCODE $(Get-Date -Format s)" | Add-Content "$dir\log.txt"
        }
    }
    foreach ($s in $scenes) {
        $tag = "$s-packets"
        Start-Bench @('--bench', 'v2', '--scene', $s, '--scale', '2', '--frames', '600', '--packet-stats',
            "--any360_cpu_affinity=$mask", "--any360_gpu_device=$gpu", '--json', "$dir\$tag.json") "$dir\$tag.txt"
        "$tag exit $LASTEXITCODE $(Get-Date -Format s)" | Add-Content "$dir\log.txt"
    }
}
if (-not $SkipReplays) {
    $present = @($Captures | Where-Object { Test-Path $_ })
    for ($r = 1; $r -le $Runs; $r++) {
        foreach ($c in $present) {
            $tag = "replay-$([IO.Path]::GetFileNameWithoutExtension($c))$Suffix-r$r"
            Start-Pinned $replay @($c, '--bench', '--async', '--repeat', '3', '--scale', "$Scale", '--gpu', $gpu) "$dir\$tag.txt"
            "$tag exit $LASTEXITCODE $(Get-Date -Format s)" | Add-Content "$dir\log.txt"
        }
    }
    $env:ANY360_DRAW_TIMING = '1'
    foreach ($c in $present) {
        $tag = "replay-$([IO.Path]::GetFileNameWithoutExtension($c))$Suffix-timing"
        Start-Pinned $replay @($c, '--bench', '--async', '--repeat', '2', '--scale', "$Scale", '--gpu', $gpu) "$dir\$tag.txt"
        "$tag exit $LASTEXITCODE $(Get-Date -Format s)" | Add-Content "$dir\log.txt"
    }
    Remove-Item Env:ANY360_DRAW_TIMING
}
"done $(Get-Date -Format s)" | Add-Content "$dir\log.txt"
