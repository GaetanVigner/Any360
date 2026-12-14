param([string]$Root = 'F:\Any360\any360-occq', [string]$Tag = 'before')
$s = 'F:\Crackdown\bench-runs\opt1'
$out = "$s\occq-$Tag.txt"
Remove-Item $out -ErrorAction SilentlyContinue
. F:\Crackdown\tools\machine-lock.ps1
try { Assert-FreshBuild "$Root\out\b2" -Target gfx_replay } catch { "STOP: $_"; exit 1 }
Invoke-WithMachineLock -Lane AB -Cores 0x0F00 -Name "opt1 occlusion VUID repro ($Tag), city replay with validation, NVIDIA and Radeon" -ScriptBlock {
  $me = Get-Process -Id $PID; $me.ProcessorAffinity = 0x0F00
  $env:VK_INSTANCE_LAYERS = 'VK_LAYER_KHRONOS_validation'
  foreach ($g in 'NVIDIA', 'Radeon') {
    $lines = & "$Root\out\b2\gfx\gfx_replay.exe" 'F:\Crackdown\captures\city.a360cap' --gpu $g 2>&1 | ForEach-Object { "$_" }
    "== $g exit $LASTEXITCODE, VUID lines $(@($lines | Where-Object { $_ -match 'VUID' }).Count)" | Add-Content $out
    $lines | Where-Object { $_ -match 'VUID' } | ForEach-Object { ($_ -replace '0x[0-9a-fA-F]+', 'X') } | Group-Object { ($_ -split '\]')[0] } |
      ForEach-Object { "$($_.Count) x $($_.Name)" } | Add-Content $out
    $lines | Where-Object { $_ -match 'VUID' } | Select-Object -First 2 | ForEach-Object { $_.Substring(0, [Math]::Min(900, $_.Length)) } | Add-Content $out
  }
  Remove-Item Env:VK_INSTANCE_LAYERS
}
Get-Content $out
