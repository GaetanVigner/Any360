# Rebuilds the draw-path targets of the dev worktree, copies them and the worktree's diff to <scratch>\<tag>, then
# under the AB lock: the bench scenes against their expected results (--check, as layer\sys\test.ps1 runs them) and
# the behaviour tests, on NVIDIA and Radeon. Writes <scratch>\check-<tag>.txt.
param([string]$Tag = 'dev', [switch]$NoBuild, [ValidateSet('A', 'B', 'AB')][string]$Lane = 'AB')
$ErrorActionPreference = 'Continue'
$S = 'F:\Crackdown\scratch\gpu-opt-drawpath'
$Tree = 'F:\Any360\any360-gpu-opt-drawpath'
if (-not $NoBuild) {
  & "$S\build.ps1" -Tree $Tree -Log "$S\build-$Tag.log" | Out-Null
  if ((Get-Content "$S\build-$Tag.log" -Tail 1) -notmatch 'BUILD OK') { "BUILD FAILED, see $S\build-$Tag.log"; exit 1 }
}
$bin = "$S\$Tag"
New-Item -ItemType Directory -Force $bin | Out-Null
Copy-Item "$Tree\out\bench\bench\any360_bench.exe", "$Tree\out\bench\bench\any360_bench.pdb", "$Tree\out\bench\bench\rexruntimerd.dll", "$Tree\out\bench\bench\TracyClientrd.dll" $bin -Force
Copy-Item "$Tree\out\bench\gfx\gfx_*.exe" $bin -Force
git -C $Tree add -N layer/gfx/include/any360/gfx/vulkan/system_constants.h layer/gfx/tests/gfx_draw_path_tests.cpp 2>$null
git -C $Tree diff | Out-File -Encoding utf8 "$bin\change.diff"
. F:\Crackdown\tools\machine-lock.ps1
$report = "$S\check-$Tag-$Lane.txt"
$gpus = @{ A = @('NVIDIA'); B = @('Radeon'); AB = @('NVIDIA', 'Radeon') }[$Lane]
$lockArgs = if ($Lane -eq 'A') { @{ Cores = 0x0F00 } } else { @{} }
$expected = "$Tree\bench\expected"
Invoke-WithMachineLock -Lane $Lane @lockArgs -Name "gpu-opt-drawpath check $Lane" -ScriptBlock {
  $lines = @()
  foreach ($gpu in $gpus) {
    foreach ($scene in @(@('city', 'city.txt'), @('msaa --samples 2', 'msaa2.txt'), @('msaa --samples 4', 'msaa4.txt'), @('stream', 'stream.txt'),
                         @('hdr', 'hdr.txt'), @('hdr --hdr-format 16', 'hdr16.txt'), @('records', 'records.txt'), @('city --memexport', 'memexport.txt'),
                         @('exports --bench v2', 'exports.txt'), @('exports-stream --bench v2', 'exports-stream.txt', '--frames 12 --warmup 2'),
                         @('gpu --bench v2', 'gpu.txt'))) {
      $a = @('--scene') + ($scene[0] -split ' ') + @('--frames', '240', '--timeout', '120', '--gpu', $gpu, '--check', "$expected\$($scene[1])")
      if ($scene.Count -gt 2) { $a += $scene[2] -split ' ' }
      $out = & "$bin\any360_bench.exe" @a 2>&1 | Out-String
      $lines += "== scene $($scene[0]) $gpu exit $LASTEXITCODE"
      $lines += ($out -split "`n" | Where-Object { $_ -match 'any360_bench: (check|[0-9]+ failing|TIMEOUT)|mismatch|differ' } | Select-Object -Last 4)
    }
    foreach ($t in @(@('gfx_draw_path_tests', $gpu), @('gfx_draw_bench', "--frames 10 --draws 500 $gpu"), @('gfx_submit_tests', $gpu))) {
      $out = & "$bin\$($t[0]).exe" $t[1].Split(' ') 2>&1 | Out-String
      $lines += "== $($t[0]) $gpu exit $LASTEXITCODE"
      $lines += ($out -split "`n" | Where-Object { $_ -match 'fail|differ|wrong|ok|skipped|error|stream hash' } | Select-Object -Last 14)
    }
  }
  foreach ($t in @(if ($Lane -ne 'A') { 'gfx_cp_tests', 'gfx_cp_packet_tests' })) {
    $out = & "$bin\$t.exe" 2>&1 | Out-String
    $lines += "== $t exit $LASTEXITCODE"
    $lines += ($out -split "`n" | Select-Object -Last 4)
  }
  $lines | Set-Content $report
}
Get-Content $report | Select-String '^== .* exit [^0]|failing checks|failures' | Out-String
