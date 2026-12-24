<#
.SYNOPSIS
  The texture-read wait for a resolve in flight, measured with any360_bench: a before and an after executable,
  alternating, the city with --read-resolves (the billboard reads the minimap's resolve through memory) at several GPU
  latencies (--gpu-latency-ms: each batch's completion held that long after its submission).
.DESCRIPTION
  Each launch's report lines are kept. summary.txt lists, for each variant and latency, every launch's FPS, median,
  10% and 1% lows, frames over 16.7 ms, CPU% and GPU%, and from the renderer's paths line the texture reads that
  waited for a resolve and the waits for every batch, a frame. Read it with the rank test of the other A/B archives.
  Run it only while bench runs are allowed, on free processors (-Affinity); for the small configuration pass
  -Affinity 0x3 -Gpu Radeon.
.EXAMPLE
  tools\bench-resolve-read-wait.ps1 -Before out\bench-before\bench\any360_bench.exe -After out\bench\bench\any360_bench.exe -Out docs\perf\archive\<date>-gfx-resolve-read-wait
#>
param(
    [Parameter(Mandatory)] [string]$Before,
    [Parameter(Mandatory)] [string]$After,
    [Parameter(Mandatory)] [string]$Out,
    [int]$Runs = 6,
    [int[]]$LatenciesMs = @(0, 8),
    [string]$Affinity = '0xFF',
    [string]$Gpu = 'NVIDIA',
    [int]$Frames = 1200
)
$ErrorActionPreference = 'Stop'
New-Item -ItemType Directory -Force $Out | Out-Null
$variants = [ordered]@{ before = (Resolve-Path $Before).Path; after = (Resolve-Path $After).Path }
$summary = [System.Collections.Generic.List[string]]::new()
$summary.Add("# any360_bench city --read-resolves --frames $Frames, $Affinity, $Gpu, $Runs launches a variant, alternating ($(Get-Date -Format s))")
$summary.Add("variant | latency ms | run | FPS | median ms | 10% low | 1% low | over 16.7 ms | CPU% | GPU% | reads waiting a frame | idle waits a frame")
foreach ($latency in $LatenciesMs) {
    for ($i = 0; $i -lt $Runs; ++$i) {
        $order = if ($i % 2) { @('after', 'before') } else { @('before', 'after') }
        foreach ($v in $order) {
            $log = Join-Path $Out "run-$v-$latency-ms-$i.log"
            & $variants[$v] --scene city --read-resolves --gpu-latency-ms $latency --frames $Frames "--any360_cpu_affinity=$Affinity" "--any360_gpu_device=$Gpu" *> $log
            $text = Get-Content $log
            $fps = $text | Select-String '^any360_bench: ([\d.]+) FPS, median ([\d.]+) ms, 10% low ([\d.]+) FPS, 1% low ([\d.]+) FPS, slowest [\d.]+ ms, (\d+) over' | Select-Object -First 1
            $usage = $text | Select-String '^any360_bench: CPU (\d+)% of a core.*?GPU (\d+)% \(system' | Select-Object -First 1
            $waits = $text | Select-String 'texture reads waiting for one ([\d.]+), waits for every batch ([\d.]+)' | Select-Object -First 1
            $g = if ($fps) { $fps.Matches[0].Groups } else { $null }
            $summary.Add(("{0} | {1} | {2} | {3} | {4} | {5} | {6} | {7} | {8} | {9} | {10} | {11}" -f $v, $latency, $i,
                $g[1].Value, $g[2].Value, $g[3].Value, $g[4].Value, $g[5].Value,
                $(if ($usage) { $usage.Matches[0].Groups[1].Value } else { 'n/a' }), $(if ($usage) { $usage.Matches[0].Groups[2].Value } else { 'n/a' }),
                $(if ($waits) { $waits.Matches[0].Groups[1].Value } else { 'n/a' }), $(if ($waits) { $waits.Matches[0].Groups[2].Value } else { 'n/a' })))
        }
    }
}
$summary | Set-Content (Join-Path $Out 'summary.txt') -Encoding utf8
$summary | Out-Host
