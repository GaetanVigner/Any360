# Repro test and FC3 1025 replay, without (ANY360_TMP_OLDJOIN=1) and with the superseded-image rule, one exe.
. F:\Crackdown\tools\machine-lock.ps1
$root = 'F:\Any360\any360-texres'
Invoke-Unlocked -Lot G -Name 'supersede build' -ScriptBlock {
  & powershell -NoProfile -ExecutionPolicy Bypass -Command "& F:\Crackdown\scratch\copyviews\build-like-test.ps1 -Root F:\Any360\any360-texres -Targets gfx_render_tests,gfx_replay" 2>&1 | ForEach-Object { "$_" } | Select-String 'error|FAILED' | Select-Object -First 10
}
foreach ($e in 'gfx_render_tests', 'gfx_replay') {
  $x = "$root\out\sys\gfx\$e.exe"
  if (-not (Select-String -Path $x -Pattern 'ANY360_TMP_OLDJOIN' -SimpleMatch -Quiet)) { "STALE $x"; exit 1 }
}
"exe " + (Get-Item "$root\out\sys\gfx\gfx_render_tests.exe").LastWriteTime + " / " + (Get-Item "$root\out\sys\gfx\gfx_replay.exe").LastWriteTime
Invoke-Unlocked -Lot G -GameRun -Name 'supersede runs' -ScriptBlock {
  $root = 'F:\Any360\any360-texres'
  Push-Location "$root\out\sys\gfx"
  foreach ($old in '1', '') {
    if ($old) { $env:ANY360_TMP_OLDJOIN = $old } else { Remove-Item Env:ANY360_TMP_OLDJOIN -ErrorAction SilentlyContinue }
    $tag = if ($old) { 'old' } else { 'new' }
    foreach ($gpu in 'NVIDIA', 'Radeon') {
      & .\gfx_render_tests.exe $gpu 2>&1 | ForEach-Object { "$_" } | Select-String 'over an older image|failing checks|FAIL|CHECK' | ForEach-Object { "$tag $gpu " + $_.Line }
    }
    $d = "F:\Any360\texres\fc3s\super_$tag"
    New-Item -ItemType Directory -Force $d | Out-Null
    $p = Start-Process -FilePath .\gfx_replay.exe -ArgumentList "D:\FarCry3\captures\fc3-0.1.1025\fc3_ingame_0.1.1025.a360cap --gpu NVIDIA --scale 1 --swaps $d" -NoNewWindow -PassThru -RedirectStandardOutput "$d.txt" -RedirectStandardError "$d.err.txt"
    $h = $p.Handle
    if (-not $p.WaitForExit(600000)) { $p.Kill(); "$tag TIMEOUT" }
    "$tag replay exit $($p.ExitCode) swaps " + @(Get-ChildItem $d -Filter *.png).Count
  }
  Pop-Location
}
