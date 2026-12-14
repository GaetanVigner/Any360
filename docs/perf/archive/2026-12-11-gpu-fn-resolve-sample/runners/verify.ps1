# Fused depth resolves: identical images (copy vs fused, 13 captures), validation (both GPUs), bench copy vs fused (both GPUs).
$wt = 'F:\Any360\any360-gpufn-resolve'
$env:PATH = "F:\Crackdown\tools\nasm\nasm-2.16.03;$env:PATH"
. F:\Crackdown\tools\machine-lock.ps1
Invoke-Build -BuildDir "$wt\out\bench" -Target gfx_replay -Name 'gpu-fn-resolve-sample verify'
Assert-FreshBuild "$wt\out\bench" -Target gfx_replay
$exe = "$wt\out\bench\gfx\gfx_replay.exe"
$caps = @('F:\Crackdown\captures\city.a360cap', 'F:\Crackdown\captures\interior.a360cap',
  'F:\COD BO\captures\ref_black.a360cap', 'F:\COD BO\captures\ref_debris.a360cap', 'F:\COD BO\captures\ref_lamp.a360cap', 'F:\COD BO\captures\ref_spawn3.a360cap',
  'F:\Split-Second\captures\ss_race.a360cap', 'F:\Split-Second\captures\ss_menu.a360cap', 'F:\Split-Second\captures\ss_mainmenu.a360cap',
  'F:\TDU\captures\drive.a360cap', 'F:\TDU\captures\t1.a360cap',
  'F:\The simpsons\captures\homer.a360cap', 'F:\The simpsons\captures\street.a360cap')
$img = "$wt\out\identity"
Invoke-WithMachineLock -Name 'gpu-fn-resolve-sample identity' -Lane A -Cores 0x0F00 -ScriptBlock {
    foreach ($c in $caps) {
        $name = [IO.Path]::GetFileNameWithoutExtension($c)
        foreach ($v in @('copy', 'fused')) {
            if ($v -eq 'copy') { $env:ANY360_NO_FUSED_DEPTH = '1' } else { Remove-Item Env:ANY360_NO_FUSED_DEPTH -ErrorAction SilentlyContinue }
            $d = "$img\$name\$v"; New-Item -ItemType Directory -Force $d | Out-Null
            & $exe $c --gpu NVIDIA --out $d > "$img\$name\$v.txt" 2>&1
        }
    }
    Remove-Item Env:ANY360_NO_FUSED_DEPTH -ErrorAction SilentlyContinue
    $env:VK_INSTANCE_LAYERS = 'VK_LAYER_KHRONOS_validation'
    & $exe F:\Crackdown\captures\city.a360cap --gpu NVIDIA > "$wt\out\replay\validation-NVIDIA.txt" 2>&1
    Remove-Item Env:VK_INSTANCE_LAYERS
}
Invoke-WithMachineLock -Name 'gpu-fn-resolve-sample validation Radeon' -Lane B -Cores 0x5000 -ScriptBlock {
    $env:VK_INSTANCE_LAYERS = 'VK_LAYER_KHRONOS_validation'
    & $exe F:\Crackdown\captures\city.a360cap --gpu Radeon > "$wt\out\replay\validation-Radeon.txt" 2>&1
    Remove-Item Env:VK_INSTANCE_LAYERS
}
foreach ($l in @(@('B', 'Radeon', 0x5000), @('A', 'NVIDIA', 0x0F00))) {
    Invoke-WithMachineLock -Name "gpu-fn-resolve-sample bench $($l[1])" -Lane $l[0] -Cores $l[2] -ScriptBlock {
        foreach ($run in 1..3) {
            foreach ($v in @('copy', 'fused')) {
                if ($v -eq 'copy') { $env:ANY360_NO_FUSED_DEPTH = '1' } else { Remove-Item Env:ANY360_NO_FUSED_DEPTH -ErrorAction SilentlyContinue }
                & $exe F:\Crackdown\captures\city.a360cap --gpu $l[1] --bench --repeat 3 > "$wt\out\replay\bench-$($l[1])-$v-$run.txt" 2>&1
            }
        }
        Remove-Item Env:ANY360_NO_FUSED_DEPTH -ErrorAction SilentlyContinue
    }
}
"done"
