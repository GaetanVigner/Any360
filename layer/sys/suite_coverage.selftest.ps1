<#
  suite_coverage.ps1 on made-up builds: a test CTest knows and test.ps1 does not run goes to CTest, an executable
  nothing runs fails, the prefixes and the names test.ps1 runs count as run.
#>
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'suite_coverage.ps1')
$fail = @()
$registered = @(
    [pscustomobject]@{ Name = 'sys_object_tests'; Program = 'sys_object_tests' },
    [pscustomobject]@{ Name = 'gfx_render_tests_checkpoints'; Program = 'gfx_render_tests' },
    [pscustomobject]@{ Name = 'cpu_e2e_tests_rex'; Program = 'cpu_e2e_tests_rex' },
    [pscustomobject]@{ Name = 'any360_bench_kernel'; Program = 'any360_bench' },
    [pscustomobject]@{ Name = 'tools_frame_lows_tests'; Program = 'python' })
$covered = @('sys_object_tests', 'gfx_render_tests', 'tools_frame_lows_tests')
$prefixes = @('cpu_e2e_tests')

$uncovered = Get-SuiteUncoveredTests $registered $covered $prefixes
if (($uncovered -join ',') -ne 'gfx_render_tests_checkpoints,any360_bench_kernel') { $fail += "uncovered: $($uncovered -join ',')" }

$programs = @('sys_object_tests', 'gfx_render_tests', 'cpu_e2e_tests_lite', 'gfx_orphan_tests', 'any360_bench')
$unrun = Get-SuiteUnrunPrograms $programs $registered $covered $prefixes
if (($unrun -join ',') -ne 'gfx_orphan_tests') { $fail += "unrun: $($unrun -join ',')" }

$none = Get-SuiteUncoveredTests @($registered[0]) $covered $prefixes
if ($none.Count) { $fail += "all covered gave: $($none -join ',')" }

$regex = Get-SuiteTestRegex @('a.b_tests', 'c_tests')
if ($regex -ne '^(a\.b_tests|c_tests)$') { $fail += "regex: $regex" }
foreach ($probe in @(@('a.b_tests', $true), @('axb_tests', $false), @('c_tests_more', $false))) {
    if (($probe[0] -match $regex) -ne $probe[1]) { $fail += "regex match $($probe[0])" }
}

# A real directory: CMake's own folders are left out.
$dir = Join-Path ([IO.Path]::GetTempPath()) ("suite_coverage_" + [guid]::NewGuid().ToString('N'))
try {
    foreach ($f in 'a_tests.exe', 'sub\b_tests_rex.exe', 'CMakeFiles\c_tests.exe', '_deps\x\d_tests.exe', 'e.exe') {
        $path = Join-Path $dir $f
        New-Item -ItemType Directory -Force -Path (Split-Path $path) | Out-Null
        Set-Content -LiteralPath $path -Value ''
    }
    $found = Get-SuiteTestPrograms $dir
    if (($found -join ',') -ne 'a_tests,b_tests_rex') { $fail += "programs: $($found -join ',')" }
} finally {
    Remove-Item -LiteralPath $dir -Recurse -Force -ErrorAction SilentlyContinue
}

if ($fail.Count) { $fail | ForEach-Object { "suite_coverage_tests: $_" } | Out-Host; exit 1 }
'suite_coverage_tests: 6 checks passed' | Out-Host
