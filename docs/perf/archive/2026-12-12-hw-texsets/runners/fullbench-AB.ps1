param([int]$From = 1, [int]$To = 5, [string[]]$Scenes = @('city', 'exports', 'exports-stream', 'gpu', 'hdr', 'jobs', 'kernel', 'load', 'msaa', 'records', 'stream', 'xdk', 'xma'))
# hw-texsets full bench before/after under -Lane AB: one lock per round, lane A then lane B, order alternating by round.
$S = 'F:\Crackdown\scratch\hw-bindless-bda'
$global:FbScenes = $Scenes; $global:FbS = $S
. F:\Crackdown\tools\machine-lock.ps1
Assert-FreshBuild 'F:\Any360\any360-texsets\out\sys'
for ($global:FbR = $From; $global:FbR -le $To; $global:FbR++) {
    Invoke-WithMachineLock -Lane AB -Name "hw-texsets full bench AB round $global:FbR" -ScriptBlock {
        $order = if ($global:FbR % 2) { @('before', 'after') } else { @('after', 'before') }
        foreach ($lane in 'A', 'B') {
            $Out = "$($global:FbS)\fb$lane"; New-Item -ItemType Directory -Force $Out | Out-Null
            $extra = @(if ($lane -eq 'B') { '--gpu', 'Radeon', '--any360_cpu_affinity=0x5000' } else { '--any360_cpu_affinity=0x0F00' })
            foreach ($scene in $global:FbScenes) {
                foreach ($v in $order) {
                    $cache = Join-Path $Out "cache-$v"; New-Item -ItemType Directory -Force $cache | Out-Null
                    & "F:\Any360\any360-texsets\out\ab-$v\any360_bench.exe" --bench v2 --scene $scene --scale 2 @extra --cache $cache --timeout 300 --json "$Out\$scene-$v-$($global:FbR).json" *> "$Out\$scene-$v-$($global:FbR).log"
                }
            }
        }
    }
    "round $global:FbR done"
}
