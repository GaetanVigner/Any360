# The real main (its own program) against the PR's program, on the RTX, with a control: the PR's program again with an
# unused variable. Every launch gets a variable of the same length but the control, whose is longer.
. F:\Crackdown\tools\machine-lock.ps1
$root = 'F:\Crackdown\scratch\fn-handler\pr2'
while (-not (Test-Path "$root\truemain-runs.txt") -or -not (Select-String -Quiet '^s2 .* 12 exit' "$root\truemain-runs.txt")) { if (Test-Path "$root\rtx.stop") { exit 1 }; Start-Sleep 15 }  # after the Radeon's
function global:Others([int]$own) { $h = @{}; Get-CimInstance Win32_PerfRawData_PerfProc_Process | Where-Object { $_.Name -ne '_Total' -and $_.Name -ne 'Idle' -and $_.IDProcess -ne $own } | ForEach-Object { $h[[int]$_.IDProcess] = [double]$_.PercentProcessorTime / 1e7 }; $h }
$global:done = $false
while (-not $global:done) {
  while (Test-Path F:\Crackdown\scratch\ports-handler\runner\pause.flag) { Start-Sleep 20 }
  Invoke-WithMachineLock -Lane AB -Name 'fn pr2 rtx true main' -ScriptBlock {
    if (Test-Path F:\Crackdown\scratch\ports-handler\runner\pause.flag) { 'pause.flag went up: lanes given back'; return }
    $global:done = $true
    $out = 'F:\Crackdown\scratch\fn-handler\pr2\truemain-rtx'; New-Item -ItemType Directory -Force $out | Out-Null
    $smi = Start-Process nvidia-smi '--query-gpu=timestamp,clocks.gr,clocks.mem,temperature.gpu --format=csv,noheader -lms 500' -NoNewWindow -PassThru -RedirectStandardOutput "$out\clocks.csv"
    $rand = New-Object Random 7
    foreach ($scale in 1, 2) { for ($run = 1; $run -le 12; $run++) {
      foreach ($v in @('main', 'pr', 'control') | Sort-Object { $rand.Next() }) {
        Remove-Item Env:ANY360_TEST_*, Env:ANY360_HALF_COPY_DRAW, Env:ANY360_VIEWS_LOAD_COPY -ErrorAction SilentlyContinue
        if ($v -eq 'control') { $env:ANY360_TEST_NONE = '1' }
        $bin = if ($v -eq 'main') { 'bin-main' } else { 'bin3' }
        $log = "$out\s$scale-$v-$run.log"
        $o0 = Others 0; $t0 = Get-Date
        $proc = Start-Process "F:\Crackdown\scratch\fn-handler\pr2\$bin\gfx_replay.exe" "F:\Mirrorsedge\captures\elev_s1_multi.cap --gpu NVIDIA --scale $scale --bench --repeat 20" -NoNewWindow -PassThru -RedirectStandardOutput $log -RedirectStandardError "$log.err"
        $null = $proc.Handle
        if (-not $proc.WaitForExit(120000)) { $proc.Kill(); "TIMEOUT $log" }
        $wall = ((Get-Date) - $t0).TotalSeconds; $o1 = Others $proc.Id; $outside = 0.0
        foreach ($k in $o1.Keys) { $was = if ($o0.ContainsKey($k)) { $o0[$k] } else { 0 }; if ($o1[$k] -gt $was) { $outside += $o1[$k] - $was } }
        "s$scale $v $run exit $($proc.ExitCode) wall $([math]::Round($wall,1)) outside $([math]::Round($outside/$wall,2))$(if ($outside/$wall -gt 1) { ' DISTURBED' })"
      }
    } }
    Remove-Item Env:ANY360_TEST_* -ErrorAction SilentlyContinue
    $smi.Kill()
  } *>&1 | Tee-Object -FilePath "$root\truemain-rtx-runs.txt"
}
