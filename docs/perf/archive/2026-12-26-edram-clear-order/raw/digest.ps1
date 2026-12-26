param([string]$Card)
. F:\Crackdown\tools\machine-lock.ps1
$global:card = $Card
$lot = if ($Card -eq 'Radeon') { 'R' } else { 'G' }
Invoke-WithMachineLock -Lot $lot -Name "fn edram digests $Card" -ScriptBlock {
  $r = 'F:\Crackdown\scratch\fn-handler'; $out = "$r\edram\digest"; New-Item -ItemType Directory -Force $out | Out-Null
  $caps = [ordered]@{ city = 'F:\Crackdown\captures\city.a360cap'; elev = 'F:\Mirrorsedge\captures\elev_s1_multi.cap'; race = 'F:\Split-Second\captures\ss_race.a360cap'; trails = 'D:\FarCry3\captures\fc3-0.1.1450\trails.a360cap'; tdu = 'F:\TDU\captures\drive.a360cap'; lamp = 'F:\COD BO\captures\ref_lamp.a360cap' }
  foreach ($n in $caps.Keys) { foreach ($scale in 1, 2) { foreach ($v in 'main', 'main2', 'fix') {
    $bin = if ($v -eq 'fix') { 'edram\bin' } else { 'pr2\bin-main' }
    $log = "$out\$($global:card)-$n-s$scale-$v.txt"
    $p = Start-Process "$r\$bin\gfx_replay.exe" "`"$($caps[$n])`" --gpu $($global:card) --scale $scale --digest" -NoNewWindow -PassThru -RedirectStandardOutput $log -RedirectStandardError "$log.err"
    $null = $p.Handle; if (-not $p.WaitForExit(120000)) { $p.Kill(); "TIMEOUT $log" }
    "$($global:card) $n s$scale $v exit $($p.ExitCode) digests $(@(Select-String $log -Pattern 'digest').Count)"
  } } }
}
