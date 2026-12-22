param([int[]]$Exps = @(0, 1, 2, 4), [int]$Runs = 2, [string]$Out = 'g4exp', [string]$Bin = 'probe', [string]$Capture = 'F:\Split-Second\captures\ss_race.a360cap', [switch]$Digest, [int]$Scale = 2)
$S = 'F:\Crackdown\scratch\gpu-opt-drawpath'
. F:\Crackdown\tools\machine-lock.ps1
New-Item -ItemType Directory -Force "$S\$Out" | Out-Null
$n = [IO.Path]::GetFileNameWithoutExtension($Capture)
Invoke-WithMachineLock -Lot R -Name "gpu-opt-drawpath G4 $Out" -ScriptBlock {
  for ($i = 0; $i -lt $Runs; ++$i) {
    $order = if ($i % 2) { $Exps[($Exps.Count-1)..0] } else { $Exps }
    foreach ($e in $order) {
      $env:ANY360_EXP = "$e"
      $mode = if ($Digest) { '--digest' } else { '--bench --async --repeat 4' }
      $f = "$S\$Out\$n-s$Scale-e$e-$i.txt"
      $p = Start-Process -FilePath "$S\$Bin\gfx_replay.exe" -ArgumentList "$Capture $mode --scale $Scale --gpu Radeon" -RedirectStandardOutput $f -RedirectStandardError "$f.err" -NoNewWindow -PassThru
      $p.ProcessorAffinity = 0xF000
      if (-not $p.WaitForExit(360000)) { $p.Kill(); 'TIMEOUT' | Add-Content $f }
      "exit $($p.ExitCode)" | Add-Content $f
    }
  }
  Remove-Item Env:ANY360_EXP
}
'done'
