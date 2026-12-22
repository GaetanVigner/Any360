# gfx_draw_bench base vs dev5, alternating launches, under one lane's lock.
param([ValidateSet('A', 'B')][string]$Lane = 'B', [int]$Runs = 5, [string]$After = 'dev5', [string]$Name = 'drawab', [int]$ExportsRuns = 0, [string[]]$Scenes = @('exports'))
$S = 'F:\Crackdown\scratch\gpu-opt-drawpath'
. F:\Crackdown\tools\machine-lock.ps1
$gpu = if ($Lane -eq 'B') { 'Radeon' } else { 'NVIDIA' }
$mask = if ($Lane -eq 'B') { 0x5000 } else { 0x0F00 }
$lockArgs = if ($Lane -eq 'A') { @{ Cores = 0x0F00 } } else { @{} }
$out = "$S\$Name-$Lane"
New-Item -ItemType Directory -Force $out | Out-Null
Invoke-WithMachineLock -Lane $Lane @lockArgs -Name "gpu-opt-drawpath draw ab $Lane" -ScriptBlock {
  for ($i = 0; $i -lt $Runs; ++$i) {
    foreach ($v in $(if ($i % 2) { $After, 'base' } else { 'base', $After })) {
      foreach ($t in @(@('gfx_draw_bench', "--frames 30 --draws 2000 $gpu"), @('gfx_cp_packet_tests', '--bench --timers off'), @('gfx_submit_tests', "--bench $gpu"))) {
        $p = Start-Process -FilePath "$S\$v\$($t[0]).exe" -ArgumentList $t[1] -NoNewWindow -PassThru -RedirectStandardOutput "$out\$($t[0])-$v-$i.txt" -RedirectStandardError "$out\$($t[0])-$v-$i.err"
        try { $p.ProcessorAffinity = [IntPtr]$mask } catch {}
        $p.WaitForExit()
      }
    }
  }
  foreach ($scene in $Scenes) {
   for ($i = 0; $i -lt $ExportsRuns; ++$i) {
    foreach ($v in $(if ($i % 2) { $After, 'base' } else { 'base', $After })) {
      $a = @('--bench', 'v2', '--scene', $scene, '--scale', '2', '--gpu', $gpu, "--any360_cpu_affinity=0x$('{0:X}' -f $mask)", '--json', "$out\$scene-$v-$i.json")
      if ($scene -eq 'exports-stream') { $a += @('--frames', '240') }
      & "$S\$v\any360_bench.exe" @a *> "$out\$scene-$v-$i.log"
    }
   }
  }
  'done' | Set-Content "$out\DONE.txt"
}
