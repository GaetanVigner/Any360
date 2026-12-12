param([string]$Tag = 'p1', [string[]]$Titles = @('crackdown', 'simpsons', 'tdu'))
$ErrorActionPreference = 'Stop'
. F:\Crackdown\tools\machine-lock.ps1
$root = "F:\Crackdown\scratch\fx-kernel\heap\$Tag"
New-Item -ItemType Directory -Force $root | Out-Null
$groups = '--any360_sys_groups=stateless,files,objects,threads,memory,xam,input,audio'
$global:Runs = @{
    crackdown = @{ exe = 'F:\Crackdown\crackdown-fxxdk\build-fxxdk\crackdown.exe'; after = 60; seconds = 80; wait = 160;
        args = @('--game_data_root=F:\Crackdown\crackdown-fxxdk\game\assets', '--crackdown_skip_launcher=true', '--crackdown_skip_intro=true',
                 '--crackdown_frame_rate=60', '--any360_gpu=true', $groups, '--crackdown_window_tag=fx-heap-study',
                 '--any360_input_script=12:start,16:a,20:a,24:a,28:a,32:a,40:a,50:a') }
    simpsons = @{ exe = 'F:\The simpsons\recomp-win\simpsons\out\build\win-amd64-relwithdebinfo\simpsons.exe'; after = 165; seconds = 25; wait = 220;
        args = @('--game_data_root=F:\The simpsons\recomp\gamedata', $groups,
                 (Get-Content 'F:\The simpsons\recomp-win\tools\any360-route.txt' -Raw).Trim()) }
    tdu = @{ exe = 'F:\TDU\TDURewrite\out\build\tdu.exe'; after = 40; seconds = 60; wait = 120;
        args = @('--any360_gpu=true', $groups) }
}
foreach ($t in $Titles) {
    $r = $global:Runs[$t]
    $out = Join-Path $root $t
    New-Item -ItemType Directory -Force (Join-Path $out 'user_data') | Out-Null
    $a = @($r.args) + @("--user_data_root=$out\user_data", "--any360_hitch_trace_folder=$out", "--any360_profile_after=$($r.after)", "--any360_profile_seconds=$($r.seconds)")
    $global:Launch = @{ exe = $r.exe; args = ($a | ForEach-Object { if ($_ -match ' ') { '"' + $_ + '"' } else { $_ } }); wait = $r.wait; out = $out; t = $t }
    Invoke-WithMachineLock -Lane AB -Name "fx-kernel heap study profile $t" -ScriptBlock {
        $l = $global:Launch
        $p = Start-Process -FilePath $l.exe -ArgumentList $l.args -WorkingDirectory (Split-Path $l.exe) -WindowStyle Minimized -PassThru
        $deadline = (Get-Date).AddSeconds($l.wait)
        while ((Get-Date) -lt $deadline -and -not $p.HasExited) {
            if (Test-Path (Join-Path $l.out 'profile.csv')) { Start-Sleep -Seconds 3; break }
            Start-Sleep -Seconds 2
        }
        $exited = $p.HasExited
        if (-not $p.HasExited) { Stop-Process -Id $p.Id -Force }
        "$($l.t): pid $($p.Id), exited by itself: $exited, profile: $(Test-Path (Join-Path $l.out 'profile.csv'))"
    }
}


