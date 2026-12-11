# gpu-fn-writeback full bench: before/after any360_bench, every v2 scene, 5 alternating launches a variant, --scale 2,
# uncapped, under the FIFO machine lock of one lane. Also the micro-benches on the lane's cores.
param([ValidateSet('A', 'B')][string]$Lane = 'A', [int]$Runs = 5)
$ErrorActionPreference = 'Continue'
. F:\Crackdown\tools\machine-lock.ps1
$out = "C:\Users\Gaetan\AppData\Local\Temp\claude\s\722390857496\scratchpad\full-$Lane"
New-Item -ItemType Directory -Force $out | Out-Null
$mask = if ($Lane -eq 'B') { '0x5000' } else { '0x0F00' }
$gpu = if ($Lane -eq 'B') { 'Radeon' } else { 'NVIDIA' }
$variants = [ordered]@{ before = 'F:\Any360\wb-baseline\any360_bench.exe'; after = 'F:\Any360\wb-after\any360_bench.exe' }
$expected = 'F:\Any360\any360-gpufn-writeback\bench\expected'
$scenes = @(
  @('city', ''), @('msaa', ''), @('xma', ''), @('stream', ''), @('jobs', ''), @('hdr', ''), @('records', ''),
  @('kernel', ''), @('exports', "--check $expected\exports.txt"), @('exports-stream', "--frames 240 --check $expected\exports-stream.txt"),
  @('xdk', ''), @('gpu', "--check $expected\gpu.txt"), @('load', ''))
$lockCores = if ($Lane -eq 'A') { @{ Cores = 0x0F00 } } else { @{} }
Invoke-WithMachineLock -Lane $Lane @lockCores -Name "gpu-fn-writeback full bench $Lane" -ScriptBlock {
  New-Item -ItemType Directory -Force $out | Out-Null
  $affinity = [IntPtr][Convert]::ToInt64($mask, 16)
  # Sanity first: the after binary's checks at scale 1 (as test.ps1 runs them); stop if they fail.
  foreach ($s in @(@('city', 'city.txt'), @('gpu', 'gpu.txt'), @('exports', 'exports.txt'))) {
    & $variants.after --bench v2 --scene $s[0] --frames 240 --timeout 120 --gpu $gpu "--any360_cpu_affinity=$mask" --check "$expected\$($s[1])" *> "$out\sanity-$($s[0]).log"
    if ($LASTEXITCODE) { "sanity $($s[0]) failed ($LASTEXITCODE)" | Set-Content "$out\ABORTED.txt"; return }
  }
  foreach ($t in @('gfx_watch_spans_tests', 'gfx_write_back_tests')) {
    $p = Start-Process -FilePath "F:\Any360\wb-after\$t.exe" -ArgumentList '--bench' -NoNewWindow -PassThru -RedirectStandardOutput "$out\micro-$t.txt"
    $p.ProcessorAffinity = $affinity
    $p.WaitForExit()
  }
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
