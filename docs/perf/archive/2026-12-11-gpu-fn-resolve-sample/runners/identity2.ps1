# Identical images copy vs fused on NVIDIA and Radeon: every presented frame (--swaps) of 13 captures, lane AB.
$wt = 'F:\Any360\any360-gpufn-resolve'
$env:PATH = "F:\Crackdown\tools\nasm\nasm-2.16.03;$env:PATH"
. F:\Crackdown\tools\machine-lock.ps1
Invoke-Build -BuildDir "$wt\out\bench" -Target gfx_replay -Name 'gpu-fn-resolve-sample identity build'
Assert-FreshBuild "$wt\out\bench" -Target gfx_replay
$exe = "$wt\out\bench\gfx\gfx_replay.exe"
$caps = @('F:\Crackdown\captures\city.a360cap', 'F:\Crackdown\captures\interior.a360cap',
  'F:\COD BO\captures\ref_black.a360cap', 'F:\COD BO\captures\ref_debris.a360cap', 'F:\COD BO\captures\ref_lamp.a360cap', 'F:\COD BO\captures\ref_spawn3.a360cap',
  'F:\Split-Second\captures\ss_race.a360cap', 'F:\Split-Second\captures\ss_menu.a360cap', 'F:\Split-Second\captures\ss_mainmenu.a360cap',
  'F:\TDU\captures\drive.a360cap', 'F:\TDU\captures\t1.a360cap',
  'F:\The simpsons\captures\homer.a360cap', 'F:\The simpsons\captures\street.a360cap')
$img = "$wt\out\identity2"
if (Test-Path $img) { Get-ChildItem $img -Recurse -Filter *.png | Remove-Item }
Invoke-WithMachineLock -Name 'gpu-fn-resolve-sample identity (NVIDIA, Radeon)' -Lane AB -ScriptBlock {
    Assert-FreshBuild "$wt\out\bench" -Target gfx_replay
    "commit $(git -C $wt rev-parse --short HEAD)"
    foreach ($gpu in @('NVIDIA', 'Radeon')) {
        foreach ($c in $caps) {
            $name = [IO.Path]::GetFileNameWithoutExtension($c)
            foreach ($v in @('copy', 'fused')) {
                if ($v -eq 'copy') { $env:ANY360_NO_FUSED_DEPTH = '1' } else { Remove-Item Env:ANY360_NO_FUSED_DEPTH -ErrorAction SilentlyContinue }
                $d = "$img\$gpu\$name\$v"; New-Item -ItemType Directory -Force $d | Out-Null
                & $exe $c --gpu $gpu --swaps $d 2>&1 | ForEach-Object { "$_" } | Out-File "$img\$gpu\$name\$v.txt" -Encoding utf8
                "$gpu $name $v exit=$LASTEXITCODE"
            }
        }
    }
    Remove-Item Env:ANY360_NO_FUSED_DEPTH -ErrorAction SilentlyContinue
}
"done"
