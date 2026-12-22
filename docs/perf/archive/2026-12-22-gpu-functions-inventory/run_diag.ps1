param([ValidateSet('A', 'B')][string]$Lane)
. F:\Crackdown\tools\machine-lock.ps1
$cores = if ($Lane -eq 'A') { 0x0F00 } else { 0xF000 }
Invoke-WithMachineLock -Lane $Lane -Cores $cores -Name "gpu-inventory replay diagnostics $Lane" -ScriptBlock {
    $hex = if ($Lane -eq 'A') { 'F00' } else { '5000' }
    $gpu = if ($Lane -eq 'A') { 'NVIDIA' } else { 'Radeon' }
    $dir = "F:\Crackdown\scratch\gpu-inventory\raw\$Lane"
    foreach ($c in 'F:\Crackdown\captures\city.a360cap', 'F:\Split-Second\captures\ss_race.a360cap',
                   'F:\FarCry3\captures\fc3-0.1.968\fc3_ingame_0.1.968.a360cap', 'F:\Mirrorsedge\captures\elev_s1_multi.cap') {
        $tag = "replay-$([IO.Path]::GetFileNameWithoutExtension($c))-diag"
        cmd.exe /c "start `"`" /b /wait /affinity $hex F:\Any360\any360-gpuinv\out\bench\gfx\gfx_replay.exe $c --async --repeat 2 --scale 2 --gpu $gpu > $dir\$tag.txt 2>&1"
        "$tag exit $LASTEXITCODE $(Get-Date -Format s)" | Add-Content "$dir\log.txt"
    }
}
