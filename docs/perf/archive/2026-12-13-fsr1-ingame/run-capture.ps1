# One capture launch per title (NVIDIA, scale 1, linear), frames captured at the given seconds for gfx_replay --present.
param([Parameter(Mandatory)][string]$Title, [Parameter(Mandatory)][int[]]$At, [int]$Seconds = 120)
. F:\Crackdown\tools\machine-lock.ps1
Invoke-WithMachineLock -Lane A -Cores 0xFF -Name "fsr-ingame $Title capture" -ScriptBlock {
  & F:\Any360\fsr-ingame-work\fsr-ab.ps1 -Title $Title -Variants @('cap||') -Seconds $Seconds -Device NVIDIA `
    -Out F:\Any360\fsr-ingame-work\runs-capture.txt -CaptureAt $At -CaptureDir F:\Any360\fsr-ingame-work\captures
}
