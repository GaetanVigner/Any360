param([string]$Title = 'tdu', [int]$Seconds = 300, [string]$Order = 'base,compact,compact,base,base,compact,compact,base,base,compact', [string]$Mask = '0xFF', [string]$Tag = '')
$S = 'F:\Crackdown\scratch\cpu-dispatch'
$groups = '--any360_gpu=true', '--any360_sys_groups=stateless,files,objects,threads,memory,xam,input,audio'
$common = $groups + "--any360_cpu_affinity=$Mask", '--any360_gpu_scale=2', '--any360_gpu_vblank_hz=1000', '--vsync=false'
. F:\Crackdown\tools\machine-lock.ps1
Invoke-WithMachineLock -Lane AB -Name "cpu-dispatch A/B $Title" -ScriptBlock {
    $env:ANY360_PRESENT_MODE = 'immediate'
    $n = @{}
    foreach ($v in $Order -split ',') {
        $n[$v] = 1 + [int]$n[$v]
        if ($Title -eq 'tdu') {
            $exe = "F:\Any360\sdk-dispatch\tdu-$v\out\build\tdu.exe"
            $args_ = $common + '--any360_input_script=15:start/600,20:start/600,25:start/600,30:start/600,40:start/600,50:start/600,60:start/600,100:a/600,160:b,166:b'
        } else {
            $exe = "F:\Any360\sdk-dispatch\simpsons-$v\simpsons\out\build\rwdi\simpsons.exe"
            $ud = Join-Path (Split-Path $exe) 'user_data_ab'
            if (Test-Path $ud) { Remove-Item (Join-Path $ud '*') -Recurse -Force -ErrorAction SilentlyContinue } else { New-Item -ItemType Directory $ud | Out-Null }
            $route = (Get-Content 'F:\Any360\sdk-dispatch\simpsons-base\tools\any360-route.txt' -Raw).Trim()
            $args_ = $common + '--game_data_root="F:\The simpsons\recomp\gamedata"', "--user_data_root=`"$ud`"", '--frame_rate=0', '--menu_frame_rate=0', $route
        }
        $dir = Split-Path $exe
        $logDir = Join-Path $dir 'logs'
        $before = @(Get-ChildItem $logDir -File -ErrorAction SilentlyContinue | ForEach-Object FullName)
        $p = Start-Process -FilePath $exe -ArgumentList $args_ -WorkingDirectory $dir -WindowStyle Minimized -PassThru
        Start-Sleep -Milliseconds 500
        try { $p.ProcessorAffinity = [IntPtr][Convert]::ToInt64($Mask, 16) } catch {}
        $peakWs = 0; $peakPriv = 0
        $deadline = (Get-Date).AddSeconds($Seconds)
        while ((Get-Date) -lt $deadline -and -not $p.HasExited) {
            Start-Sleep -Seconds 2
            try { $p.Refresh(); $peakWs = [Math]::Max($peakWs, $p.WorkingSet64); $peakPriv = [Math]::Max($peakPriv, $p.PrivateMemorySize64) } catch {}
        }
        $exited = $p.HasExited
        if (-not $exited) { Stop-Process -Id $p.Id -Force; $p.WaitForExit(10000) | Out-Null }
        $log = Get-ChildItem $logDir -File -ErrorAction SilentlyContinue | Where-Object { $before -notcontains $_.FullName } | Sort-Object LastWriteTime | Select-Object -Last 1
        $copy = Join-Path $S ("ab_{0}{3}_{1}_run{2}.log" -f $Title, $v, $n[$v], $Tag)
        if ($log) { Copy-Item $log.FullName $copy -Force }
        "{0} {1} run {2}: exited early={3} peak working set {4:N0} MB, peak private {5:N0} MB, log {6}" -f $Title, $v, $n[$v], $exited, ($peakWs / 1MB), ($peakPriv / 1MB), $(if ($log) { $copy } else { 'none' })
    }
}


