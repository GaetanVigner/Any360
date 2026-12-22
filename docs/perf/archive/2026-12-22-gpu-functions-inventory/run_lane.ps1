param([ValidateSet("A", "B")][string]$Lane, [switch]$SkipBench, [switch]$SkipReplays)
. F:\Crackdown\tools\machine-lock.ps1
$cores = if ($Lane -eq 'A') { 0x0F00 } else { 0xF000 }
Invoke-WithMachineLock -Lane $Lane -Cores $cores -Name "gpu-inventory measure $Lane" -ScriptBlock {
    & F:\Crackdown\scratch\gpu-inventory\measure.ps1 -Lane $Lane -SkipBench:$SkipBench -SkipReplays:$SkipReplays
}
"lane $Lane finished $(Get-Date -Format s)" | Add-Content F:\Crackdown\scratch\gpu-inventory\runs.txt
