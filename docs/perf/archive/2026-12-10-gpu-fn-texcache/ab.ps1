# Full bench A/B for gpu-fn-texcache: every scene, base (main) and new (this branch) alternating, N runs each, at
# --scale 2 uncapped, under the machine lock for both lanes (-Lane AB). Lane A: NVIDIA, cores 8-11; lane B: Radeon, cores 14-15.
param([string[]]$Lanes = @('A'), [int]$Runs = 5, [int]$FirstRun = 1, [string[]]$Only = @(), [string]$OutRoot = $PSScriptRoot, [int]$FrameScale = 1)
$ErrorActionPreference = 'Stop'
$Lanes = @($Lanes | ForEach-Object { $_ -split ',' } | Where-Object { $_ })
$Only = @($Only | ForEach-Object { $_ -split ',' } | Where-Object { $_ })
$variants = [ordered]@{
    base = 'F:\Any360\any360-gpufn-texcache-base'
    new  = 'F:\Any360\any360-gpufn-texcache'
}
$scenes = @(
    @('city', 'city', 600), @('msaa2', 'msaa --samples 2', 600), @('msaa4', 'msaa --samples 4', 600), @('xma', 'xma', 600),
    @('stream', 'stream', 600), @('jobs', 'jobs', 600), @('hdr', 'hdr', 600), @('hdr16', 'hdr --hdr-format 16', 600),
    @('records', 'records', 600), @('memexport', 'city --memexport', 600), @('kernel', 'kernel --bench v2', 600),
    @('xdk', 'xdk --bench v2', 600), @('exports', 'exports --bench v2', 600),
    @('exports-stream', 'exports-stream --bench v2 --warmup 4', 120), @('gpu', 'gpu --bench v2', 600))
. F:\Crackdown\tools\machine-lock.ps1
# Verdicts on lows take both lanes, whole (-Lane AB, no -Cores): nothing else runs and builds wait meanwhile.
$lock = @{ Lane = 'AB'; Name = "gpu-fn-texcache full bench lanes $($Lanes -join '+')" }
Invoke-WithMachineLock @lock -ScriptBlock {
  foreach ($Lane in $Lanes) {
    $gpu = if ($Lane -eq 'A') { 'NVIDIA' } else { 'Radeon' }
    $mask = if ($Lane -eq 'A') { '0x0F00' } else { '0x5000' }
    $Out = Join-Path $OutRoot $Lane
    New-Item -ItemType Directory -Force $Out | Out-Null
    # The new build's checks first: the stream scene and the gpu scene's probes (0 wrong expected).
    foreach ($c in @(@('stream', 'stream'), @('gpu', 'gpu --bench v2'))) {
        $log = Join-Path $Out "check-$($c[0]).log"
        Push-Location $variants['new']
        $cargs = @('--gpu', $gpu, '--cpu-affinity', $mask, '--timeout', '300', '--frames', '240', '--check', "bench\expected\$($c[0]).txt", '--scene') + ($c[1] -split ' ')
        try { & (Join-Path $variants['new'] 'out\bench\bench\any360_bench.exe') @cargs *> $log } finally { Pop-Location }
        "$Lane check $($c[0]) exit $LASTEXITCODE" | Out-Host
    }
    for ($run = $FirstRun; $run -le $Runs; ++$run) {
        foreach ($s in $scenes) {
            if ($Only.Count -and $Only -notcontains $s[0]) { continue }
            # Alternate which variant goes first, run by run.
            $order = if ($run % 2) { @('base', 'new') } else { @('new', 'base') }
            foreach ($v in $order) {
                $root = $variants[$v]
                $exe = Join-Path $root 'out\bench\bench\any360_bench.exe'
                $json = Join-Path $Out "$($s[0])_$v-$run.json"
                $log = Join-Path $Out "$($s[0])_$v-$run.log"
                $args = @('--gpu', $gpu, '--cpu-affinity', $mask, '--scale', '2', '--frames', "$($s[2] * $FrameScale)", '--timeout', '300',
                          '--json', $json, '--scene') + ($s[1] -split ' ')
                Push-Location $root
                try { & $exe @args *> $log } finally { Pop-Location }
                "$Lane run $run $($s[0]) $v exit $LASTEXITCODE" | Out-Host
            }
        }
    }
}
}
