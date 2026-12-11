# Full bench A/B for gpu-fn-texcache: every scene, base (main) and new (this branch) alternating, N runs each, at
# --scale 2 uncapped, on one lane under the machine lock. Lane A: NVIDIA, cores 0-7; lane B: Radeon, cores 14-15.
param([ValidateSet('A', 'B')][string]$Lane = 'A', [int]$Runs = 5, [string]$Out = "$PSScriptRoot\$Lane")
$ErrorActionPreference = 'Stop'
$variants = [ordered]@{
    base = 'F:\Any360\any360-gpufn-texcache-base'
    new  = 'F:\Any360\any360-gpufn-texcache'
}
$gpu = if ($Lane -eq 'A') { 'NVIDIA' } else { 'Radeon' }
$mask = if ($Lane -eq 'A') { '0xFF' } else { '0xC000' }
$scenes = @(
    @('city', 'city', 600), @('msaa2', 'msaa --samples 2', 600), @('msaa4', 'msaa --samples 4', 600), @('xma', 'xma', 600),
    @('stream', 'stream', 600), @('jobs', 'jobs', 600), @('hdr', 'hdr', 600), @('hdr16', 'hdr --hdr-format 16', 600),
    @('records', 'records', 600), @('memexport', 'city --memexport', 600), @('kernel', 'kernel --bench v2', 600),
    @('xdk', 'xdk --bench v2', 600), @('exports', 'exports --bench v2', 600),
    @('exports-stream', 'exports-stream --bench v2 --warmup 4', 120), @('gpu', 'gpu --bench v2', 600))
New-Item -ItemType Directory -Force $Out | Out-Null
. F:\Crackdown\tools\machine-lock.ps1
Invoke-WithMachineLock -Lane $Lane -Name "gpu-fn-texcache full bench lane $Lane" -ScriptBlock {
    for ($run = 1; $run -le $Runs; ++$run) {
        foreach ($s in $scenes) {
            # Alternate which variant goes first, run by run.
            $order = if ($run % 2) { @('base', 'new') } else { @('new', 'base') }
            foreach ($v in $order) {
                $root = $variants[$v]
                $exe = Join-Path $root 'out\bench\bench\any360_bench.exe'
                $json = Join-Path $Out "$($s[0])_$v-$run.json"
                $log = Join-Path $Out "$($s[0])_$v-$run.log"
                $args = @('--gpu', $gpu, '--cpu-affinity', $mask, '--scale', '2', '--frames', "$($s[2])", '--timeout', '300',
                          '--json', $json, '--scene') + ($s[1] -split ' ')
                Push-Location $root
                try { & $exe @args *> $log } finally { Pop-Location }
                "$Lane run $run $($s[0]) $v exit $LASTEXITCODE" | Out-Host
            }
        }
    }
}
