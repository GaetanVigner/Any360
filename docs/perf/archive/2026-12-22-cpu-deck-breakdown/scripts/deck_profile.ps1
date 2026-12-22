# cpu-perf: one Deck-shaped launch of a title (Radeon iGPU, physical cores 4-7 = 4 cores / 8 threads, mask 0xFF00),
# uncapped, minimized, on its route; sampled with tools/cpu_profile.ps1 (-Raw) over a gameplay window.
# Caller holds the machine lock (-Lane AB, -Cores 0x0F00): lane A's cores 8-11 + lane B's 12-15.
param([Parameter(Mandatory)][string]$Title, [Parameter(Mandatory)][string]$Out, [string]$Tag = 'p',
      [switch]$NoProfile, [string]$Exe = '', [string]$Mask = '0xFF00', [string]$Gpu = 'Radeon', [string[]]$Extra = @())
$ErrorActionPreference = 'Stop'
$prof = 'F:\Any360\any360-cpuperf\tools\cpu_profile.ps1'
$cfg = switch ($Title) {
  'mirrorsedge' { @{ exe = 'F:\Mirrorsedge\MirrorsEdgeRewrite\out\build-rel-0865\mirrorsedge.exe'; proc = 'mirrorsedge'
      args = @('--any360_input_replay=F:\Mirrorsedge\routes\route2.a360input', '--any360_input_record_from=0', '--mirrorsedge_frame_rate=0')
      start = 50; seconds = 40; kill = 112 } }
  'crackdown' { @{ exe = 'F:\Crackdown\crackdown-any360-sys\build-release\crackdown.exe'; proc = 'crackdown'
      args = @('--any360_input_script=12:start,16:a,20:a,24:a,28:a,32:a,40:a,50:a', '--crackdown_frame_rate=0', '--crackdown_skip_launcher=true', '--crackdown_skip_intro=true', '--any360_gpu=true', '--any360_sys_groups=stateless,files,objects,threads,memory,xam,input,audio', '--game_data_root=F:\Crackdown\crackdown-xbox360-recompiled\game\assets', '--user_data_root=F:\Crackdown\crackdown-any360-sys\build-release\user_data')
      start = 70; seconds = 40; kill = 130 } }
  'simpsons' { @{ exe = 'F:\The simpsons\recomp-shared-sdk\simpsons\out\build\simpsons.exe'; proc = 'simpsons'
      args = @((Get-Content 'F:\The simpsons\recomp-shared-sdk\tools\any360-route.txt' -Raw).Trim(), '--vsync=false', '--frame_rate=0', '--menu_frame_rate=60', '--unlocked_vblank_hz=1000')
      start = 160; seconds = 40; kill = 215 } }
  'splitsecond' { @{ exe = 'F:\Split-Second\SplitSecondRewrite\out\build-patchset\splitsecond.exe'; proc = 'splitsecond'
      args = @('--any360_input_replay=race_route.rec', '--any360_gpu_scale=1')
      start = 62; seconds = 30; kill = 125 } }
}
if ($Exe) { $cfg.exe = $Exe }
$build = Split-Path $cfg.exe
$logs = Join-Path $build 'logs'
if (Get-Process $cfg.proc -ErrorAction SilentlyContinue | Where-Object { $_.Path -eq $cfg.exe }) { "BUSY: $($cfg.exe) runs"; exit 2 }
New-Item -ItemType Directory -Force $Out | Out-Null
$before = @(Get-ChildItem $logs -Filter '*.log' -ErrorAction SilentlyContinue | ForEach-Object Name)
$a = @($cfg.args) + @('--any360_gpu_vblank_hz=1000', "--any360_gpu_device=$Gpu", "--any360_cpu_affinity=$Mask") + $Extra
$env:ANY360_PRESENT_MODE = 'immediate'
$p = Start-Process -FilePath $cfg.exe -ArgumentList $a -WorkingDirectory $build -WindowStyle Normal -PassThru
$t0 = Get-Date
$stem = Join-Path $Out "$Title-$Tag"
if (-not $NoProfile) {
  while (((Get-Date) - $t0).TotalSeconds -lt $cfg.start -and -not $p.HasExited) { Start-Sleep -Milliseconds 250 }
  if (-not $p.HasExited) {
    "profile from $([int]((Get-Date) - $t0).TotalSeconds) s" | Set-Content -Encoding ascii "$stem.window.txt"
    & powershell -NoProfile -ExecutionPolicy Bypass -File $prof -Pid $p.Id -Title $Title -Seconds $cfg.seconds -Raw "$stem.raw.csv" -RawOnly *> "$stem.profiler.log"
    "profile to $([int]((Get-Date) - $t0).TotalSeconds) s" | Add-Content -Encoding ascii "$stem.window.txt"
  }
}
while (((Get-Date) - $t0).TotalSeconds -lt $cfg.kill -and -not $p.HasExited) { Start-Sleep -Milliseconds 500 }
$exited = $p.HasExited
if (-not $exited) { $peak = [math]::Round((Get-Process -Id $p.Id).PrivateMemorySize64 / 1MB); Stop-Process -Id $p.Id -Force }
Start-Sleep -Seconds 2
$new = Get-ChildItem $logs -Filter '*.log' | Where-Object { $before -notcontains $_.Name } | Sort-Object LastWriteTime | Select-Object -Last 1
if ($new) { Copy-Item $new.FullName "$stem.log" }
$line = "=== $Title $Tag ($($new.Name)) t0 $($t0.ToString('HH:mm:ss.fff')) exited=$exited private=$peak MB"
$line | Add-Content -Encoding ascii "$stem.window.txt"
$line
