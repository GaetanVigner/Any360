param([string[]]$Targets = @('any360_bench', 'gfx_replay'))
# Builds any360_bench and gfx_replay in F:\Any360\any360-gpuinv\out\bench, unlocked.
$log = 'F:\Crackdown\scratch\gpu-inventory\build.log'
"start $(Get-Date -Format s) $(git -C F:\Any360\any360-gpuinv log --oneline -1)" | Set-Content $log
. F:\Crackdown\tools\machine-lock.ps1
Invoke-Unlocked -Name 'gpu-inventory build' -ScriptBlock {
    foreach ($t in $Targets) {
        & F:\Any360\any360-gpuinv\bench\build.ps1 -Jobs 2 -Target $t *>&1 | Out-File -Append 'F:\Crackdown\scratch\gpu-inventory\build.log' -Encoding utf8
        "target $t exit $LASTEXITCODE" | Add-Content 'F:\Crackdown\scratch\gpu-inventory\build.log'
    }
}
"done $(Get-Date -Format s)" | Add-Content $log
