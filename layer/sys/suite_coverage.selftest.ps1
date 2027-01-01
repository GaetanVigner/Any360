<#
  suite_coverage.ps1 on made-up builds: a test CTest knows and test.ps1 does not run goes to CTest, an executable
  nothing runs fails, the prefixes and the names test.ps1 runs count as run. The parts: a test without a class, with two,
  in no part or in two, dropped by a report, and reports of different commits, each fail.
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

# The parts: the made-up build's classes and what breaks them.
function New-MadeUpTest([string]$Name, [string[]]$Labels, [string[]]$Files) {
    return [pscustomobject]@{ Name = $Name; Program = [IO.Path]::GetFileNameWithoutExtension($Files[0]); Labels = $Labels; Files = $Files }
}
function Assert-Problems([string]$Case, $Problems, [string[]]$Wanted) {
    $said = @($Problems | Where-Object { $_ })
    if ($said.Count -ne $Wanted.Count) { $script:fail += "${Case}: $($said.Count) problems, not $($Wanted.Count): $($said -join ' | ')"; return }
    for ($i = 0; $i -lt $Wanted.Count; $i++) { if ($said[$i] -notlike $Wanted[$i]) { $script:fail += "${Case}: $($said[$i])" } }
}
$tests = @(
    (New-MadeUpTest 'sys_object_tests' @() @('C:\b\sys_object_tests.exe')),
    (New-MadeUpTest 'gfx_render_tests' @('gpu') @('C:\b\gfx_render_tests.exe')),
    (New-MadeUpTest 'gfx_index_check' @('gpu') @('C:\b\cmake.exe', 'C:\b\gfx_render_tests.exe')),
    (New-MadeUpTest 'gfx_load_tests' @('cpu', 'parallel') @('C:\b\gfx_load_tests.exe')))
$graphics = @('C:\b\gfx_render_tests.exe', 'C:\b\gfx_load_tests.exe')
$built = @('sys_object_tests', 'gfx_render_tests', 'gfx_load_tests')
function Get-MadeUpParts($Tests) {
    return @{ Cpu = (Get-SuitePartTests $Tests 'Cpu' $graphics); Gpu = (Get-SuitePartTests $Tests 'Gpu' $graphics) }
}
$parts = Get-MadeUpParts $tests
if (($parts.Cpu -join ',') -ne 'sys_object_tests,gfx_load_tests') { $fail += "Cpu part: $($parts.Cpu -join ',')" }
if (($parts.Gpu -join ',') -ne 'gfx_render_tests,gfx_index_check') { $fail += "Gpu part: $($parts.Gpu -join ',')" }
Assert-Problems 'whole suite' (Get-SuitePartProblems $tests $parts $built $graphics) @()

$unlabelled = $tests + (New-MadeUpTest 'gfx_new_tests' @() @('C:\b\gfx_render_tests.exe'))
Assert-Problems 'no label' (Get-SuitePartProblems $unlabelled (Get-MadeUpParts $unlabelled) $built $graphics) `
    @('gfx_new_tests: its program names a graphics loader*', 'gfx_new_tests: in no part')
$script_only = $tests + (New-MadeUpTest 'gfx_script_tests' @('parallel') @('C:\b\cmake.exe', 'C:\b\gfx_render_tests.exe'))
Assert-Problems 'no label, run by a script' (Get-SuitePartProblems $script_only (Get-MadeUpParts $script_only) $built $graphics) `
    @('gfx_script_tests: its program names a graphics loader*', 'gfx_script_tests: in no part')
$twice = $tests + (New-MadeUpTest 'gfx_both_tests' @('gpu', 'cpu') @('C:\b\gfx_render_tests.exe'))
Assert-Problems 'both labels' (Get-SuitePartProblems $twice (Get-MadeUpParts $twice) $built $graphics) `
    @('gfx_both_tests: labelled gpu and cpu', 'gfx_both_tests: in no part')
Assert-Problems 'a part drops a test' (Get-SuitePartProblems $tests @{ Cpu = @('sys_object_tests'); Gpu = $parts.Gpu } $built $graphics) `
    @('gfx_load_tests: in no part')
Assert-Problems 'a test in two parts' (Get-SuitePartProblems $tests @{ Cpu = $parts.Cpu + 'gfx_render_tests'; Gpu = $parts.Gpu } $built $graphics) `
    @('gfx_render_tests: in Cpu and Gpu')
Assert-Problems 'an unknown name' (Get-SuitePartProblems $tests @{ Cpu = $parts.Cpu + 'gone_tests'; Gpu = $parts.Gpu } $built $graphics) `
    @('gone_tests: in Cpu, not registered')
Assert-Problems 'an unregistered program' (Get-SuitePartProblems $tests $parts ($built + 'gfx_orphan_tests') $graphics) `
    @('gfx_orphan_tests: built, run by no registered test')
$missed = Get-SuiteNotRun $parts.Gpu @('gfx_render_tests')
if (($missed -join ',') -ne 'gfx_index_check') { $fail += "not run: $($missed -join ',')" }

# The landing's reports: one commit, every part passed, every registered test in one of them.
$needed = @('Build', 'Cpu', 'NVIDIA', 'Radeon')
function New-MadeUpReports {
    return @{
        Build  = [pscustomobject]@{ commit = 'aa'; result = 'passed'; ran = @(); registered = @($tests | ForEach-Object { $_.Name }) }
        Cpu    = [pscustomobject]@{ commit = 'aa'; result = 'passed'; ran = $parts.Cpu }
        NVIDIA = [pscustomobject]@{ commit = 'aa'; result = 'passed'; ran = $parts.Gpu }
        Radeon = [pscustomobject]@{ commit = 'aa'; result = 'passed'; ran = @('gfx_render_tests') }
    }
}
Assert-Problems 'reports' (Get-SuiteReportProblems (New-MadeUpReports) $needed 'aa') @()
$reports = New-MadeUpReports; $reports.Cpu.commit = 'bb'
Assert-Problems 'another commit' (Get-SuiteReportProblems $reports $needed 'aa') @('Cpu: ran on bb, not aa')
$reports = New-MadeUpReports; $reports.Remove('Radeon')
Assert-Problems 'a part missing' (Get-SuiteReportProblems $reports $needed 'aa') @('Radeon: no result')
$reports = New-MadeUpReports; $reports.Radeon.result = 'failed'
Assert-Problems 'a part failed' (Get-SuiteReportProblems $reports $needed 'aa') @('Radeon: failed')
$reports = New-MadeUpReports; $reports.Cpu = [pscustomobject]@{ commit = 'aa'; result = 'passed'; ran = @('sys_object_tests'); skipped = @('gfx_load_tests') }
Assert-Problems 'a test that skipped itself' (Get-SuiteReportProblems $reports $needed 'aa') @()
$reports = New-MadeUpReports; $reports.NVIDIA.ran = @('gfx_render_tests')
Assert-Problems 'a test dropped' (Get-SuiteReportProblems $reports $needed 'aa') @('gfx_index_check: run by no part')

# The files: a loader's name in a program, in either character set, and CTest's report.
$dir = Join-Path ([IO.Path]::GetTempPath()) ("suite_coverage_" + [guid]::NewGuid().ToString('N'))
try {
    New-Item -ItemType Directory -Force -Path $dir | Out-Null
    [IO.File]::WriteAllText("$dir\narrow.exe", "xx Vulkan-1.dll xx", [Text.Encoding]::ASCII)
    [IO.File]::WriteAllText("$dir\wide.exe", "xx d3d12.dll xx", (New-Object Text.UnicodeEncoding($false, $false)))
    [IO.File]::WriteAllText("$dir\plain.exe", "xx kernel32.dll xx", [Text.Encoding]::ASCII)
    $files = @('narrow', 'wide', 'plain' | ForEach-Object { New-MadeUpTest $_ @() @("$dir\$_.exe") })
    $found = @(Get-SuiteGraphicsPrograms $files $dir | ForEach-Object { [IO.Path]::GetFileNameWithoutExtension($_) })
    if (($found -join ',') -ne 'narrow,wide') { $fail += "graphics programs: $($found -join ',')" }
    [IO.File]::WriteAllText("$dir\junit.xml", '<?xml version="1.0"?><testsuite><testcase name="a" status="run"/>' +
        '<testcase name="b" status="notrun"><skipped message="SKIP_RETURN_CODE=77"/></testcase>' +
        '<testcase name="c" status="fail"><failure message=""/></testcase>' +
        '<testcase name="d" status="notrun"><skipped message="Unable to find executable"/></testcase>' +
        '<testcase name="e" status="notrun"><skipped message="SKIP_REGULAR_EXPRESSION_MATCHED"/></testcase></testsuite>')
    $junit = Read-SuiteJUnit "$dir\junit.xml"
    if (($junit.Passed -join ',') -ne 'a') { $fail += "junit passed: $($junit.Passed -join ',')" }
    if (($junit.Skipped -join ',') -ne 'b,e') { $fail += "junit skipped: $($junit.Skipped -join ',')" }
    if (($junit.Other -join ',') -ne 'c (fail),d (Unable to find executable)') { $fail += "junit other: $($junit.Other -join ',')" }
} finally {
    Remove-Item -LiteralPath $dir -Recurse -Force -ErrorAction SilentlyContinue
}

foreach ($case in @(
        @{ Labels = @('parallel'); Disabled = $false; Out = $false }, @{ Labels = @('e2e_landing', 'parallel'); Disabled = $false; Out = $false },
        @{ Labels = @('e2e_full', 'parallel'); Disabled = $false; Out = $true }, @{ Labels = @('e2e_landing', 'e2e_full'); Disabled = $false; Out = $false },
        @{ Labels = @('e2e_landing', 'e2e_full'); Disabled = $true; Out = $true })) {
    if ([bool](Get-SuiteLeftOut $case.Labels $case.Disabled) -ne $case.Out) { $fail += "left out: $($case.Labels -join ','), disabled $($case.Disabled)" }
}

if ($fail.Count) { $fail | ForEach-Object { "suite_coverage_tests: $_" } | Out-Host; exit 1 }
'suite_coverage_tests: 31 checks passed' | Out-Host
