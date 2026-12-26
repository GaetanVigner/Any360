# F106 (fn-edram-order) against main's own program, both cards, scales 1 and 2, with a control (its program again), shuffled in each round.
. F:\Crackdown\tools\machine-lock.ps1
$root = 'F:\Crackdown\scratch\fn-handler\edram'; $began = Get-Date
while (Test-Path F:\Crackdown\scratch\ports-handler\runner\pause.flag) { Start-Sleep 20 }
Invoke-Unlocked -Lot C -Jobs 4 -Name 'fn edram replay build' -ScriptBlock {
  & F:\Any360\any360-fn-edram-order\bench\build.ps1 -BuildDir F:\Any360\any360-fn-edram-order\out\bench -Jobs 4 -Target gfx_replay
} *> "$root\build.log"
$exe = 'F:\Any360\any360-fn-edram-order\out\bench\gfx\gfx_replay.exe'
if (-not (Test-Path $exe) -or (Get-Item $exe).LastWriteTime -lt $began) { 'BUILD FAILED'; Get-Content "$root\build.log" -Tail 15; exit 1 }
New-Item -ItemType Directory -Force "$root\bin" | Out-Null
Copy-Item "F:\Crackdown\scratch\fn-handler\pr2\bin\*.dll", $exe "$root\bin"
function global:Others([int]$own) { $h = @{}; Get-CimInstance Win32_PerfRawData_PerfProc_Process | Where-Object { $_.Name -ne '_Total' -and $_.Name -ne 'Idle' -and $_.IDProcess -ne $own } | ForEach-Object { $h[[int]$_.IDProcess] = [double]$_.PercentProcessorTime / 1e7 }; $h }
$global:done = $false
while (-not $global:done) {
  while (Test-Path F:\Crackdown\scratch\ports-handler\runner\pause.flag) { Start-Sleep 20 }
  Invoke-WithMachineLock -Lane AB -Name 'fn edram order timed' -ScriptBlock {
    if (Test-Path F:\Crackdown\scratch\ports-handler\runner\pause.flag) { 'pause.flag went up: lanes given back'; return }
    $global:done = $true
    $out = 'F:\Crackdown\scratch\fn-handler\edram\timed'; New-Item -ItemType Directory -Force $out | Out-Null
    $rand = New-Object Random 7
    foreach ($gpu in 'NVIDIA', 'Radeon') { foreach ($scale in 1, 2) { for ($run = 1; $run -le 12; $run++) {
      foreach ($v in @('main', 'fix', 'control') | Sort-Object { $rand.Next() }) {
        Remove-Item Env:ANY360_TEST_*, Env:ANY360_HALF_COPY_DRAW, Env:ANY360_VIEWS_LOAD_COPY -ErrorAction SilentlyContinue
        if ($v -eq 'control') { $env:ANY360_TEST_NONE = '1' }
        $bin = if ($v -eq 'main') { 'pr2\bin-main' } else { 'edram\bin' }
        $log = "$out\$gpu-s$scale-$v-$run.log"
        $o0 = Others 0; $t0 = Get-Date
        $proc = Start-Process "F:\Crackdown\scratch\fn-handler\$bin\gfx_replay.exe" "F:\Mirrorsedge\captures\elev_s1_multi.cap --gpu $gpu --scale $scale --bench --repeat $(if ($gpu -eq 'NVIDIA') { 20 } else { 6 })" -NoNewWindow -PassThru -RedirectStandardOutput $log -RedirectStandardError "$log.err"
        $null = $proc.Handle
        if (-not $proc.WaitForExit(120000)) { $proc.Kill(); "TIMEOUT $log" }
        $wall = ((Get-Date) - $t0).TotalSeconds; $o1 = Others $proc.Id; $outside = 0.0
        foreach ($k in $o1.Keys) { $was = if ($o0.ContainsKey($k)) { $o0[$k] } else { 0 }; if ($o1[$k] -gt $was) { $outside += $o1[$k] - $was } }
        "$gpu s$scale $v $run exit $($proc.ExitCode) wall $([math]::Round($wall,1)) outside $([math]::Round($outside/$wall,2))$(if ($outside/$wall -gt 1) { ' DISTURBED' })"
      }
    } } }
    Remove-Item Env:ANY360_TEST_* -ErrorAction SilentlyContinue
  } *>&1 | Tee-Object -FilePath "$root\timed-runs.txt"
}
