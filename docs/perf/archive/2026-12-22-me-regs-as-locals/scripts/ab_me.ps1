# cpu-perf: ME A/B of the registers-as-locals codegen, lane A (NVIDIA, cores 0-3 = 4c/8t), minimized, uncapped, on route2.
param([int]$Runs = 5, [string]$Out = 'F:\Crackdown\scratch\cpu-perf\ab-locals', [string[]]$Variants = @('me-a','me-b'))
. F:\Crackdown\tools\machine-lock.ps1
Invoke-WithMachineLock -Lane A -Cores 0xFF -Name 'cpu-perf ME registers-as-locals A/B' -ScriptBlock {
  for ($i = 1; $i -le $Runs; $i++) {
    foreach ($v in $Variants) {
      & F:\Crackdown\scratch\cpu-perf\deck_profile.ps1 -Title mirrorsedge -Out $Out -Tag "$v-$i" -NoProfile -Style Minimized -Mask 0xFF -Gpu NVIDIA -Exe "F:\Crackdown\scratch\cpu-perf\$v\out\build\mirrorsedge.exe"
    }
  }
}
'done' | Set-Content "$Out\DONE.txt"
