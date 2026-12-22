# xdk_xaudio_mix_bench under the machine lock (lanes A and B held together), the runs alternating lane A's cores
# (0x0F00) and lane B's (0xF000): xdk_xaudio_mix_bench_run<N>_<lane>.txt beside this script.
param([string]$Exe = 'F:\Any360\any360-xaudiomix\out\sys\xdk\xdk_xaudio_mix_bench.exe', [int]$Runs = 5)
$ErrorActionPreference = 'Continue'
. F:\Crackdown\tools\machine-lock.ps1
$out = $PSScriptRoot
Invoke-WithMachineLock -Lane AB -Cores 0x0F00 -MaxMemoryGB 4 -Name 'xaudio-mix bench A/B' -ScriptBlock {
  for ($r = 1; $r -le $Runs; ++$r) {
    foreach ($lane in 'A', 'B') {
      $mask = if ($lane -eq 'A') { 0x0F00 } else { 0xF000 }
      $file = Join-Path $out "xdk_xaudio_mix_bench_run$($r)_$lane.txt"
      $p = Start-Process -FilePath $Exe -ArgumentList '7' -NoNewWindow -PassThru -RedirectStandardOutput $file
      $null = $p.Handle
      $p.ProcessorAffinity = [IntPtr]$mask
      $peak = 0
      while (-not $p.HasExited) {
        try { $p.Refresh(); $peak = [Math]::Max($peak, $p.PrivateMemorySize64) } catch {}
        Start-Sleep -Milliseconds 50
      }
      $p.WaitForExit()
      "process: exit $($p.ExitCode), private memory peak $([Math]::Round($peak / 1MB, 1)) MB (sampled every 50 ms), lane $lane, cores 0x$('{0:X4}' -f $mask)" | Add-Content $file
    }
  }
}
