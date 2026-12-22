# GENERAL depth layout experiment (layouts deliberately mismatched in places: may fault the GPU): alone under AB,
# each replay killed after 6 minutes.
$S = 'F:\Crackdown\scratch\gpu-opt-drawpath'
$cap = 'F:\Split-Second\captures\ss_race.a360cap'
. F:\Crackdown\tools\machine-lock.ps1
Invoke-Unlocked -ScriptBlock { & F:\Any360\any360-gpu-opt-drawpath\bench\build.ps1 -Jobs 2 -Target gfx_replay } *> "$S\build-gen.log"
if ($LASTEXITCODE) { 'BUILD FAILED'; exit 1 }
New-Item -ItemType Directory -Force "$S\gen", "$S\g4gen" | Out-Null
Copy-Item F:\Any360\any360-gpu-opt-drawpath\out\bench\gfx\gfx_replay.exe "$S\gen\" -Force
Invoke-WithMachineLock -Lane AB -Name 'gpu-opt-drawpath GENERAL depth (may fault GPU)' -ScriptBlock {
  $runs = @(@(0,'bench',0), @(128,'bench',0), @(128,'digest',0), @(0,'digest',0), @(128,'bench',1), @(0,'bench',1))
  foreach ($r in $runs) {
    $env:ANY360_EXP = "$($r[0])"
    $a = if ($r[1] -eq 'digest') { "$cap --digest --scale 2 --gpu Radeon" } else { "$cap --bench --async --repeat 4 --scale 2 --gpu Radeon" }
    $out = "$S\g4gen\e$($r[0])-$($r[1])-$($r[2]).txt"
    $p = Start-Process -FilePath "$S\gen\gfx_replay.exe" -ArgumentList $a -RedirectStandardOutput $out -RedirectStandardError "$out.err" -NoNewWindow -PassThru
    $p.ProcessorAffinity = 0x5000
    if (-not $p.WaitForExit(360000)) { $p.Kill(); "TIMEOUT" | Add-Content $out; break }
    "exit $($p.ExitCode)" | Add-Content $out
  }
  Remove-Item Env:ANY360_EXP
}
'done'
