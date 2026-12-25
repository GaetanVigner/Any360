# gfx_resolve_bench timed, both lanes, no validation layer: per card one run of 200 resolves a case and path, then groups of 8
# (the program prints each group's median and its longest), the cards in turn, 4.5 min at most and nothing after 14:29:30.
$exe = 'F:\Any360\any360-fn-to10\out\sys\gfx\gfx_resolve_bench.exe'; $out = 'F:\Crackdown\scratch\fn-handler\gpu-finish\to10\timed'
$end = (Get-Date).Date.AddHours(14).AddMinutes(29).AddSeconds(30)
. F:\Crackdown\tools\machine-lock.ps1
$null = New-Item -ItemType Directory -Force $out; Get-ChildItem $out -File | Remove-Item
Remove-Item Env:VK_INSTANCE_LAYERS, Env:VK_LAYER_VALIDATE_SYNC -ErrorAction SilentlyContinue
function Get-Busy([int]$except) {
    $busy = @{}
    foreach ($p in Get-Process) { if ($p.Id -notin 0, $PID, $except) { try { $busy["$($p.ProcessName) $($p.Id)"] = $p.TotalProcessorTime.TotalSeconds } catch {} } }
    $busy
}
$minutes = [int][Math]::Max(1, [Math]::Floor(($end - (Get-Date)).TotalMinutes))
Invoke-WithMachineLock -Lane AB -TimeoutMinutes $minutes -Name 'gpu-finish resolve bench (5 min)' -ScriptBlock {
    $stop = (Get-Date).AddMinutes(4.5); if ($stop -gt $end) { $stop = $end }
    "$(Get-Date -Format T) lanes taken, stops at $($stop.ToString('T'))"
    $n = 0
    while ((Get-Date) -lt $stop) {
        foreach ($g in 'NVIDIA', 'Radeon') {
            $left = ($stop - (Get-Date)).TotalSeconds
            if ($left -lt 3) { break }
            $count = if ($n) { 8 } else { 200 }
            $log = "$out\$g-$('{0:000}' -f $n).txt"
            $before = Get-Busy 0; $watch = [Diagnostics.Stopwatch]::StartNew()
            $p = Start-Process $exe -ArgumentList "$g --bench $count" -WorkingDirectory (Split-Path $exe) -NoNewWindow -PassThru -RedirectStandardOutput $log
            $null = $p.Handle
            $late = -not $p.WaitForExit([int]($left * 1000))
            if ($late) { $p.Kill(); $p.WaitForExit() }
            $after = Get-Busy $p.Id; $seconds = $watch.Elapsed.TotalSeconds
            $used = @($after.Keys | ForEach-Object { [pscustomobject]@{ Name = $_; Cores = ($after[$_] - $(if ($before.ContainsKey($_)) { $before[$_] } else { 0 })) / $seconds } } | Sort-Object Cores -Descending)
            $others = ($used | Measure-Object Cores -Sum).Sum
            Add-Content -Encoding ascii $log ("run: {0}, {1:0.0} s, exit {2}, others {3:0.00} cores, {4}" -f $(if ($others -le 1) { 'quiet' } else { 'DISTURBED' }), $seconds, $(if ($late) { 'stopped' } else { $p.ExitCode }), $others, (($used | Select-Object -First 2 | ForEach-Object { "$($_.Name) $($_.Cores.ToString('0.00'))" }) -join ', '))
        }
        $n++
    }
    "$(Get-Date -Format T) done, $n rounds"
}
