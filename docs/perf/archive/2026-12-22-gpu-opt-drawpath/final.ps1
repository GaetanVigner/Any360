# The final tree (tag dev6): builds unlocked (the bench targets, gfx_replay in both trees, the suite's -BuildOnly), then
# under one AB lock: the scenes' --check and the behaviour tests on both GPUs, the title captures' frame digests base
# against dev6 (sync and async), dev5 against dev6 on lane A (city, gpu, hdr, 5 alternated runs), and the suite.
param([string]$Tag = 'dev6')
$S = 'F:\Crackdown\scratch\gpu-opt-drawpath'
$Tree = 'F:\Any360\any360-gpu-opt-drawpath'
$Base = 'F:\Any360\any360-gpu-opt-drawpath-base'
. F:\Crackdown\tools\machine-lock.ps1
$bin = "$S\$Tag"
Invoke-Unlocked -ScriptBlock {
  foreach ($t in @('any360_bench', 'gfx_draw_bench', 'gfx_cp_packet_tests', 'gfx_submit_tests', 'gfx_draw_path_tests', 'gfx_cp_tests', 'gfx_replay')) {
    & "$Tree\bench\build.ps1" -Jobs 2 -Target $t
    if ($LASTEXITCODE) { "BUILD FAILED $t"; exit 1 }
  }
  & "$Base\bench\build.ps1" -Jobs 2 -Target gfx_replay
  if ($LASTEXITCODE) { 'BUILD FAILED base gfx_replay'; exit 1 }
  Push-Location $Tree; & .\layer\sys\test.ps1 -BuildOnly; $code = $LASTEXITCODE; Pop-Location
  if ($code) { 'BUILD FAILED suite'; exit 1 }
  'BUILD OK'
} *> "$S\build-$Tag.log"
if ((Get-Content "$S\build-$Tag.log" -Tail 1) -notmatch 'BUILD OK') { "BUILD FAILED, see $S\build-$Tag.log"; exit 1 }
New-Item -ItemType Directory -Force $bin, "$S\replay-base" | Out-Null
Copy-Item "$Tree\out\bench\bench\any360_bench.exe", "$Tree\out\bench\bench\any360_bench.pdb", "$Tree\out\bench\bench\rexruntimerd.dll", "$Tree\out\bench\bench\TracyClientrd.dll" $bin -Force
Copy-Item "$Tree\out\bench\gfx\gfx_*.exe" $bin -Force
Copy-Item "$Base\out\bench\gfx\gfx_replay.exe" "$S\replay-base\" -Force
git -C $Tree diff origin/main | Out-File -Encoding utf8 "$bin\change.diff"
$expected = "$Tree\bench\expected"
$out = "$S\final-$Tag"
New-Item -ItemType Directory -Force $out, "$out\replays", "$out\bench" | Out-Null
Invoke-WithMachineLock -Lane AB -Name "gpu-opt-drawpath final $Tag" -ScriptBlock {
  $lines = @()
  foreach ($gpu in 'NVIDIA', 'Radeon') {
    foreach ($scene in @(@('city', 'city.txt'), @('msaa --samples 2', 'msaa2.txt'), @('msaa --samples 4', 'msaa4.txt'), @('stream', 'stream.txt'),
                         @('hdr', 'hdr.txt'), @('hdr --hdr-format 16', 'hdr16.txt'), @('records', 'records.txt'), @('city --memexport', 'memexport.txt'),
                         @('exports --bench v2', 'exports.txt'), @('exports-stream --bench v2', 'exports-stream.txt', '--frames 12 --warmup 2'),
                         @('gpu --bench v2', 'gpu.txt'))) {
      $a = @('--scene') + ($scene[0] -split ' ') + @('--frames', '240', '--timeout', '120', '--gpu', $gpu, '--check', "$expected\$($scene[1])")
      if ($scene.Count -gt 2) { $a += $scene[2] -split ' ' }
      $o = & "$bin\any360_bench.exe" @a 2>&1 | Out-String
      $lines += "== scene $($scene[0]) $gpu exit $LASTEXITCODE"
      $lines += ($o -split "`n" | Where-Object { $_ -match 'any360_bench: (check|[0-9]+ failing|TIMEOUT)|mismatch|differ' } | Select-Object -Last 4)
    }
    foreach ($t in @(@('gfx_draw_path_tests', $gpu), @('gfx_draw_bench', "--frames 10 --draws 500 $gpu"), @('gfx_submit_tests', $gpu))) {
      $o = & "$bin\$($t[0]).exe" $t[1].Split(' ') 2>&1 | Out-String
      $lines += "== $($t[0]) $gpu exit $LASTEXITCODE"
      $lines += ($o -split "`n" | Where-Object { $_ -match 'fail|differ|wrong|ok|skipped|error|stream hash' } | Select-Object -Last 14)
    }
    foreach ($c in 'F:\Crackdown\captures\city.a360cap', 'F:\Split-Second\captures\ss_race.a360cap', 'F:\Mirrorsedge\captures\elev_s1_multi.cap') {
      foreach ($async in $false, $true) {
        $name = [IO.Path]::GetFileNameWithoutExtension($c) + $(if ($async) { '-async' } else { '' })
        foreach ($v in 'base', $Tag) {
          $exe = if ($v -eq 'base') { "$S\replay-base\gfx_replay.exe" } else { "$bin\gfx_replay.exe" }
          $ra = @($c, '--digest', '--scale', '2', '--gpu', $gpu); if ($async) { $ra += '--async' }
          & $exe @ra *> "$out\replays\$v-$gpu-$name.txt"
          $lines += "== replay $v $gpu $name exit $LASTEXITCODE"
        }
      }
    }
  }
  foreach ($t in @('gfx_cp_tests', 'gfx_cp_packet_tests')) {
    $o = & "$bin\$t.exe" 2>&1 | Out-String
    $lines += "== $t exit $LASTEXITCODE"
    $lines += ($o -split "`n" | Select-Object -Last 4)
  }
  $lines | Set-Content "$out\check.txt"
  foreach ($scene in 'city', 'gpu', 'hdr') {
    for ($i = 0; $i -lt 5; ++$i) {
      foreach ($v in $(if ($i % 2) { $Tag, 'dev5' } else { 'dev5', $Tag })) {
        & "$S\$v\any360_bench.exe" --bench v2 --scene $scene --scale 2 --gpu NVIDIA --any360_cpu_affinity=0x0F00 --json "$out\bench\$scene-$v-$i.json" *> "$out\bench\$scene-$v-$i.log"
      }
    }
  }
  Push-Location $Tree
  & .\layer\sys\test.ps1 -Gpus NVIDIA,Radeon *> "$out\suite.txt"
  "suite exit $LASTEXITCODE" | Add-Content "$out\suite.txt"
  Pop-Location
  'done' | Set-Content "$out\DONE.txt"
}
