# Sampled profile of the city (lane A), before and after, 2 launches each, as the data-path inventory measured it:
# the scene ~25 s, tools/cpu_profile.ps1 -Seconds 15 -Top 80 from 6 s after the start, pinned to cores 8-13.
. F:\Crackdown\tools\machine-lock.ps1
$out = 'C:\Users\Gaetan\AppData\Local\Temp\claude\s\722390857496\scratchpad\prof-A'
New-Item -ItemType Directory -Force $out | Out-Null
$variants = [ordered]@{ before = 'F:\Any360\wb-baseline\any360_bench.exe'; after = 'F:\Any360\wb-after\any360_bench.exe' }
$profiler = 'F:\Any360\any360-gpufn-writeback\tools\cpu_profile.ps1'
Invoke-WithMachineLock -Lane A -Cores 0x0F00 -Name 'gpu-fn-writeback city profile A' -ScriptBlock {
  New-Item -ItemType Directory -Force $out | Out-Null
  for ($i = 0; $i -lt 2; ++$i) {
    $order = if ($i % 2) { @('after', 'before') } else { @('before', 'after') }
    foreach ($v in $order) {
      foreach ($scene in @('city', 'gpu')) {
        $log = "$out\A-$scene-$v-$i.log"
        $p = Start-Process -FilePath $variants[$v] -ArgumentList @('--bench', 'v2', '--scene', $scene, '--scale', '2', '--frames', '15000', '--gpu', 'NVIDIA', '--any360_cpu_affinity=0x700') `
          -NoNewWindow -PassThru -RedirectStandardOutput $log -RedirectStandardError "$log.err"
        Start-Sleep -Seconds 6
        $prof = Start-Process -FilePath powershell -ArgumentList @('-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', $profiler, '-ProcessName', 'any360_bench', '-Seconds', '15', '-Top', '80', '-Out', "$out\A-$scene-$v-$i.prof.txt") -NoNewWindow -PassThru
        try { $prof.ProcessorAffinity = [IntPtr]0x800 } catch {}
        $prof.WaitForExit()
        if (-not $p.WaitForExit(120000)) { $p.Kill() }
      }
    }
  }
  'done' | Set-Content "$out\DONE.txt"
}
