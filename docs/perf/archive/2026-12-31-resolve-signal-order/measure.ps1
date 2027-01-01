param([ValidateSet('count', 'tests', 'packets', 'off', 'on')][string]$Phase, [string]$Gpu = 'NVIDIA', [int]$Repeat = 8,
    [string[]]$Only = @(), [int]$Runs = 2)
$ErrorActionPreference = 'Continue'
. F:\Crackdown\tools\machine-lock.ps1
$base = 'F:\Crackdown\scratch\fn-handler\libs\lotC'; $out = "$base\runs"; $null = New-Item -ItemType Directory -Force $out
$lot = if ($Gpu -eq 'NVIDIA') { 'G' } else { 'R' }
$captures = @('F:\*\captures\*.a360cap', 'F:\*\*\captures\*.a360cap', 'D:\*\captures\*.a360cap',
    'D:\*\captures\*\*.a360cap', 'F:\Crackdown\scratch\port-*\cap*\*.a360cap') |
    ForEach-Object { Get-ChildItem $_ -File -ErrorAction SilentlyContinue } | Sort-Object FullName -Unique |
    Where-Object { $_.Length }
function Name($c) { $c.FullName -replace '^.:\\' -replace '[\\ :]', '_' -replace '\.a360cap$' }
if ($Only.Count) { $Only = @($Only | ForEach-Object { $_ -split ',' }); $captures = @($captures | Where-Object { $Only -contains (Name $_) }) }
function Start-Limited([string]$exe, [string[]]$arguments, [string]$dir, [string]$log, [int]$seconds = 480) {
    $clock = [Diagnostics.Stopwatch]::StartNew()
    $p = Start-Process $exe -ArgumentList $arguments -WorkingDirectory $dir -NoNewWindow -PassThru `
        -RedirectStandardOutput "$log.txt" -RedirectStandardError "$log.err"
    $null = $p.Handle; if (-not $p.WaitForExit($seconds * 1000)) { $p.Kill(); $p.WaitForExit() }
    "$(Split-Path $log -Leaf) exit $($p.ExitCode) in $([int]$clock.Elapsed.TotalSeconds) s" | Out-Host
}
function Replay([string]$side, $c, [string[]]$switches, [string]$log, [int]$passes) {
    $arguments = @("`"$($c.FullName)`"", '--gpu', $Gpu, '--async', '--bench', '--repeat', "$passes") + $switches
    Start-Limited "$base\$side\gfx_replay.exe" $arguments "$base\$side" "$out\$log"
}
switch ($Phase) {
    'count' {
        foreach ($c in $captures) {
            Invoke-Unlocked -Lot $lot -GameRun -Name 'signal order held count (untimed)' -ScriptBlock {
                Replay 'after' $c @('--wait-until-idle') "held-$(Name $c)-$Gpu" 1
            }
        }
    }
    'tests' {
        foreach ($side in 'after', 'nofix') {
            Invoke-WithMachineLock -Name "signal order render tests $side $Gpu" -Lot $lot -TimeoutMinutes 10 -ScriptBlock {
                Start-Limited "$base\$side\gfx_render_tests.exe" @($Gpu) 'F:\Any360\any360-fn-drawbuild\out\sys\gfx' "$out\render-$side-$Gpu"
            }
        }
    }
    'packets' {
        foreach ($n in 1..$Runs) {
            foreach ($side in 'before', 'after') {
                Invoke-WithMachineLock -Name "signal order packets $side $n" -Lot G -TimeoutMinutes 10 -ScriptBlock {
                    foreach ($case in 'SET_CONSTANT', 'LOAD_ALU_CONSTANT') {
                        Start-Limited "$base\$side\gfx_cp_packet_tests.exe" @('--bench', '--repeat', '5', '--case', $case) `
                            "$base\$side" "$out\packets-$case-$side-$n" 240
                    }
                }
            }
        }
    }
    'off' {
        foreach ($c in $captures) {
            foreach ($n in 1..$Runs) {
                foreach ($side in 'before', 'after') {
                    Invoke-WithMachineLock -Name "signal order off $side $Gpu" -Lot $lot -TimeoutMinutes 10 -ScriptBlock {
                        Replay $side $c @() "off-$(Name $c)-$Gpu-$side-$n" $Repeat
                    }
                }
            }
        }
    }
    'on' {
        foreach ($c in $captures) {
            foreach ($n in 1..$Runs) {
                foreach ($side in @{name = 'read'; switch = '--signals-when-read'}, @{name = 'kept'; switch = '--wait-until-idle'}) {
                    Invoke-WithMachineLock -Name "signal order on $($side.name) $Gpu" -Lot $lot -TimeoutMinutes 10 -ScriptBlock {
                        Replay 'after' $c @($side.switch) "on-$(Name $c)-$Gpu-$($side.name)-$n" $Repeat
                    }
                }
            }
        }
    }
}
