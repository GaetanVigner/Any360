. F:\Crackdown\tools\machine-lock.ps1
Invoke-WithMachineLock -Lane B -Cores 0xF000 -Name 'gpu-inventory mirrorsedge stall repro' -ScriptBlock {
    & F:\Crackdown\scratch\gpu-inventory\me_rerun.ps1
}
