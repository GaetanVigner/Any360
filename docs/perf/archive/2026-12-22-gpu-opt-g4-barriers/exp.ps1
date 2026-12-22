param([int[]]$Exps = @(0, 1, 2, 4), [int]$Runs = 2, [string]$Out = 'g4exp', [string]$Bin = 'probe', [string]$Capture = 'F:\Split-Second\captures\ss_race.a360cap', [switch]$Digest, [int]$Scale = 2)
$S = 'F:\Crackdown\scratch\gpu-opt-drawpath'
. F:\Crackdown\tools\machine-lock.ps1
New-Item -ItemType Directory -Force "$S\$Out" | Out-Null
$n = [IO.Path]::GetFileNameWithoutExtension($Capture)
Invoke-WithMachineLock -Lane B -Cores 0x5000 -Name "gpu-opt-drawpath G4 $Out" -ScriptBlock {
  for ($i = 0; $i -lt $Runs; ++$i) {
    $order = if ($i % 2) { $Exps[($Exps.Count-1)..0] } else { $Exps }
    foreach ($e in $order) {
      $env:ANY360_EXP = "$e"
      $mode = if ($Digest) { '--digest' } else { '--bench --async --repeat 4' }
      $o = cmd.exe /c "start `"`" /b /wait /affinity 5000 $S\$Bin\gfx_replay.exe $Capture $mode --scale $Scale --gpu Radeon" 2>&1
      $o | Set-Content "$S\$Out\$n-s$Scale-e$e-$i.txt" -Encoding utf8
    }
  }
  Remove-Item Env:ANY360_EXP
}
'done'
