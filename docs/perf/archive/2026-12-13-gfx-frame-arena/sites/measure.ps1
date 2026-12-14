# gfx-frame-arena: host allocations a frame in the msaa scene (4x and 2x) and the city, --scale 2 (1440p), uncapped,
# one launch each on lane A (NVIDIA, 0x0F00) and lane B (Radeon, 0x5000), each under its own lane lock.
param([string]$Exe = 'F:\Any360\arena-baseline\any360_bench.exe', [string]$Tag = 'baseline', [string]$Extra = '')
$ErrorActionPreference = 'Continue'
. F:\Crackdown\tools\machine-lock.ps1
$out = "F:\Crackdown\bench-runs\gfx-frame-arena\$Tag"
New-Item -ItemType Directory -Force $out | Out-Null
$runs = @(@('msaa4', @('--scene', 'msaa', '--samples', '4')), @('msaa2', @('--scene', 'msaa', '--samples', '2')), @('city', @('--scene', 'city')))
foreach ($lane in @('A', 'B')) {
  $mask = if ($lane -eq 'B') { '0x5000' } else { '0x0F00' }
  $gpu = if ($lane -eq 'B') { 'Radeon' } else { 'NVIDIA' }
  Invoke-WithMachineLock -Lane $lane -Name "gfx-frame-arena measure $Tag $lane" -ScriptBlock {
    foreach ($r in $runs) {
      $a = @('--bench', 'v2') + $r[1] + @('--scale', '2', '--frames', '1800', '--gpu', $gpu, "--any360_cpu_affinity=$mask", '--json', "$out\$($r[0])-$lane.json")
      if ($Extra) { $a += ($Extra -split ' ') }
      & $Exe @a *> "$out\$($r[0])-$lane.log"
      "$($r[0]) $lane exit $LASTEXITCODE" | Add-Content "$out\progress.txt"
    }
  }
}
'done' | Set-Content "$out\DONE.txt"
