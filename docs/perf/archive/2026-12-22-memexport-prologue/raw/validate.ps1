# Bench scenes with memexports under the validation layer (sync validation on), checked against their expected files.
param([string]$Exe, [ValidateSet('A','B')][string]$Lane = 'B', [string]$Out, [string]$Repo = 'F:\Any360\any360-datapath')
. F:\Crackdown\tools\machine-lock.ps1
New-Item -ItemType Directory -Force $Out | Out-Null
$gpu = @{ A = 'NVIDIA'; B = 'Radeon' }[$Lane]
Invoke-WithMachineLock -Name "gpu-opt-datapath validate $Lane" -Lane $Lane {
  $env:VK_INSTANCE_LAYERS = 'VK_LAYER_KHRONOS_validation'; $env:VK_LAYER_VALIDATE_SYNC = '1'; $env:VK_LAYER_SYNCVAL_SHADER_ACCESSES_HEURISTIC = '1'
  foreach ($s in @('exports --bench v2|exports', 'exports-stream --bench v2 --warmup 2 --frames 8|', 'city --memexport|memexport', 'gpu --bench v2|gpu', 'city|city')) {
    $scene, $exp = $s -split '\|'
    $a = @('--gpu', $gpu, '--frames', '240', '--sync-pipelines', '--timeout', '240', '--scene') + ($scene -split ' ')
    if ($exp) { $a += @('--check', "$Repo\bench\expected\$exp.txt") }
    $name = ($scene -split ' ')[0] + $(if ($scene -match 'memexport') { '-memexport' } else { '' })
    $o = & $Exe @a 2>&1 | ForEach-Object { "$_" }
    $o | Set-Content -Encoding utf8 "$Out\$name.txt"
    $errs = @($o | Select-String -SimpleMatch 'Validation Error').Count
    "$name exit $LASTEXITCODE validation $errs"
  }
}
