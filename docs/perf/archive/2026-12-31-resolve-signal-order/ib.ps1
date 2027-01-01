. F:\Crackdown\tools\machine-lock.ps1
$base = 'F:\Crackdown\scratch\fn-handler\libs\lotC'; $dir = 'F:\Any360\any360-fn-drawbuild\out\sys\host\rexglue'
$null = New-Item -ItemType Directory -Force "$base\ib"
foreach ($card in @{lot = 'G'; gpu = 'NVIDIA'}, @{lot = 'R'; gpu = 'Radeon'}) {
    foreach ($n in 1..8) {
        foreach ($side in 'before', 'after') {
            Invoke-WithMachineLock -Name "signal order interrupt bench $side $($card.gpu)" -Lot $card.lot -TimeoutMinutes 10 -ScriptBlock {
                $log = "$base\ib\$($card.gpu)-$side-$n"
                $p = Start-Process "$dir\signal_order_$side.exe" -ArgumentList '--gpu', $card.gpu -WorkingDirectory $dir -NoNewWindow -PassThru `
                    -RedirectStandardOutput "$log.txt" -RedirectStandardError "$log.err"
                $null = $p.Handle; if (-not $p.WaitForExit(240000)) { $p.Kill(); $p.WaitForExit() }
                "$($card.gpu)-$side-$n exit $($p.ExitCode)"
            }
        }
    }
}
"ALLDONE"
