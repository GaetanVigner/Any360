# host_d3d_texture_tests --bench and xdk_d3d_binder_variants_tests --bench under the machine lock (lanes A and B held
# together), the runs alternating lane A's cores (0x0F00) and lane B's (0xF000): host_d3d_texture_run<N>_<lane>.txt
# and xdk_d3d_binder_variants_run<N>_<lane>.txt beside this script, each ended by the process's exit code, CPU% (its
# processor time over its wall time) and private memory peak.
param([string]$Build = 'F:\Any360\any360-d3dtex\out\sys', [int]$Runs = 5)
$ErrorActionPreference = 'Continue'
. F:\Crackdown\tools\machine-lock.ps1
$out = $PSScriptRoot
$benches = @(
  @{ Exe = Join-Path $Build 'host\rexglue\host_d3d_texture_tests.exe'; Name = 'host_d3d_texture_run'; Calls = '200000' },
  @{ Exe = Join-Path $Build 'xdk\xdk_d3d_binder_variants_tests.exe'; Name = 'xdk_d3d_binder_variants_run'; Calls = '2000000' })
Invoke-WithMachineLock -Lane AB -Cores 0x0F00 -MaxMemoryGB 4 -Name 'd3d-texture-variants bench A/B' -ScriptBlock {
  for ($r = 1; $r -le $Runs; ++$r) {
    foreach ($lane in 'A', 'B') {
      $mask = if ($lane -eq 'A') { 0x0F00 } else { 0xF000 }
      foreach ($b in $benches) {
        $file = Join-Path $out "$($b.Name)$($r)_$lane.txt"
        $start = Get-Date
        $p = Start-Process -FilePath $b.Exe -ArgumentList '--bench', $b.Calls, "lane-$lane-run-$r" -NoNewWindow -PassThru -RedirectStandardOutput $file
        $null = $p.Handle
        $p.ProcessorAffinity = [IntPtr]$mask
        $peak = 0
        while (-not $p.HasExited) {
          try { $p.Refresh(); $peak = [Math]::Max($peak, $p.PrivateMemorySize64) } catch {}
          Start-Sleep -Milliseconds 50
        }
        $p.WaitForExit()
        $wall = ((Get-Date) - $start).TotalSeconds
        $cpu = 100 * $p.TotalProcessorTime.TotalSeconds / [Math]::Max($wall, 0.001)
        "process: exit $($p.ExitCode), CPU $([Math]::Round($cpu, 1))% of one core over $([Math]::Round($wall, 2)) s, private memory peak $([Math]::Round($peak / 1MB, 1)) MB (sampled every 50 ms), lane $lane, cores 0x$('{0:X4}' -f $mask)" | Add-Content $file
      }
    }
  }
}
