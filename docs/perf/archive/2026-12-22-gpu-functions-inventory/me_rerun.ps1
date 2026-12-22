# Mirror's Edge uncapped s1 stall repro for the GPU handler (caller holds -Lane B): ANY360_GPU_CHECKPOINTS=1,
# exit codes, any360_exit.txt, and one GPU capture triggered at $CaptureAt s of launch 1.
param([int]$Runs = 3, [int]$Seconds = 130, [int]$CaptureAt = 35,
      [string]$Out = 'F:\Crackdown\scratch\gpu-inventory\me2')
$ErrorActionPreference = 'Continue'
$build = 'F:\Mirrorsedge\me-gpuinv\out\build'
$logs = Join-Path $build 'logs'
New-Item -ItemType Directory -Force $Out, $logs | Out-Null
$env:ANY360_GPU_CHECKPOINTS = '1'
$cap = Join-Path $Out 'uncapped-s1-stall.a360cap'
for ($r = 1; $r -le $Runs; $r++) {
    if (Get-Process mirrorsedge -ErrorAction SilentlyContinue) { "BUSY r$r" | Add-Content "$Out\log.txt"; continue }
    Remove-Item (Join-Path $logs 'any360_exit.txt') -ErrorAction SilentlyContinue
    $before = @(Get-ChildItem $logs -Filter 'mirrorsedge_*.log' | ForEach-Object Name)
    $al = @('--game_data_root=F:\Mirrorsedge\game', '--any360_input_replay=F:\Mirrorsedge\routes\route2.a360input',
              '--any360_input_record_from=0', '--any360_gpu_device=Radeon', '--any360_cpu_affinity=0xF000',
              '--mirrorsedge_frame_rate=0', '--any360_gpu_vblank_hz=1000')
    if ($r -eq 1) { $al += "--any360_gpu_capture=$cap" }
    $p = Start-Process -FilePath (Join-Path $build 'mirrorsedge.exe') -ArgumentList $al `
        -WorkingDirectory $build -WindowStyle Minimized -PassThru
    $h = $p.Handle
    $t0 = Get-Date; $peak = 0; $triggered = $false
    while (((Get-Date) - $t0).TotalSeconds -lt $Seconds -and -not $p.HasExited) {
        Start-Sleep -Seconds 1
        if ($r -eq 1 -and -not $triggered -and ((Get-Date) - $t0).TotalSeconds -ge $CaptureAt) {
            New-Item -ItemType File "$cap.go" -Force | Out-Null; $triggered = $true
        }
        try { $peak = [math]::Max($peak, (Get-Process -Id $p.Id).PrivateMemorySize64 / 1MB) } catch {}
    }
    $exited = $p.HasExited
    $secs = [math]::Round(((Get-Date) - $t0).TotalSeconds)
    if (-not $exited) { Stop-Process -Id $p.Id -Force }
    $p.WaitForExit(5000) | Out-Null
    $code = $p.ExitCode
    Start-Sleep -Seconds 2
    $new = Get-ChildItem $logs -Filter 'mirrorsedge_*.log' | Where-Object { $before -notcontains $_.Name } |
        Sort-Object LastWriteTime | Select-Object -Last 1
    if ($new) { Copy-Item $new.FullName "$Out\uncapped-s1-r$r.log" }
    $exit = Join-Path $logs 'any360_exit.txt'
    if (Test-Path $exit) { Copy-Item $exit "$Out\any360_exit-r$r.txt" }
    "r$r log $($new.Name) exited=$exited after ${secs}s code=$code (0x$('{0:X8}' -f $code)) exit_trace=$(Test-Path $exit) peak=$([math]::Round($peak)) MB $(Get-Date -Format s)" |
        Add-Content "$Out\log.txt"
}
"done $(Get-Date -Format s)" | Add-Content "$Out\log.txt"
