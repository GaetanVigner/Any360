# In-situ write-back bound: ANY360_WRITE_BACK_BENCH=1, the function, its first version and a memcpy of the bytes,
# per frame, in the bench's own write-backs. 3 launches of city, gpu and exports on one lane.
param([ValidateSet('A', 'B')][string]$Lane = 'A')
. F:\Crackdown\tools\machine-lock.ps1
$out = "C:\Users\Gaetan\AppData\Local\Temp\claude\s\722390857496\scratchpad\insitu-$Lane"
$mask = if ($Lane -eq 'B') { '0x5000' } else { '0x0F00' }
$gpu = if ($Lane -eq 'B') { 'Radeon' } else { 'NVIDIA' }
$lockCores = if ($Lane -eq 'A') { @{ Cores = 0x0F00 } } else { @{} }
Invoke-WithMachineLock -Lane $Lane @lockCores -Name "gpu-fn-writeback in-situ bound $Lane" -ScriptBlock {
  New-Item -ItemType Directory -Force $out | Out-Null
  $env:ANY360_WRITE_BACK_BENCH = '1'
  foreach ($scene in @('city', 'gpu', 'exports')) {
    for ($i = 0; $i -lt 3; ++$i) {
      & F:\Any360\wb-insitu\any360_bench.exe --bench v2 --scene $scene --scale 2 --gpu $gpu "--any360_cpu_affinity=$mask" *> "$out\$scene-$i.log"
    }
  }
  Remove-Item Env:ANY360_WRITE_BACK_BENCH
  'done' | Set-Content "$out\DONE.txt"
}
