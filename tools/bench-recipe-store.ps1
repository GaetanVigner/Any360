<#
.SYNOPSIS
  The pipeline recipe store measured with any360_bench: a clean store against one polluted by other settings, for two
  executables (before and after a change), several launches each, alternating.
.DESCRIPTION
  For each variant and each store kind, a fresh store is built in its own folder:
  - clean: one launch at the measured settings (host MSAA 1, scale 1) writes the store;
  - polluted: launches at other settings first (host MSAA 2 and 4, scale 2, scale 2 with host MSAA 4) over the city and
    msaa scenes, then one at the measured settings.
  The measured launches then run the city from a cold start for about a minute (--warmup 0, 5 s report periods), each
  on a copy of that store. Their logs are kept, with a summary of:
  - private memory at the end and its peak;
  - the warm-up: "Any360 bench: pipeline recipes: N to warm of the store's M" and when all were queued (logged only by
    builds that have the recipe store);
  - pipelines created during play (each period's "pipelines" a frame);
  - frames over 16.7 ms in the first minute (each period's "over 16.7 ms").
  The machine rules hold: run it only while bench runs are allowed, on free processors (-Affinity).
.EXAMPLE
  tools\bench-recipe-store.ps1 -Before out\bench-before\bench\any360_bench.exe -After out\bench\bench\any360_bench.exe -Out docs\perf\archive\<date>-bench-recipe-store
#>
param(
    [Parameter(Mandatory)] [string]$Before,
    [Parameter(Mandatory)] [string]$After,
    [Parameter(Mandatory)] [string]$Out,
    [int]$Runs = 3,
    [string]$Affinity = '0xFF',
    [string]$Gpu = 'NVIDIA',
    [int]$Frames = 30000
)
$ErrorActionPreference = 'Stop'
New-Item -ItemType Directory -Force $Out | Out-Null
$variants = [ordered]@{ before = (Resolve-Path $Before).Path; after = (Resolve-Path $After).Path }
$common = @("--any360_cpu_affinity=$Affinity", "--any360_gpu_device=$Gpu")

function Invoke-Bench([string]$exe, [string[]]$arguments, [string]$log) {
    & $exe @($common + $arguments) *> $log
}

# The stores: built once per variant and kind, then copied for each measured launch.
$stores = Join-Path $Out 'stores'
foreach ($v in $variants.Keys) {
    foreach ($kind in 'clean', 'polluted') {
        $dir = Join-Path $stores "$v-$kind"
        Remove-Item -Recurse -Force $dir -ErrorAction SilentlyContinue
        New-Item -ItemType Directory -Force $dir | Out-Null
        $cache = Join-Path $dir 'pipelines.bin'
        if ($kind -eq 'polluted') {
            foreach ($settings in @(@('--host-msaa', '2'), @('--host-msaa', '4'), @('--scale', '2'), @('--scale', '2', '--host-msaa', '4'))) {
                foreach ($scene in @(@('--scene', 'city'), @('--scene', 'msaa', '--samples', '2'), @('--scene', 'msaa', '--samples', '4'))) {
                    Invoke-Bench $variants[$v] ($scene + $settings + @('--frames', '300', '--pipeline-cache', $cache)) (Join-Path $dir 'populate.log')
                }
            }
        }
        Invoke-Bench $variants[$v] @('--scene', 'city', '--frames', '600', '--pipeline-cache', $cache) (Join-Path $dir 'populate.log')
    }
}

# The measured launches: alternating variants, each on a copy of its store.
$summary = [System.Collections.Generic.List[string]]::new()
$summary.Add("# any360_bench city, cold start, --frames $Frames --warmup 0 --report-seconds 5, $Affinity, $Gpu ($(Get-Date -Format s))")
$summary.Add("variant | store | run | to warm / stored | all queued after | private MB (peak) | pipelines made in play (first minute) | frames over 16.7 ms (first minute)")
for ($i = 0; $i -lt $Runs; ++$i) {
    $order = if ($i % 2) { @('after', 'before') } else { @('before', 'after') }
    foreach ($kind in 'clean', 'polluted') {
        foreach ($v in $order) {
            $run = Join-Path $Out "run-$v-$kind-$i"
            Remove-Item -Recurse -Force $run -ErrorAction SilentlyContinue
            Copy-Item -Recurse (Join-Path $stores "$v-$kind") $run
            $log = Join-Path $Out "run-$v-$kind-$i.log"
            Invoke-Bench $variants[$v] @('--scene', 'city', '--frames', "$Frames", '--warmup', '0', '--report-seconds', '5',
                                         '--pipeline-cache', (Join-Path $run 'pipelines.bin')) $log
            $text = Get-Content $log
            $warm = ($text | Select-String 'pipeline recipes: (\d+) to warm of the store''s (\d+)' | Select-Object -First 1)
            $queued = ($text | Select-String 'pipeline recipes all queued (\d+) ms' | Select-Object -First 1)
            $memory = ($text | Select-String 'private (\d+) MB \(peak (\d+)' | Select-Object -Last 1)
            $periods = @($text | Select-String '^Any360: [\d.]+ FPS; per frame: .*?([\d.]+) pipelines' | Select-Object -First 12)
            $slow = @($text | Select-String 'with the diagnostics off.*?(\d+) over 16\.7 ms' | Select-Object -First 12)
            $made = 0.0; foreach ($p in $periods) { $made += [double]$p.Matches[0].Groups[1].Value }
            $over = 0; foreach ($p in $slow) { $over += [int]$p.Matches[0].Groups[1].Value }
            $summary.Add(("{0} | {1} | {2} | {3} | {4} | {5} | {6:N2} a frame summed over {7} periods | {8}" -f $v, $kind, $i,
                $(if ($warm) { "$($warm.Matches[0].Groups[1].Value) / $($warm.Matches[0].Groups[2].Value)" } else { 'n/a' }),
                $(if ($queued) { "$($queued.Matches[0].Groups[1].Value) ms" } else { 'n/a' }),
                $(if ($memory) { "$($memory.Matches[0].Groups[1].Value) ($($memory.Matches[0].Groups[2].Value))" } else { 'n/a' }),
                $made, $periods.Count, $over))
            Remove-Item -Recurse -Force $run
        }
    }
}
$summary | Set-Content (Join-Path $Out 'summary.txt') -Encoding utf8
$summary | Out-Host
