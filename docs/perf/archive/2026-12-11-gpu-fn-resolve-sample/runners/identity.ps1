# Identical images copy vs fused: every presented frame (--swaps) of 13 captures; validation of the copy variant.
$wt = 'F:\Any360\any360-gpufn-resolve'
. F:\Crackdown\tools\machine-lock.ps1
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
            & $exe $c --gpu NVIDIA --swaps $d > "$img\$name\$v.txt" 2>&1
        }
    }
    $env:ANY360_NO_FUSED_DEPTH = '1'
    $env:VK_INSTANCE_LAYERS = 'VK_LAYER_KHRONOS_validation'
    & $exe F:\Crackdown\captures\city.a360cap --gpu NVIDIA > "$wt\out\replay\validation-NVIDIA-copy.txt" 2>&1
    Remove-Item Env:VK_INSTANCE_LAYERS
    Remove-Item Env:ANY360_NO_FUSED_DEPTH
}
"done"
