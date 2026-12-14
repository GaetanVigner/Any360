# FSR 1 in-game A/B: launches a title in a VISIBLE window whose client area is held at $Width x $Height, uncapped,
# once per variant in the order given, and prints "=== <variant> (<log>)" for Any360's tools/frame_lows.py.
# A variant: "<name>|<ENV=V;ENV2=V2>|<extra args>".
param([Parameter(Mandatory)][ValidateSet('crackdown', 'simpsons')][string]$Title, [string[]]$Variants,
      [int]$Seconds = 120, [long]$Affinity = 0xFF, [string]$Device = 'NVIDIA', [int]$Width = 1920, [int]$Height = 1080,
      [string]$Out = 'F:\Any360\fsr-ingame-work\runs.txt', [int[]]$CaptureAt = @(), [string]$CaptureDir = '')
Add-Type -Namespace W -Name U -MemberDefinition @'
[System.Runtime.InteropServices.DllImport("user32.dll")] public static extern bool SetWindowPos(System.IntPtr h, System.IntPtr a, int x, int y, int cx, int cy, uint f);
[System.Runtime.InteropServices.DllImport("user32.dll")] public static extern bool GetClientRect(System.IntPtr h, out RECT r);
[System.Runtime.InteropServices.DllImport("user32.dll")] public static extern bool GetWindowRect(System.IntPtr h, out RECT r);
[System.Runtime.InteropServices.DllImport("user32.dll")] public static extern bool IsIconic(System.IntPtr h);
[System.Runtime.InteropServices.DllImport("user32.dll")] public static extern bool ShowWindow(System.IntPtr h, int c);
public struct RECT { public int Left, Top, Right, Bottom; }
'@
function Set-ClientSize([IntPtr]$h) {
  if ([W.U]::IsIconic($h)) { [void][W.U]::ShowWindow($h, 4) }
  $c = New-Object W.U+RECT; $r = New-Object W.U+RECT
  [void][W.U]::GetClientRect($h, [ref]$c); [void][W.U]::GetWindowRect($h, [ref]$r)
  $cw = $c.Right - $c.Left; $ch = $c.Bottom - $c.Top
  if ($cw -eq $Width -and $ch -eq $Height) { return $true }
  $ww = ($r.Right - $r.Left) - $cw + $Width; $wh = ($r.Bottom - $r.Top) - $ch + $Height
  [void][W.U]::SetWindowPos($h, [IntPtr]::Zero, 40, 40, $ww, $wh, 0x0014)  # NOZORDER | NOACTIVATE
  return $false
}
if ($Title -eq 'crackdown') {
  $wt = 'F:\Crackdown\crackdown-fsr'; $Build = "$wt\build-fsr"; $exe = 'crackdown.exe'; $logs = "$Build\logs"; $logFilter = '*.log'
  $base = @("--game_data_root=$wt\game\assets", "--user_data_root=$Build\user_data", '--crackdown_skip_launcher=true',
    '--crackdown_skip_intro=true', '--any360_gpu=true', '--any360_sys_groups=stateless,files,objects,threads,memory,xam,input,audio',
    '--crackdown_frame_rate=0', '--any360_gpu_vblank_hz=1000', '--any360_input_script=12:start,16:a,20:a,24:a,28:a,32:a,40:a,50:a')
} else {
  $repo = 'F:\The simpsons\recomp-refresh'; $Build = "$repo\simpsons\out\build-fsr"; $exe = 'simpsons.exe'; $logs = "$Build\logs"
  $logFilter = 'simpsons_*.log'; $userData = "$Build\user_data_ab"
  $base = @("--game_data_root=`"F:\The simpsons\recomp\gamedata`"", "--user_data_root=`"$userData`"", '--any360_gpu=true',
    '--any360_sys_groups=stateless,files,objects,threads,memory,xam,input,audio', '--vsync=false', '--frame_rate=0',
    '--menu_frame_rate=0', '--any360_gpu_vblank_hz=1000') + @((Get-Content "$repo\tools\any360-route.txt") -split ' ' | Where-Object { $_ })
}
foreach ($v in $Variants) {
  $name, $envs, $extra = $v -split '\|', 3
  $before = @(Get-ChildItem $logs -Filter $logFilter -ErrorAction SilentlyContinue | ForEach-Object { $_.Name })
  if ($Title -eq 'simpsons') { Remove-Item -Recurse -Force (Join-Path $userData '*') -ErrorAction SilentlyContinue; New-Item -ItemType Directory -Force $userData | Out-Null }
  foreach ($k in 'ANY360_UPSCALE', 'ANY360_FSR_SHARPNESS') { Remove-Item "Env:$k" -ErrorAction SilentlyContinue }
  $env:ANY360_PRESENT_MODE = 'immediate'
  foreach ($e in ($envs -split ';' | Where-Object { $_ })) { $k, $val = $e -split '=', 2; Set-Item "Env:$k" $val }
  $arguments = $base + @($extra -split ' ' | Where-Object { $_ }) + @("--any360_gpu_device=$Device", ('--any360_cpu_affinity=0x{0:X}' -f $Affinity))
  $cap = $null
  if ($CaptureAt.Count) {
    New-Item -ItemType Directory -Force $CaptureDir | Out-Null
    $cap = Join-Path $CaptureDir "$Title.a360cap"
    $arguments += @("--any360_gpu_capture=$cap", '--any360_gpu_capture_kicks=12')
  }
  $p = Start-Process -FilePath (Join-Path $Build $exe) -ArgumentList $arguments -WorkingDirectory $Build -PassThru
  $sized = 0
  for ($i = 0; $i -lt $Seconds -and -not $p.HasExited; $i++) {
    Start-Sleep -Seconds 1
    $p.Refresh()
    if ($p.MainWindowHandle -ne [IntPtr]::Zero) { if (Set-ClientSize $p.MainWindowHandle) { $sized++ } }
    if ($cap -and $CaptureAt -contains $i) {
      $done = @($CaptureAt | Where-Object { $_ -lt $i } | Sort-Object)
      if ($done.Count -and (Test-Path $cap)) { Move-Item -Force $cap (Join-Path $CaptureDir "$Title-$name-t$($done[-1]).a360cap") }
      New-Item -ItemType File -Force "$cap.go" | Out-Null
    }
  }
  if (-not $p.HasExited) { Stop-Process -Id $p.Id -Force } else { "exited (code $($p.ExitCode))" }
  if ($cap -and (Test-Path $cap)) { Start-Sleep -Seconds 2; Move-Item -Force $cap (Join-Path $CaptureDir "$Title-$name-t$(($CaptureAt | Sort-Object)[-1]).a360cap") }
  Start-Sleep -Seconds 3
  $log = Get-ChildItem $logs -Filter $logFilter | Where-Object { $before -notcontains $_.Name } | Sort-Object LastWriteTime | Select-Object -Last 1
  $line = "=== $name ($($log.Name))"
  $line; Add-Content -Path $Out -Value $line
  $l = Get-Content $log.FullName
  "  seconds at ${Width}x${Height}: $sized; " + (($l | Select-String 'swapchain' | Select-Object -Last 1).Line -replace '^.*Any360:', 'Any360:')
  $l | Select-String 'Any360: [0-9.]+ FPS; per frame' | Select-Object -Last 1 | ForEach-Object { $x = $_.Line; $x.Substring($x.IndexOf('Any360:'), [Math]::Min(140, $x.Length - $x.IndexOf('Any360:'))) }
  $l | Select-String 'Any360: [0-9.]+ FPS with the diagnostics off' | Select-Object -Last 1 | ForEach-Object { $x = $_.Line; $x.Substring($x.IndexOf('Any360:')) }
}
Get-CimInstance Win32_Process -Filter "name = '$exe'" | Where-Object { $_.CommandLine -like "*$Build*" } | ForEach-Object { Stop-Process -Id $_.ProcessId -Force; 'killed stray' }
