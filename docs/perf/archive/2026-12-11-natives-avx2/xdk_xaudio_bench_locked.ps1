$ErrorActionPreference = 'Continue'
. F:\Crackdown\tools\machine-lock.ps1
$out = 'C:\Users\Gaetan\AppData\Local\Temp\claude\s\543997810991\scratchpad\mixlocked'
New-Item -ItemType Directory -Force $out | Out-Null
Invoke-WithMachineLock -Lane A -Name 'natives-avx2 MixRamp micro-bench' -ScriptBlock {
  for ($r = 1; $r -le 3; ++$r) {
    $p = Start-Process -FilePath 'F:\Any360\any360-avx2\out\sys\xdk\xdk_xaudio_bench.exe' -ArgumentList '5' -NoNewWindow -PassThru -RedirectStandardOutput "$out\xdk_xaudio_bench_run$r.txt"
    $p.ProcessorAffinity = [IntPtr]0x0F00
    $peak = 0
    while (-not $p.HasExited) {
      try { $p.Refresh(); $peak = [Math]::Max($peak, $p.PrivateMemorySize64) } catch {}
      Start-Sleep -Milliseconds 50
    }
    $p.WaitForExit()
    "process: exit $($p.ExitCode), private memory peak $([Math]::Round($peak / 1MB, 1)) MB (sampled every 50 ms), cores 0x0F00" | Add-Content "$out\xdk_xaudio_bench_run$r.txt"
  }
  'done' | Set-Content "$out\DONE.txt"
}
