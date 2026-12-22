# Fable II minimized A/B of any360_sys_yield_pacing on the Bowerstone route: $Runs launches a variant, alternating,
# each $Seconds long; writes "=== <variant> (<log>)" lines for tools/frame_lows.py to $Out.
param([long]$Mask = 0xFF, [string]$Device = '', [int]$Runs = 5, [int]$Seconds = 315, [string]$Out,
      [string]$Build = 'F:\Fable2\Fable2Rewrite\out\build-yield', [int]$ShotAt = 0, [int]$Shift = 0)
$dir = 'F:\Crackdown\scratch\functions-handler\yield-ab'
$presses = @(@(42, 'a'), @(46, 'a'), @(54, 'left'), @(57, 'a'), @(66, 'a'), @(78, 'a'), @(92, 'a'), @(110, 'a')) |
  ForEach-Object { '{0}:{1}/200' -f ($_[0] + $Shift), $_[1] }
$route = '--any360_input_script=' + ($presses -join ',') + ' ' +
         "--any360_input_replay=$dir\walk-profile.rec --any360_input_record_from=$(215 + $Shift)"
$Seconds += $Shift
$variants = @('--any360_sys_yield_pacing=false', '--any360_sys_yield_pacing=true')
if ($ShotAt) { $variants = @('--any360_sys_yield_pacing=false'); $Runs = 1 }
$shot = "$dir\shot.png"
$logs = Join-Path $Build 'logs'
for ($r = 0; $r -lt $Runs; $r++) {
  foreach ($v in $variants) {
    $before = @(Get-ChildItem $logs -Filter *.log -ErrorAction SilentlyContinue | Select-Object -Expand Name)
    $a = @('--game_data_root=F:\Fable2\game', '--vsync=false', '--any360_gpu_vblank_hz=1000',
           ('--any360_cpu_affinity=0x{0:X}' -f $Mask), $v) + ($route -split ' ')
    if ($Device) { $a += "--any360_gpu_device=$Device" }
    if ($ShotAt) { $a += "--any360_gpu_screenshot=$shot"; Remove-Item "$shot*", "$dir\shot-*.png" -ErrorAction SilentlyContinue }
    $p = Start-Process -FilePath (Join-Path $Build 'fable2.exe') -ArgumentList $a -WorkingDirectory $Build -WindowStyle Minimized -PassThru
    for ($i = 0; $i -lt $Seconds -and -not $p.HasExited; $i++) {
      Start-Sleep -Seconds 1
      if ($ShotAt -and $i -eq $ShotAt) { New-Item -ItemType File -Force "$shot.go" | Out-Null; Start-Sleep 3; $i += 3
        if (Test-Path $shot) { Move-Item -Force $shot "$dir\shot-$ShotAt.png" } }
    }
    if (-not $p.HasExited) { Stop-Process -Id $p.Id -Force } else { "exited early (code 0x{0:X})" -f $p.ExitCode }
    Start-Sleep -Seconds 3
    $log = Get-ChildItem $logs -Filter *.log -ErrorAction SilentlyContinue | Where-Object { $before -notcontains $_.Name } |
      Sort-Object LastWriteTime | Select-Object -Last 1
    $line = "=== $v ($($log.Name))"
    $line; Add-Content -Path $Out -Value $line
  }
}
