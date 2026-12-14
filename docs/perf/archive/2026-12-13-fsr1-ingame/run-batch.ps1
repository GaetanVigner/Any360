# Runs fsr-ab.ps1 under the machine lock (lane A for NVIDIA, AB for the Radeon on cores 0-7).
param([Parameter(Mandatory)][string]$Title, [Parameter(Mandatory)][string[]]$Variants, [int]$Seconds = 120,
      [string]$Device = 'NVIDIA', [string]$Out = 'F:\Any360\fsr-ingame-work\runs.txt')
. F:\Crackdown\tools\machine-lock.ps1
$lane = if ($Device -eq 'Radeon') { 'AB' } else { 'A' }
Invoke-WithMachineLock -Lane $lane -Cores 0xFF -Name "fsr-ingame $Title $Device" -ScriptBlock {
  & F:\Any360\fsr-ingame-work\fsr-ab.ps1 -Title $Title -Variants $Variants -Seconds $Seconds -Device $Device -Out $Out
}
