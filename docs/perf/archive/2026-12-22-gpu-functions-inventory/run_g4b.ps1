# G4 split rerun on lane B without the Flush marks (their Radeon timestamps were garbage): SS race and FC3, repeat 3.
& F:\Crackdown\scratch\gpu-inventory\build.ps1 -Targets @('gfx_replay')
. F:\Crackdown\tools\machine-lock.ps1
$dir = 'F:\Crackdown\scratch\gpu-inventory\g4\B2'
New-Item -ItemType Directory -Force $dir | Out-Null
Invoke-WithMachineLock -Lane B -Cores 0xF000 -Name 'gpu-inventory G4 split B rerun' -ScriptBlock {
    foreach ($c in @('F:\Split-Second\captures\ss_race.a360cap', 'F:\FarCry3\captures\fc3-0.1.968\fc3_ingame_0.1.968.a360cap')) {
        $n = [IO.Path]::GetFileNameWithoutExtension($c)
        $out = cmd.exe /c "start `"`" /b /wait /affinity 5000 F:\Any360\any360-gpuinv\out\bench\gfx\gfx_replay.exe $c --bench --async --repeat 3 --scale 2 --gpu Radeon" 2>&1 
        $out | Set-Content "$dir\$n-rep3.txt" -Encoding utf8
        "$n exit $LASTEXITCODE $(Get-Date -Format s)" | Add-Content "$dir\log.txt"
    }
}
