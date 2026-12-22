. F:\Crackdown\tools\machine-lock.ps1
$d = 'F:\Crackdown\scratch\gpu-opt-datapath'
$cap = 'F:\Split-Second\captures\ss_race.a360cap'
foreach ($lane in 'B','A') {
  $gpu = @{ A = 'NVIDIA'; B = 'Radeon' }[$lane]
  Invoke-WithMachineLock -Name "gpu-opt-datapath race dbg $lane" -Lot $(@{A="G";B="R"}[$lane]) {
    for ($i = 0; $i -lt 2; $i++) { foreach ($m in 'plain','mark') {
      if ($m -eq 'mark') { $env:DBG_TEX_MARK = '1' } else { Remove-Item Env:DBG_TEX_MARK -ErrorAction SilentlyContinue }
      & "$d\dbg\gfx_replay.exe" $cap --gpu $gpu --scale 2 --bench --repeat 3 > "$d\dbgrun\race-$lane-$m-$i.txt" 2>&1; "$lane $m $i exit $LASTEXITCODE"
    } }
    Remove-Item Env:DBG_TEX_MARK -ErrorAction SilentlyContinue
  }
}
