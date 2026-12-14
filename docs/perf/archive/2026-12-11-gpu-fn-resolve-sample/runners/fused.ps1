# Build gfx_replay with the fused depth resolves, then copy vs fused on the city capture (Radeon lane B, NVIDIA lane A).
$wt = 'F:\Any360\any360-gpufn-resolve'
$env:PATH = "F:\Crackdown\tools\nasm\nasm-2.16.03;$env:PATH"
. F:\Crackdown\tools\machine-lock.ps1
Invoke-Build -BuildDir "$wt\out\bench" -Target gfx_replay -Name 'gpu-fn-resolve-sample fused'
Assert-FreshBuild "$wt\out\bench" -Target gfx_replay
$out = "$wt\out\replay"
foreach ($l in @(@('B', 'Radeon', 0x5000), @('A', 'NVIDIA', 0x0F00))) {
    Invoke-WithMachineLock -Name "gpu-fn-resolve-sample fused $($l[1])" -Lane $l[0] -Cores $l[2] -ScriptBlock {
        Push-Location $wt
        foreach ($run in 1..2) {
            foreach ($v in @('copy', 'fused')) {
                if ($v -eq 'copy') { $env:ANY360_NO_FUSED_DEPTH = '1' } else { Remove-Item Env:ANY360_NO_FUSED_DEPTH -ErrorAction SilentlyContinue }
                & .\out\bench\gfx\gfx_replay.exe F:\Crackdown\captures\city.a360cap --gpu $l[1] --bench --repeat 3 > "$out\fused-$($l[1])-$v-$run.txt" 2>&1
            }
        }
        # Diagnostics on (no --bench): copies by kind and stored-in-place count.
        Remove-Item Env:ANY360_NO_FUSED_DEPTH -ErrorAction SilentlyContinue
        & .\out\bench\gfx\gfx_replay.exe F:\Crackdown\captures\city.a360cap --gpu $l[1] --repeat 2 > "$out\fused-diag-$($l[1]).txt" 2>&1
        Pop-Location
    }
}
"done"
