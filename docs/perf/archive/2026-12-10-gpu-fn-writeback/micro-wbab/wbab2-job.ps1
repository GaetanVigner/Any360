# main vs branch vs memcpy per write-back shape of the bench's scenes, warm and cold, on one lane's cores.
param([ValidateSet('A', 'B')][string]$Lane = 'B', [string]$Out = 'wbab-B.txt')
. F:\Crackdown\tools\machine-lock.ps1
$exp = 'C:\Users\Gaetan\AppData\Local\Temp\claude\s\722390857496\scratchpad\exp'
$core = if ($Lane -eq 'B') { 0x1000 } else { 0x0100 }
$lockCores = if ($Lane -eq 'A') { @{ Cores = 0x0F00 } } else { @{} }
Invoke-WithMachineLock -Lane $Lane @lockCores -Name "gpu-fn-writeback wbab2 prefetch $Lane" -ScriptBlock {
  $shapes = @('64x64@0,0:64:4:c:2', '64x64@0,0:64:8:c:1', '64x64@0,0:64:4:f:2', '512x128@0,0:512:4:c:2',
    '256x256@0,0:256:4:c:2', '1280x720@0,0:1280:4:c:2', '1280x720@0,0:1280:4:u:2', '16x16@0,0:32:4:c:2', '3x7@5,1:32:4:c:2')
  $p = Start-Process -FilePath "$exp\wbab2.exe" -ArgumentList $shapes -NoNewWindow -PassThru -RedirectStandardOutput "$exp\$Out"
  $p.ProcessorAffinity = [IntPtr]$core
  $p.WaitForExit()
}
