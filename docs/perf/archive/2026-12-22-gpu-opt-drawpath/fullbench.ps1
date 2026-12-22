# gpu-opt-drawpath full bench: before/after any360_bench v2 scenes, alternating launches, --scale 2, uncapped, under
# the machine lock of both lanes (-Lane AB): lane A cores 0x0F00 + NVIDIA, lane B cores 0x5000 + Radeon, run in turn.
param([Parameter(Mandatory)][string]$Before, [Parameter(Mandatory)][string]$After, [Parameter(Mandatory)][string]$Out,
      [int]$Runs = 5, [string[]]$Scenes = @('city', 'gpu', 'exports', 'exports-stream', 'msaa', 'hdr', 'stream'),
      [string[]]$Lanes = @('A', 'B'), [string]$Expected = 'F:\Any360\any360-gpu-opt-drawpath\bench\expected')
$ErrorActionPreference = 'Continue'
. F:\Crackdown\tools\machine-lock.ps1
New-Item -ItemType Directory -Force $Out | Out-Null
$variants = [ordered]@{ before = $Before; after = $After }
$lockLane = if ($Lanes.Count -gt 1) { 'AB' } else { $Lanes[0] }
$lockArgs = if ($lockLane -eq 'A') { @{ Cores = 0x0F00 } } else { @{} }
Invoke-WithMachineLock -Lane $lockLane @lockArgs -Name "gpu-opt-drawpath full bench $lockLane" -ScriptBlock {
  foreach ($lane in $Lanes) {
    $mask = if ($lane -eq 'B') { '0x5000' } else { '0x0F00' }
    $gpu = if ($lane -eq 'B') { 'Radeon' } else { 'NVIDIA' }
    $dir = Join-Path $Out $lane
    New-Item -ItemType Directory -Force $dir | Out-Null
    foreach ($s in @(@('city', 'city.txt'), @('gpu', 'gpu.txt'), @('exports', 'exports.txt'))) {
      & $variants.after --bench v2 --scene $s[0] --frames 240 --timeout 120 --gpu $gpu "--any360_cpu_affinity=$mask" --check "$Expected\$($s[1])" *> "$dir\sanity-$($s[0]).log"
      if ($LASTEXITCODE) { "sanity $($s[0]) failed ($LASTEXITCODE)" | Set-Content "$dir\ABORTED.txt"; return }
    }
    foreach ($scene in $Scenes) {
      for ($i = 0; $i -lt $Runs; ++$i) {
        $order = if ($i % 2) { @('after', 'before') } else { @('before', 'after') }
        foreach ($v in $order) {
          $a = @('--bench', 'v2', '--scene', $scene, '--scale', '2', '--gpu', $gpu, "--any360_cpu_affinity=$mask", '--json', "$dir\$scene-$v-$i.json")
          if ($scene -eq 'exports-stream') { $a += @('--frames', '240') }
          & $variants[$v] @a *> "$dir\$scene-$v-$i.log"
          "$lane $scene $v $i exit $LASTEXITCODE" | Add-Content "$Out\progress.txt"
        }
      }
    }
  }
  'done' | Set-Content "$Out\DONE.txt"
}
