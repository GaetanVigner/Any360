# Lane A: bench scenes (5 alternating runs + packets), then a 15 s sampled profile of each scene (bench on 0xF00,
# sampler on 0x0FF), in one lock hold of the whole lane.
. F:\Crackdown\tools\machine-lock.ps1
Invoke-WithMachineLock -Lane A -Name 'gpu-inventory lane A profile' -ScriptBlock {
    $dir = 'F:\Crackdown\scratch\gpu-inventory\raw\A'
    $bench = 'F:\Any360\any360-gpuinv\out\bench\bench\any360_bench.exe'
    foreach ($s in 'city', 'gpu', 'exports') {
        $p = Start-Process -FilePath $bench -ArgumentList @('--bench', 'v2', '--scene', $s, '--scale', '2', '--frames', '40000',
            '--any360_cpu_affinity=0xF00', '--any360_gpu_device=NVIDIA', '--json', "$dir\$s-prof.json") `
            -RedirectStandardOutput "$dir\$s-prof-run.txt" -PassThru -WindowStyle Hidden
        Start-Sleep -Seconds 4
        $prof = Start-Process powershell -ArgumentList @('-NoProfile', '-File', 'F:\Any360\any360-gpuinv\tools\cpu_profile.ps1',
            '-Pid', $p.Id, '-Seconds', '15', '-Out', "$dir\$s-prof.txt") -PassThru -WindowStyle Hidden
        Start-Sleep -Milliseconds 300
        try { $prof.ProcessorAffinity = [IntPtr]0x0FF } catch {}
        $prof.WaitForExit()
        if (-not $p.HasExited) { Stop-Process -Id $p.Id -Force }
        "$s-prof done $(Get-Date -Format s)" | Add-Content "$dir\log.txt"
    }
}
"lane A bench finished $(Get-Date -Format s)" | Add-Content F:\Crackdown\scratch\gpu-inventory\runs.txt
