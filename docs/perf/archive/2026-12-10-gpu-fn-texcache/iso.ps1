# Isolation A/B for the 1% lows: base, base again (A/A control), new, new without the direct-to-staging upload,
# rotated run by run, 3000 frames, on the scenes whose lows dropped. Lane A: NVIDIA cores 8-11; lane B: Radeon 12/14.
param([ValidateSet('A', 'B')][string]$Lane = 'A', [int]$Runs = 6, [string[]]$Scenes = @(), [string]$Out = "$PSScriptRoot\iso-$Lane")
$ErrorActionPreference = 'Stop'
$Scenes = @($Scenes | ForEach-Object { $_ -split "," } | Where-Object { $_ })
$roots = @{ base = 'F:\Any360\any360-gpufn-texcache-base'; base2 = 'F:\Any360\any360-gpufn-texcache-base';
            new = 'F:\Any360\any360-gpufn-texcache'; nodirect = 'F:\Any360\any360-gpufn-texcache' }
$names = @('base', 'new', 'base2', 'nodirect')
$gpu = if ($Lane -eq 'A') { 'NVIDIA' } else { 'Radeon' }
$mask = if ($Lane -eq 'A') { '0x0F00' } else { '0x5000' }
$all = @{ gpu = 'gpu --bench v2'; hdr16 = 'hdr --hdr-format 16'; hdr = 'hdr'; memexport = 'city --memexport'; xma = 'xma';
          stream = 'stream' }
New-Item -ItemType Directory -Force $Out | Out-Null
. F:\Crackdown\tools\machine-lock.ps1
$lock = @{ Lane = $Lane; Name = "gpu-fn-texcache isolation lane $Lane" }
if ($Lane -eq 'A') { $lock.Cores = 0x0F00 }
Invoke-WithMachineLock @lock -ScriptBlock {
    for ($run = 1; $run -le $Runs; ++$run) {
        foreach ($s in $Scenes) {
            # Rotate the order run by run so no variant always goes first.
            $order = for ($i = 0; $i -lt 4; ++$i) { $names[($i + $run) % 4] }
            foreach ($v in $order) {
                $root = $roots[$v]
                $exe = Join-Path $root 'out\bench\bench\any360_bench.exe'
                $json = Join-Path $Out "${s}_$v-$run.json"
                $log = Join-Path $Out "${s}_$v-$run.log"
                $args = @('--gpu', $gpu, '--cpu-affinity', $mask, '--scale', '2', '--frames', '3000', '--timeout', '600',
                          '--json', $json, '--scene') + ($all[$s] -split ' ')
                if ($v -eq 'nodirect') { $env:ANY360_TEX_NO_DIRECT = '1' } else { Remove-Item Env:ANY360_TEX_NO_DIRECT -ErrorAction SilentlyContinue }
                Push-Location $root
                try { & $exe @args *> $log } finally { Pop-Location; Remove-Item Env:ANY360_TEX_NO_DIRECT -ErrorAction SilentlyContinue }
                "$Lane run $run $s $v exit $LASTEXITCODE" | Out-Host
            }
        }
    }
}
