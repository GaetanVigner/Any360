# natives-avx2 full bench: base (merged tree before the AVX2 paths) against after, every v2 scene, 5 alternating
# launches a variant, --scale 2, uncapped; lane A (NVIDIA, cores 0x0F00) then lane B (Radeon, cores 0x5000), both GPUs
# held (-Lane AB). Micro-benches first, on the lane A cores.
param([int]$Runs = 5)
$ErrorActionPreference = 'Continue'
. F:\Crackdown\tools\machine-lock.ps1
$root = 'F:\Crackdown\scratch\hw-avx2-fma\full-wb2'
$variants = [ordered]@{ before = 'F:\Any360\any360-avx2-base\out\sys\bench\any360_bench.exe'; after = 'F:\Any360\any360-avx2-wb\out\sys\bench\any360_bench.exe' }
$expected = 'F:\Any360\any360-avx2-wb\bench\expected'
$scenes = @(
  @('city', ''), @('msaa', ''), @('xma', ''), @('stream', ''), @('jobs', ''), @('hdr', ''), @('records', ''),
  @('kernel', ''), @('exports', "--check $expected\exports.txt"), @('exports-stream', "--frames 240 --check $expected\exports-stream.txt"),
  @('xdk', ''), @('gpu', "--check $expected\gpu.txt"), @('load', ''))
Assert-FreshBuild 'F:\Any360\any360-avx2-base\out\sys'
Assert-FreshBuild 'F:\Any360\any360-avx2-wb\out\sys'
Invoke-WithMachineLock -Lane AB -Name 'natives-avx2 full bench (A then B)' -ScriptBlock {
  New-Item -ItemType Directory -Force $root | Out-Null
  $micro = [IntPtr]0x0F00
  foreach ($t in @(@('F:\Any360\any360-avx2-wb\out\sys\gfx\gfx_write_back_tests.exe', '--bench', 'wb-after'),
                   @('F:\Any360\any360-avx2-base\out\sys\gfx\gfx_write_back_tests.exe', '--bench', 'wb-before'),
                   @('F:\Any360\any360-avx2-wb\out\sys\xdk\xdk_xaudio_bench.exe', '5', 'mix-after'),
                   @('F:\Any360\any360-avx2-base\out\sys\xdk\xdk_xaudio_bench.exe', '5', 'mix-before'))) {
    $p = Start-Process -FilePath $t[0] -ArgumentList $t[1] -NoNewWindow -PassThru -RedirectStandardOutput "$root\micro-$($t[2]).txt"
    $p.ProcessorAffinity = $micro
    $p.WaitForExit()
  }
  foreach ($lane in @('A', 'B')) {
    $out = "$root\lane$lane"
    New-Item -ItemType Directory -Force $out | Out-Null
    $mask = if ($lane -eq 'B') { '0x5000' } else { '0x0F00' }
    $gpu = if ($lane -eq 'B') { 'Radeon' } else { 'NVIDIA' }
    $bad = $false
    foreach ($s in @(@('city', 'city.txt'), @('gpu', 'gpu.txt'), @('exports', 'exports.txt'))) {
      & $variants.after --bench v2 --scene $s[0] --frames 240 --timeout 120 --gpu $gpu "--any360_cpu_affinity=$mask" --check "$expected\$($s[1])" *> "$out\sanity-$($s[0]).log"
      if ($LASTEXITCODE) { "sanity $($s[0]) failed ($LASTEXITCODE)" | Set-Content "$out\ABORTED.txt"; $bad = $true; break }
    }
    if ($bad) { continue }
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
}
