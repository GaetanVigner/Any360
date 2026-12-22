. F:\Crackdown\tools\machine-lock.ps1
Invoke-WithMachineLock -Lane B -Cores 0xF000 -Name 'gpu-inventory mirrorsedge in game' -ScriptBlock {
    & F:\Crackdown\scratch\gpu-inventory\me_lane_b.ps1 -Variants @('default') -Runs 1
    & F:\Crackdown\scratch\gpu-inventory\me_lane_b.ps1 -Variants @('uncapped-s1', 'uncapped-s2') -Runs 5
}
