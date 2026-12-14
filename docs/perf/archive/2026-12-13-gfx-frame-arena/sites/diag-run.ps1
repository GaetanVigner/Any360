# gfx-frame-arena: where the host allocations come from. The diagnostic bench (local hook, never committed) writes
# its call-site table at exit; one msaa 4x and one msaa 2x launch on lane A, one msaa 4x on lane B, --scale 2.
$ErrorActionPreference = 'Continue'
. F:\Crackdown\tools\machine-lock.ps1
$exe = 'F:\Any360\arena-diag\any360_bench.exe'
$out = 'F:\Crackdown\bench-runs\gfx-frame-arena\diag'
New-Item -ItemType Directory -Force $out | Out-Null
$env:ANY360_ALLOC_SITES_SKIP_MS = '8000'
foreach ($job in @(@('A', '4'), @('A', '2'), @('B', '4'))) {
  $lane = $job[0]; $samples = $job[1]
  $mask = if ($lane -eq 'B') { '0x5000' } else { '0x0F00' }
  $gpu = if ($lane -eq 'B') { 'Radeon' } else { 'NVIDIA' }
  Invoke-WithMachineLock -Lane $lane -Name "gfx-frame-arena alloc sites msaa$samples $lane" -ScriptBlock {
    $env:ANY360_ALLOC_SITES = "$out\sites-msaa$samples-$lane.txt"
    & $exe --bench v2 --scene msaa --samples $samples --scale 2 --frames 1800 --gpu $gpu "--any360_cpu_affinity=$mask" --json "$out\msaa$samples-$lane.json" *> "$out\msaa$samples-$lane.log"
    "msaa$samples $lane exit $LASTEXITCODE" | Add-Content "$out\progress.txt"
  }
}
Remove-Item Env:ANY360_ALLOC_SITES -ErrorAction SilentlyContinue
'done' | Set-Content "$out\DONE.txt"
