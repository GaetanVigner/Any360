# Mirror's Edge in game on lane B (caller holds -Lane B): route2 replay, minimized, Radeon, cores 0xF000.
# Variants run alternating; each launch killed after $Seconds; logs copied to $Out\<tag>.log.
param([string[]]$Variants = @('default', 'uncapped-s1', 'uncapped-s2'), [int]$Runs = 5, [int]$Seconds = 130,
      [string]$Out = 'F:\Crackdown\scratch\gpu-inventory\me')
$ErrorActionPreference = 'Continue'
$build = 'F:\Mirrorsedge\me-gpuinv\out\build'
$logs = Join-Path $build 'logs'
New-Item -ItemType Directory -Force $Out, $logs | Out-Null
$common = @('--game_data_root=F:\Mirrorsedge\game', '--any360_input_replay=F:\Mirrorsedge\routes\route2.a360input',
            '--any360_input_record_from=0', '--any360_gpu_device=Radeon', '--any360_cpu_affinity=0xF000')
$extra = @{
    'default'     = @()
    'uncapped-s1' = @('--mirrorsedge_frame_rate=0', '--any360_gpu_vblank_hz=1000')
    'uncapped-s2' = @('--mirrorsedge_frame_rate=0', '--any360_gpu_vblank_hz=1000', '--any360_gpu_scale=2')
    'workaround-vsync' = @('--mirrorsedge_frame_rate=0', '--any360_gpu_vblank_hz=1000', '--any360_gpu_scale=2', '--vsync=true')
    'profile-s1'  = @('--mirrorsedge_frame_rate=0', '--any360_gpu_vblank_hz=1000', '--any360_gpu_profile=true')
}
for ($r = 1; $r -le $Runs; $r++) {
    foreach ($v in $Variants) {
        if (Get-Process mirrorsedge -ErrorAction SilentlyContinue) { "BUSY $v r$r" | Add-Content "$Out\log.txt"; continue }
        $before = @(Get-ChildItem $logs -Filter 'mirrorsedge_*.log' | ForEach-Object Name)
        $p = Start-Process -FilePath (Join-Path $build 'mirrorsedge.exe') -ArgumentList ($common + $extra[$v]) `
            -WorkingDirectory $build -WindowStyle Minimized -PassThru
        $t0 = Get-Date; $peak = 0
        while (((Get-Date) - $t0).TotalSeconds -lt $Seconds -and -not $p.HasExited) {
            Start-Sleep -Seconds 1
            try { $peak = [math]::Max($peak, (Get-Process -Id $p.Id).PrivateMemorySize64 / 1MB) } catch {}
        }
        $exited = $p.HasExited
        if (-not $exited) { Stop-Process -Id $p.Id -Force }
        Start-Sleep -Seconds 2
        $new = Get-ChildItem $logs -Filter 'mirrorsedge_*.log' | Where-Object { $before -notcontains $_.Name } |
            Sort-Object LastWriteTime | Select-Object -Last 1
        if ($new) { Copy-Item $new.FullName "$Out\$v-r$r.log" }
        "$v r$r log $($new.Name) exited=$exited peak=$([math]::Round($peak)) MB $(Get-Date -Format s)" | Add-Content "$Out\log.txt"
    }
}
"done $(Get-Date -Format s)" | Add-Content "$Out\log.txt"
