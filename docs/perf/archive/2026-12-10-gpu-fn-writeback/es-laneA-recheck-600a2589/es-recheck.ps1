# gpu-fn-writeback full bench: before/after any360_bench, every v2 scene, 5 alternating launches a variant, --scale 2,
# uncapped, under the FIFO machine lock of both lanes (-Lane AB: a verdict on lows, 2026-12-11 rule). Also the micro-benches on the lane's cores.
param([ValidateSet('A', 'B')][string]$Lane = 'A', [int]$Runs = 10)
$ErrorActionPreference = 'Continue'
. F:\Crackdown\tools\machine-lock.ps1
$out = "C:\Users\Gaetan\AppData\Local\Temp\claude\s\722390857496\scratchpad\es-$Lane"
New-Item -ItemType Directory -Force $out | Out-Null
$mask = if ($Lane -eq 'B') { '0x5000' } else { '0x0F00' }
$gpu = if ($Lane -eq 'B') { 'Radeon' } else { 'NVIDIA' }
$variants = [ordered]@{ before = 'F:\Any360\wb-baseline\any360_bench.exe'; after = 'F:\Any360\wb-after\any360_bench.exe' }
$expected = 'F:\Any360\any360-gpufn-writeback\bench\expected'
$scenes = @(,@('exports-stream', "--frames 240 --check $expected\exports-stream.txt"))
Invoke-WithMachineLock -Lane AB -Name "gpu-fn-writeback exports-stream lows recheck $Lane" -ScriptBlock {
  New-Item -ItemType Directory -Force $out | Out-Null
  $affinity = [IntPtr][Convert]::ToInt64($mask, 16)
  foreach ($scene in $scenes) {
    for ($i = 0; $i -lt $Runs; ++$i) {
      $order = if ($i % 2) { @('after', 'before') } else { @('before', 'after') }
      foreach ($v in $order) {
        $a = @('--bench', 'v2', '--scene', $scene[0], '--scale', '2', '--gpu', $gpu, "--any360_cpu_affinity=$mask", '--json', "$out\$($scene[0])-$v-$i.json")
        if ($scene[1]) { $a += ($scene[1] -split ' ') }
        & $variants[$v] @a *> "$out\$($scene[0])-$v-$i.log"
        "$($scene[0]) $v $i exit $LASTEXITCODE" | Add-Content "$out\progress.txt"
      }
    }
  }
  'done' | Set-Content "$out\DONE.txt"
}
