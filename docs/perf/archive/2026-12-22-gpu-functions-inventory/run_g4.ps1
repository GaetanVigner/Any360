# G4 split ("other" GPU kind by site, diag build) and replay allocations per pass (repeat 1 vs 3), lanes B then A.
param([string[]]$Lanes = @('B', 'A'))
& F:\Crackdown\scratch\gpu-inventory\build.ps1 -Targets @('gfx_replay')
. F:\Crackdown\tools\machine-lock.ps1
$caps = @('F:\Split-Second\captures\ss_race.a360cap', 'F:\FarCry3\captures\fc3-0.1.968\fc3_ingame_0.1.968.a360cap',
          'F:\Crackdown\captures\city.a360cap', 'F:\Mirrorsedge\captures\elev_s1_multi.cap')
foreach ($lane in $Lanes) {
    $cores = if ($lane -eq 'A') { 0x0F00 } else { 0xF000 }
    $hex = if ($lane -eq 'A') { 'F00' } else { '5000' }
    $gpu = if ($lane -eq 'A') { 'NVIDIA' } else { 'Radeon' }
    $dir = "F:\Crackdown\scratch\gpu-inventory\g4\$lane"
    New-Item -ItemType Directory -Force $dir | Out-Null
    Invoke-WithMachineLock -Lane $lane -Cores $cores -Name "gpu-inventory G4 split $lane" -ScriptBlock {
        foreach ($c in $caps) {
            $n = [IO.Path]::GetFileNameWithoutExtension($c)
            foreach ($rep in 3, 1) {
                cmd.exe /c "start `"`" /b /wait /affinity $hex F:\Any360\any360-gpuinv\out\bench\gfx\gfx_replay.exe $c --bench --async --repeat $rep --scale 2 --gpu $gpu > $dir\$n-rep$rep.txt 2>&1"
                "$n rep$rep exit $LASTEXITCODE $(Get-Date -Format s)" | Add-Content "$dir\log.txt"
            }
        }
    }
}
