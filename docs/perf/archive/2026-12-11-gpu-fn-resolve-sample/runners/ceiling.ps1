# Ceiling of removing the banded/stacked copies: gfx_replay --bench with and without them, both GPUs.
$wt = 'F:\Any360\any360-gpufn-resolve'
$env:PATH = "F:\Crackdown\tools\nasm\nasm-2.16.03;$env:PATH"
. F:\Crackdown\tools\machine-lock.ps1
Invoke-Unlocked -ScriptBlock {
    & powershell -NoProfile -ExecutionPolicy Bypass -File "$wt\bench\build.ps1" -Jobs 2 -Target gfx_replay > "$wt\replaybuild.out" 2>&1
    if ($LASTEXITCODE) { throw "build failed" }
}
$out = "$wt\out\replay"
foreach ($l in @(@('B', 'Radeon', 0x5000), @('A', 'NVIDIA', 0x0F00))) {
    Invoke-WithMachineLock -Name "gpu-fn-resolve-sample ceiling $($l[1])" -Lane $l[0] -Cores $l[2] -ScriptBlock {
        Push-Location $wt
        foreach ($run in 1..2) {
            foreach ($v in @('copy', 'skip')) {
                if ($v -eq 'skip') { $env:ANY360_TMP_SKIP_MULTI_COPIES = '1' } else { Remove-Item Env:ANY360_TMP_SKIP_MULTI_COPIES -ErrorAction SilentlyContinue }
                & .\out\bench\gfx\gfx_replay.exe F:\Crackdown\captures\city.a360cap --gpu $l[1] --bench --repeat 3 > "$out\ceiling-$($l[1])-$v-$run.txt" 2>&1
            }
        }
        Remove-Item Env:ANY360_TMP_SKIP_MULTI_COPIES -ErrorAction SilentlyContinue
        Pop-Location
    }
}
"done"
