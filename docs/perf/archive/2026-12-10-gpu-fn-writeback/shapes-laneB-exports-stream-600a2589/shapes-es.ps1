# Write-back shapes and pass order: ANY360_WRITE_BACK_BENCH=1 on the branch build (passes in rotated order, one line a
# write-back for calls 3000-3099). gpu, exports, city; 2 launches each; on one lane.
param([ValidateSet('A', 'B')][string]$Lane = 'B')
. F:\Crackdown\tools\machine-lock.ps1
$out = "C:\Users\Gaetan\AppData\Local\Temp\claude\s\722390857496\scratchpad\shapes-es-$Lane"
$exe = 'F:\Any360\wb-after\any360_bench.exe'
$mask = if ($Lane -eq 'B') { '0x5000' } else { '0x0F00' }
$gpu = if ($Lane -eq 'B') { 'Radeon' } else { 'NVIDIA' }
$lockCores = if ($Lane -eq 'A') { @{ Cores = 0x0F00 } } else { @{} }
Invoke-WithMachineLock -Lane $Lane @lockCores -Name "gpu-fn-writeback shapes exports-stream $Lane" -ScriptBlock {
  New-Item -ItemType Directory -Force $out | Out-Null
  $env:ANY360_WRITE_BACK_BENCH = '1'
  foreach ($scene in @('exports-stream')) {
    for ($i = 0; $i -lt 2; ++$i) {
      & $exe --bench v2 --scene $scene --frames 900 --scale 2 --gpu $gpu "--any360_cpu_affinity=$mask" *> "$out\$scene-$i.log"
    }
  }
  Remove-Item Env:ANY360_WRITE_BACK_BENCH
  'done' | Set-Content "$out\DONE.txt"
}
