# One launch of a heap-probe build: loading then gameplay, the probe's per-second lines in <out>\heap_probe.tsv.
param([string]$Title = 'simpsons', [string]$Tag = 'r1', [int]$Seconds = 210, [string]$Mask = '')
$ErrorActionPreference = 'Stop'
. F:\Crackdown\tools\machine-lock.ps1
$out = "F:\Crackdown\scratch\fx-kernel\heap\probe\$Tag\$Title"
New-Item -ItemType Directory -Force (Join-Path $out 'user_data') | Out-Null
$groups = '--any360_sys_groups=stateless,files,objects,threads,memory,xam,input,audio'
$runs = @{
    simpsons = @{ exe = 'F:\Crackdown\scratch\fx-kernel\sim-build\simpsons.exe'
        args = @('--game_data_root=F:\The simpsons\recomp\gamedata', $groups, (Get-Content 'F:\The simpsons\recomp-win\tools\any360-route.txt' -Raw).Trim()) }
    crackdown = @{ exe = 'F:\Crackdown\scratch\fx-kernel\cd-build\crackdown.exe'
        args = @('--game_data_root=F:\Crackdown\crackdown-fxxdk\game\assets', '--crackdown_skip_launcher=true', '--crackdown_skip_intro=true',
                 '--crackdown_frame_rate=60', '--any360_gpu=true', $groups, '--crackdown_window_tag=fx-heap-probe',
                 '--any360_input_script=12:start,16:a,20:a,24:a,28:a,32:a,40:a,50:a') }
    tdu = @{ exe = 'F:\Crackdown\scratch\fx-kernel\tdu-build\tdu.exe'; args = @('--game_data_root=F:\TDU\TDURewrite\game', '--any360_gpu=true', $groups) }
}
$r = $runs[$Title]
$a = @($r.args) + @("--user_data_root=$out\user_data", "--any360_hitch_trace_folder=$out")
if ($Mask) { $a += "--any360_cpu_affinity=$Mask" }
$global:L = @{ exe = $r.exe; args = ($a | ForEach-Object { if ($_ -match ' ') { '"' + $_ + '"' } else { $_ } }); out = $out; s = $Seconds; t = $Title }
$env:ANY360_HEAP_PROBE = Join-Path $out 'heap_probe.tsv'
$env:ANY360_PHYS_PROBE = Join-Path $out "phys_probe.tsv"
Assert-FreshBuild (Split-Path $r.exe)
Invoke-WithMachineLock -Lane A -Name "fx-kernel heap probe $Title" -ScriptBlock {
    $l = $global:L
    $p = Start-Process -FilePath $l.exe -ArgumentList $l.args -WorkingDirectory (Split-Path $l.exe) -WindowStyle Minimized -PassThru
    $deadline = (Get-Date).AddSeconds($l.s)
    while ((Get-Date) -lt $deadline -and -not $p.HasExited) { Start-Sleep -Seconds 2 }
    $exited = $p.HasExited
    $code = if ($exited) { $p.ExitCode } else { 'running' }
    if (-not $p.HasExited) { Stop-Process -Id $p.Id -Force }
    "$($l.t): pid $($p.Id), exited by itself: $exited ($code), probe lines: $(if (Test-Path (Join-Path $l.out 'heap_probe.tsv')) { (Get-Content (Join-Path $l.out 'heap_probe.tsv')).Count } else { 0 })"
}
