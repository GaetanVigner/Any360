<#
.SYNOPSIS
  Builds any360::sys and runs sys_io_tests against the reference runtime, with Visual Studio's clang++ (the toolchain
  the titles use). The reference SDK install (include/, lib/, bin/ of a ReXGlue SDK) comes from -ReferenceSdk or from
  the first titles/<title>/pipeline.json that names "reference_sdk".
  When the Vulkan validation layer is installed (the Vulkan SDK), the GPU tests run once more under it, on each GPU
  of -Gpus (a substring of the device name; '' is the one the tests choose), and any validation message fails the
  run: what one driver lets through another refuses (AMD's refused a descriptor pool NVIDIA's did not).
  The XMA decoder's FFmpeg (layer/sys/third_party/ffmpeg) is built with its x86 assembly, which needs NASM: on the
  PATH, in $env:ANY360_NASM_DIR, or -Nasm.
  Every CTest test and every *_tests executable runs: the ones the suite runs by name, the rest through CTest; an
  executable nothing runs fails the suite. -BuildOnly builds and checks that, and runs nothing (builds outside the
  machine lock, the suite under it).
  -Part runs one part of the suite: Cpu, the tests that open no graphics card (through CTest, the ones labelled
  parallel side by side, with the Vulkan drivers hidden), or Gpu, the tests labelled gpu, on the cards of -Gpus: the
  validated runs on each, the rest on the default card, with NVIDIA (or '') among -Gpus. All, the default, runs
  everything. The classes are set where the tests are registered (cmake/any360_test_class.cmake); every run checks that
  the parts hold every test.
  -NoBuild runs a part on what -BuildOnly built, and refuses a build of another commit. -Report writes what ran, the
  commit and the result as JSON.
.EXAMPLE
  .\layer\sys\test.ps1
  .\layer\sys\test.ps1 -ReferenceSdk F:\...\tools\rexglue\win-amd64 -Trials 200
  .\layer\sys\test.ps1 -Gpus NVIDIA,Radeon
  .\layer\sys\test.ps1 -Nasm F:\...\nasm.exe
  .\layer\sys\test.ps1 -BuildOnly
  .\layer\sys\test.ps1 -Part Cpu -NoBuild
  .\layer\sys\test.ps1 -Part Gpu -Gpus Radeon -NoBuild
#>
param(
    [string]$ReferenceSdk,
    [int]$Trials = 64,
    [string]$BuildDir,
    [string[]]$Gpus = @(''),
    [switch]$NoValidation,
    [string]$Nasm,
    [switch]$BuildOnly,
    [ValidateSet('All', 'Cpu', 'Gpu')][string]$Part = 'All',
    [switch]$NoBuild,
    [string]$Report
)
$ErrorActionPreference = 'Stop'
$Gpus = @($Gpus | ForEach-Object { $_ -split ',' })  # -File passes NVIDIA,Radeon as one string
$Root = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
if (-not $BuildDir) { $BuildDir = Join-Path $Root 'out\sys' }
if (-not $ReferenceSdk) {
    foreach ($cfg in Get-ChildItem (Join-Path $Root 'titles\*\pipeline.json')) {
        $json = Get-Content $cfg -Raw | ConvertFrom-Json
        if ($json.reference_sdk -and (Test-Path $json.reference_sdk)) { $ReferenceSdk = $json.reference_sdk; break }
    }
}
if (-not $ReferenceSdk) { throw 'No reference SDK: pass -ReferenceSdk or set "reference_sdk" in a titles/<title>/pipeline.json' }

if ($BuildOnly -and $NoBuild) { throw '-BuildOnly with -NoBuild: nothing to do' }
# The commit checked out, '+changes' after it when a file differs from it.
function Get-SuiteTree {
    $head = "$(& git -C $Root rev-parse HEAD)".Trim()
    if ($LASTEXITCODE) { throw "git rev-parse failed in $Root" }
    return $head + $(if (& git -C $Root status --porcelain) { '+changes' } else { '' })
}
$suiteTree = Get-SuiteTree
$suiteStart = Get-Date
$suiteResult = 'failed'
$suiteRegistered = @()
$suiteRan = @()
$suiteSkipped = @()
$builtFile = Join-Path $BuildDir 'any360-suite-build.txt'

$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
$query = @('-latest', '-products', '*', '-requires', 'Microsoft.VisualStudio.Component.VC.Tools.x86.x64', 'Microsoft.VisualStudio.Component.VC.Llvm.Clang')
$vsRoot = "$(& $vswhere @query -property installationPath)".Trim()
if (-not $vsRoot) { throw 'Visual Studio with the C++ x64 tools and C++ Clang tools is required.' }
$llvm = Join-Path $vsRoot 'VC\Tools\Llvm\x64\bin'
$cmake = Join-Path $vsRoot 'Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe'
$ninja = Join-Path $vsRoot 'Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja\ninja.exe'
$saved = [Environment]::GetEnvironmentVariables()
try {
    $env:PATH = (($env:PATH -split ';') | Where-Object { $_ -and $_ -notmatch 'msys64' }) -join ';'
    $env:PATH = "$env:PATH;$(Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer')"
    foreach ($line in (cmd.exe /c "`"$(Join-Path $vsRoot 'Common7\Tools\VsDevCmd.bat')`" -arch=x64 -host_arch=x64 -no_logo >nul && set")) {
        if ($line -match '^([^=]+)=(.*)$') { Set-Item -Path "Env:$($Matches[1])" -Value $Matches[2] }
    }
    $env:PATH = "$llvm;$(Split-Path $cmake);$(Split-Path $ninja);$env:PATH"
    if ($NoBuild) {
        $built = if (Test-Path $builtFile) { [IO.File]::ReadAllText($builtFile).Trim() } else { 'nothing' }
        if ($built -ne $suiteTree) { throw "-NoBuild: $BuildDir holds $built, not $suiteTree" }
    } else {
        Remove-Item -LiteralPath $builtFile -ErrorAction SilentlyContinue
        & $cmake -S (Join-Path $Root 'layer\sys') -B $BuildDir -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo `
            "-DCMAKE_CXX_COMPILER:FILEPATH=$(Join-Path $llvm 'clang++.exe')" "-DCMAKE_LINKER:FILEPATH=$(Join-Path $llvm 'lld-link.exe')" `
            "-DCMAKE_MAKE_PROGRAM:FILEPATH=$ninja" "-DANY360_REFERENCE_SDK=$ReferenceSdk" `
            $(if ($Nasm) { "-DANY360_NASM:FILEPATH=$Nasm" }) | Out-Host
        if ($LASTEXITCODE) { throw "CMake configure failed ($LASTEXITCODE)" }
        & $cmake --build $BuildDir | Out-Host
        if ($LASTEXITCODE) { throw "Build failed ($LASTEXITCODE)" }
    }
    # Every test the build makes runs: the ones below by name, the rest of CTest's at the end (suite_coverage.ps1).
    . (Join-Path $PSScriptRoot 'suite_coverage.ps1')
    & (Join-Path $PSScriptRoot 'suite_coverage.selftest.ps1')
    if ($LASTEXITCODE) { throw "suite_coverage_tests failed ($LASTEXITCODE)" }
    $ctest = Join-Path (Split-Path $cmake) 'ctest.exe'
    $suiteRegistered = Get-SuiteRegisteredTests $ctest $BuildDir
    $suiteCovered = @('sys_object_tests', 'sys_version_tests', 'sys_processor_tests', 'sys_input_tests', 'sys_png_tests',
        'sys_ldi_tests', 'sys_adapter_tests', 'sys_net_tests', 'xdk_crt_tests', 'xdk_xapi_tests', 'xdk_xaudio_tests',
        'xdk_zlib_tests', 'xdk_libpng_tests', 'xdk_crt_math_tests', 'xdk_xaudio_reverb_tests', 'xdk_d3d_tests',
        'cpu_isa_tests', 'cpu_imports_tests', 'cpu_bind_tests', 'cpu_isa_tests_rex', 'gfx_cp_tests',
        'gfx_flat_key_map_tests', 'gfx_recipe_store_tests', 'gfx_patch_tests', 'gfx_write_back_tests', 'gfx_shader_tests',
        'gfx_vulkan_tests', 'gfx_render_tests', 'gfx_fsr_tests', 'gfx_overlay_tests', 'gfx_texture_watch_tests', 'sys_io_tests',
        'sys_runtime_tests', 'host_rexglue_tests', 'host_players_tests', 'host_one_player_tests', 'host_system_tests', 'host_direct_calls_tests',
        'host_direct_calls_tests_kept', 'host_diagnostics_tests', 'host_hotkeys_tests', 'host_title_window_tests',
        'host_keyboard_tests', 'host_xdk_sides_tests', 'host_d3d_ring_tests', 'host_module_imports_tests', 'xma_tests',
        'ffmpeg_glue_tests', 'bench_xma_tests', 'bench_xma_voices_tests', 'tools_frame_lows_tests', 'tools_cpu_e2e_tests',
        'tools_ppc_translate_tests', 'tools_ppc_discover_tests', 'tools_cpu_tested_tests', 'tools_inventory_modules_tests',
        'tools_any360_version_tests', 'tools_library_inventory_tests', 'tools_ppc_model_index_tests',
        'tools_perf_index_tests', 'tools_d3d_layout_map_tests', 'tools_coverage_blockers_tests')
    $suitePrefixes = @('cpu_e2e_tests')
    $unrun = Get-SuiteUnrunPrograms (Get-SuiteTestPrograms $BuildDir) $suiteRegistered $suiteCovered $suitePrefixes
    if ($unrun.Count) { throw "built, never run (no add_test, not in test.ps1): $($unrun -join ', ')" }
    # The parts: every registered test in exactly one, every test program run by a registered test.
    $graphicsPrograms = Get-SuiteGraphicsPrograms $suiteRegistered $BuildDir
    $suiteParts = @{}
    foreach ($name in 'Cpu', 'Gpu') { $suiteParts[$name] = @(Get-SuitePartTests $suiteRegistered $name $graphicsPrograms) }
    $partProblems = @(Get-SuitePartProblems $suiteRegistered $suiteParts (Get-SuiteTestPrograms $BuildDir) $graphicsPrograms)
    if ($partProblems.Count) { throw "the suite's parts: $($partProblems -join '; ')" }
    "test.ps1: $($suiteRegistered.Count) registered tests, $($suiteParts.Cpu.Count) in the Cpu part, $($suiteParts.Gpu.Count) in the Gpu part" | Out-Host
    if (-not $NoBuild -and $suiteTree -notlike '*+changes' -and (Get-SuiteTree) -eq $suiteTree) { [IO.File]::WriteAllText($builtFile, $suiteTree) }
    if ($BuildOnly) { 'test.ps1: built, every test program runs in the suite' | Out-Host; $suiteResult = 'passed'; return }
    # Whether this part runs a test by name below: every one in All; in Gpu, the gpu tests, on the default card.
    $defaultCard = $Part -eq 'All' -or @($Gpus | Where-Object { -not $_ -or $_ -match 'NVIDIA' }).Count -gt 0
    function Test-SuiteStep([string]$Name) {
        return $Part -eq 'All' -or ($defaultCard -and $suiteParts.Gpu -contains $Name)
    }
    # A test program run by name, its exit code its result. -WhereBuilt: only where this build has it.
    function Invoke-SuiteTest([string]$Name, [string]$Program, [string[]]$Arguments = @(), [switch]$WhereBuilt) {
        if (-not (Test-SuiteStep $Name)) { return }
        $exe = Join-Path $BuildDir "$Program.exe"
        if ($WhereBuilt -and -not (Test-Path $exe)) { return }
        & $exe @Arguments | Out-Host
        if ($LASTEXITCODE) { throw "$Name failed ($LASTEXITCODE)" }
        $script:suiteRan += $Name
    }
    # Tests through CTest, $Jobs at a time: each one of the list ran and passed. One that skipped itself is named, and
    # fails the part without -Skips.
    function Invoke-SuiteCTest([string[]]$Names, [int]$Jobs, [string]$Label, [switch]$Skips) {
        if (-not $Names.Count) { return }
        $junit = Join-Path $BuildDir "any360-suite-$Label.xml"
        Remove-Item -LiteralPath $junit -ErrorAction SilentlyContinue
        "ctest -j $Jobs ($Label): $($Names.Count) tests" | Out-Host
        $ErrorActionPreference = 'Continue'
        & $ctest --test-dir $BuildDir -R (Get-SuiteTestRegex $Names) -j $Jobs --no-tests=error --output-on-failure --output-junit $junit 2>&1 |
            ForEach-Object { "$_" } | Out-Host
        $ctestExit = $LASTEXITCODE
        $ErrorActionPreference = 'Stop'
        if ($ctestExit) { throw "ctest ($Label) failed ($ctestExit)" }
        $results = Read-SuiteJUnit $junit
        if ($results.Other.Count) { throw "ctest ($Label): not run: $($results.Other -join ', ')" }
        if ($results.Skipped.Count -and -not $Skips) { throw "ctest ($Label): skipped: $($results.Skipped -join ', ')" }
        $notRun = @(Get-SuiteNotRun $Names ($results.Passed + $results.Skipped))
        if ($notRun.Count) { throw "ctest ($Label): asked for and not run: $($notRun -join ', ')" }
        $script:suiteRan += $results.Passed
        $script:suiteSkipped += $results.Skipped
    }
    # Objects allocated plain (AllocatePlainObject) take a short close path. From here on, in every test executable,
    # every hook and table still runs for them, and one that held state for such an object stops that test.
    $env:ANY360_VERIFY_OBJECT_HINTS = '1'
    if ($Part -eq 'Cpu') {
        # No Vulkan driver is visible, and the loader, when a test loads it, writes to that test's output.
        $env:VK_DRIVER_FILES = Join-Path $BuildDir 'no-vulkan-driver.json'
        $env:VK_LOADER_DRIVERS_DISABLE = '*'
        $env:VK_LOADER_DEBUG = 'all'
        # The tests' temporary files, apart from those of another build folder's suite.
        $hash = [BitConverter]::ToString([Security.Cryptography.MD5]::Create().ComputeHash([Text.Encoding]::UTF8.GetBytes($BuildDir.ToLowerInvariant()))).Replace('-', '').Substring(0, 8)
        $partTemp = Join-Path ([IO.Path]::GetTempPath()) "any360-suite-$hash"
        New-Item -ItemType Directory -Force -Path $partTemp | Out-Null
        $env:TEMP = $partTemp; $env:TMP = $partTemp
        # The tests that build (PROCESSORS 2 in CTest) keep to their share.
        $env:CMAKE_BUILD_PARALLEL_LEVEL = '2'
        $jobs = if ($env:CTEST_PARALLEL_LEVEL) { [int]$env:CTEST_PARALLEL_LEVEL } else { 4 }
        $parallel = @($suiteRegistered | Where-Object { $_.Labels -contains 'parallel' } | ForEach-Object { $_.Name })
        $lists = @(
            @{ Label = 'parallel'; Jobs = $jobs; Names = @($suiteParts.Cpu | Where-Object { $parallel -contains $_ }) },
            @{ Label = 'serial'; Jobs = 1; Names = @($suiteParts.Cpu | Where-Object { $parallel -notcontains $_ }) })
        foreach ($list in $lists) {
            Invoke-SuiteCTest $list.Names $list.Jobs $list.Label -Skips
            $loaded = @(Select-String -LiteralPath (Join-Path $BuildDir 'Testing\Temporary\LastTest.log') -SimpleMatch '[Vulkan Loader]' | Select-Object -First 3)
            if ($loaded.Count) { throw "a test of the Cpu part loaded Vulkan: $BuildDir\Testing\Temporary\LastTest.log line $($loaded[0].LineNumber)" }
        }
        if ($Trials -ne 64) {
            foreach ($name in 'sys_io_tests', 'sys_runtime_tests') {
                & (Join-Path $BuildDir "$name.exe") --trials $Trials | Out-Host
                if ($LASTEXITCODE) { throw "$name failed with $Trials trials ($LASTEXITCODE)" }
            }
        }
        $notRun = @(Get-SuiteNotRun $suiteParts.Cpu ($suiteRan + $suiteSkipped))
        if ($notRun.Count) { throw "the Cpu part left out: $($notRun -join ', ')" }
        "test.ps1: Cpu part passed, $($suiteRan.Count) tests$(if ($suiteSkipped.Count) { ", $($suiteSkipped.Count) skipped themselves: $($suiteSkipped -join ', ')" })" | Out-Host
        $suiteResult = 'passed'
        return
    }
    if ($Part -eq 'Gpu') {
        # gfx_vulkan_tests reads the shaders gfx_shader_tests writes, a test of the Cpu part.
        if (-not (Test-Path (Join-Path $BuildDir 'gfx/smoke_ps.spv'))) {
            & (Join-Path $BuildDir 'gfx/gfx_shader_tests.exe') | Out-Null
            if ($LASTEXITCODE) { throw "gfx_shader_tests failed ($LASTEXITCODE)" }
        }
        # The cards asked for are there, and the tests' default card is among them.
        foreach ($gpu in @(@(if ($defaultCard) { '' }) + $Gpus | Select-Object -Unique)) {
            $card_args = @(); if ($gpu) { $card_args += $gpu }
            $said = @(& { $ErrorActionPreference = 'Continue'; & (Join-Path $BuildDir 'gfx/gfx_vulkan_tests.exe') @card_args 2>&1 | ForEach-Object { "$_" } })
            $device = "$($said -match '^gfx_vulkan_tests: .*Vulkan \d' | Select-Object -First 1)"
            if ($LASTEXITCODE -or -not $device) { $said | Out-Host; throw "no Vulkan device for '$gpu'" }
            if ($gpu -and $device.IndexOf($gpu, [StringComparison]::OrdinalIgnoreCase) -lt 0) { throw "'$gpu' is not the card the tests take: $device" }
            if (-not $gpu -and @($Gpus | Where-Object { $_ }).Count -and $device -notmatch 'NVIDIA') { throw "the tests' default card is not the NVIDIA one: $device" }
        }
    }
    Invoke-SuiteTest 'sys_object_tests' 'sys_object_tests'
    Invoke-SuiteTest 'sys_version_tests' 'sys_version_tests'
    Invoke-SuiteTest 'sys_dispatch_table_tests' 'sys_dispatch_table_tests'
    Invoke-SuiteTest 'sys_processor_tests' 'sys_processor_tests'
    Invoke-SuiteTest 'sys_guest_write_tests' 'sys_guest_write_tests'
    Invoke-SuiteTest 'sys_async_io_tests' 'sys_async_io_tests'
    Invoke-SuiteTest 'sys_input_tests' 'sys_input_tests'
    Invoke-SuiteTest 'sys_png_tests' 'sys_png_tests'
    Invoke-SuiteTest 'sys_ldi_tests' 'sys_ldi_tests'
    Invoke-SuiteTest 'sys_adapter_tests' 'sys_adapter_tests'
    Invoke-SuiteTest 'sys_net_tests' 'sys_net_tests'
    Invoke-SuiteTest 'xdk_crt_tests' 'xdk/xdk_crt_tests'
    Invoke-SuiteTest 'xdk_xapi_tests' 'xdk/xdk_xapi_tests'
    Invoke-SuiteTest 'xdk_xaudio_tests' 'xdk/xdk_xaudio_tests'
    Invoke-SuiteTest 'xdk_zlib_tests' 'xdk/xdk_zlib_tests'
    Invoke-SuiteTest 'xdk_libpng_tests' 'xdk/xdk_libpng_tests'
    Invoke-SuiteTest 'xdk_crt_math_tests' 'xdk/xdk_crt_math_tests'
    Invoke-SuiteTest 'xdk_xaudio_reverb_tests' 'xdk/xdk_xaudio_reverb_tests'
    Invoke-SuiteTest 'xdk_d3d_tests' 'xdk/xdk_d3d_tests'
    Invoke-SuiteTest 'cpu_isa_tests' 'cpu/cpu_isa_tests'
    Invoke-SuiteTest 'cpu_imports_tests' 'cpu/cpu_imports_tests' -WhereBuilt
    Invoke-SuiteTest 'cpu_bind_tests' 'cpu/cpu_bind_tests' -WhereBuilt
    Invoke-SuiteTest 'cpu_isa_tests_rex' 'cpu/cpu_isa_tests_rex' -WhereBuilt
    if ($Part -eq 'All') {
        $cpuScalarFma = Join-Path $BuildDir 'cpu/cpu_scalar_fma_tests.exe'
        if (Test-Path $cpuScalarFma) {
            & $cpuScalarFma | Out-Host
            if ($LASTEXITCODE) { throw "cpu_scalar_fma_tests failed ($LASTEXITCODE)" }
            & (Join-Path $BuildDir 'cpu/cpu_scalar_exact_tests.exe') | Out-Host
            if ($LASTEXITCODE) { throw "cpu_scalar_exact_tests failed ($LASTEXITCODE)" }
            # The FMA blocks' functions are local to their units (tools/check_vex_isolation.py).
            & (Join-Path (Split-Path $cmake) 'ctest.exe') --test-dir $BuildDir -R '^cpu_scalar_vex_isolation$' --output-on-failure |
                Select-String 'check_vex_isolation|cpu_scalar_vex_isolation|tests passed|failed' | Out-Host
            if ($LASTEXITCODE) { throw "cpu_scalar_vex_isolation failed ($LASTEXITCODE)" }
        }
        foreach ($cpuE2e in Get-ChildItem (Join-Path $BuildDir 'cpu') -Filter 'cpu_e2e_tests*.exe' -ErrorAction SilentlyContinue) {
            & $cpuE2e.FullName | Out-Host
            if ($LASTEXITCODE) { throw "$($cpuE2e.BaseName) failed ($LASTEXITCODE)" }
        }
    }
    Invoke-SuiteTest 'gfx_cp_tests' 'gfx/gfx_cp_tests'
    Invoke-SuiteTest 'gfx_cp_packet_tests' 'gfx/gfx_cp_packet_tests'
    Invoke-SuiteTest 'gfx_flat_key_map_tests' 'gfx/gfx_flat_key_map_tests'
    Invoke-SuiteTest 'gfx_recipe_store_tests' 'gfx/gfx_recipe_store_tests'
    Invoke-SuiteTest 'gfx_patch_tests' 'gfx/gfx_patch_tests'
    Invoke-SuiteTest 'gfx_index_tests' 'gfx/gfx_index_tests'
    Invoke-SuiteTest 'gfx_write_back_tests' 'gfx/gfx_write_back_tests'
    Invoke-SuiteTest 'gfx_watch_spans_tests' 'gfx/gfx_watch_spans_tests'
    Invoke-SuiteTest 'gfx_shader_tests' 'gfx/gfx_shader_tests'
    Invoke-SuiteTest 'gfx_vulkan_tests' 'gfx/gfx_vulkan_tests'
    Invoke-SuiteTest 'gfx_render_tests' 'gfx/gfx_render_tests'
    Invoke-SuiteTest 'gfx_fsr_tests' 'gfx/gfx_fsr_tests'
    Invoke-SuiteTest 'gfx_bind_bench' 'gfx/gfx_bind_bench'
    Invoke-SuiteTest 'gfx_submit_tests' 'gfx/gfx_submit_tests'
    Invoke-SuiteTest 'gfx_draw_bench' 'gfx/gfx_draw_bench' '--frames', '4', '--draws', '200'
    Invoke-SuiteTest 'gfx_overlay_tests' 'gfx/gfx_overlay_tests'
    Invoke-SuiteTest 'gfx_texture_watch_tests' 'gfx/gfx_texture_watch_tests'
    Invoke-SuiteTest 'gfx_texture_load_tests' 'gfx/gfx_texture_load_tests'
    $bench = Join-Path $BuildDir 'bench/any360_bench.exe'
    if ($defaultCard) {
        # The forms of the Xenos multiply rule the driver does not get (Features::zero_multiply_by_comparisons,
        # dot_product_rule_on_zero_or_nan): all give the same results; the ALU cases check them on this machine's GPU.
        foreach ($forms in @('min', '0'), @('min', '1'), @('compare', '0'), @('compare', '1')) {
            $env:ANY360_ZERO_MULTIPLY = $forms[0]
            $env:ANY360_DOT_RULE = $forms[1]
            try {
                & (Join-Path $BuildDir 'gfx/gfx_render_tests.exe') | Select-String 'failing checks|\.cpp:[0-9]+:' | Out-Host
                if ($LASTEXITCODE) { throw "gfx_render_tests failed with the multiply rule '$($forms[0])', dot rule $($forms[1]) ($LASTEXITCODE)" }
            } finally {
                Remove-Item Env:ANY360_ZERO_MULTIPLY, Env:ANY360_DOT_RULE -ErrorAction SilentlyContinue
            }
        }
        # Guest loops through the program counter switch (Features::structured_loops off) and forward jumps as guards
        # (Features::structured_jumps on): the control flow cases give the same results either way.
        foreach ($switch in 'ANY360_STRUCTURED_LOOPS=0', 'ANY360_STRUCTURED_JUMPS=1') {
            $name, $value = $switch -split '='
            Set-Item "Env:$name" $value
            try {
                & (Join-Path $BuildDir 'gfx/gfx_render_tests.exe') | Select-String 'failing checks|\.cpp:[0-9]+:' | Out-Host
                if ($LASTEXITCODE) { throw "gfx_render_tests failed with $switch ($LASTEXITCODE)" }
            } finally {
                Remove-Item "Env:$name" -ErrorAction SilentlyContinue
            }
        }
        # Any360's bench title (docs/BENCH.md): its scenes end to end, checked against their expected results.
        $benchExpected = Join-Path $Root 'bench/expected'
        if (Test-Path $bench) {
            foreach ($scene in @(@('city', 'city.txt'), @('msaa --samples 2', 'msaa2.txt'), @('msaa --samples 4', 'msaa4.txt'), @('xma', 'xma.txt'), @('stream', 'stream.txt'), @('jobs', 'jobs.txt'), @('hdr', 'hdr.txt'), @('hdr --hdr-format 16', 'hdr16.txt'), @('records', 'records.txt'), @('city --memexport', 'memexport.txt'), @('exports --bench v2', 'exports.txt'), @('exports-stream --bench v2', 'exports-stream.txt', '--frames 12 --warmup 2'), @('gpu --bench v2', 'gpu.txt'))) {
                $scene_args = @('--scene') + ($scene[0] -split ' ') + @('--frames', '240', '--timeout', '120', '--check', (Join-Path $benchExpected $scene[1]))
                if ($scene.Count -gt 2) { $scene_args += $scene[2] -split ' ' }
                & $bench @scene_args | Select-String 'any360_bench: (check|scene|[0-9.]+ FPS|[0-9]+ failing|TIMEOUT)' | Out-Host
                if ($LASTEXITCODE) { throw "any360_bench $($scene[0]) failed ($LASTEXITCODE)" }
                $suiteCovered += 'any360_bench_' + ($scene[0] -split ' ')[0]
                $suiteRan += 'any360_bench_' + ($scene[0] -split ' ')[0]
            }
        }
    }
    $capture = Join-Path $BuildDir 'gfx/gfx_render_tests.a360cap'
    # On the default card, or on the first one asked for.
    $capture_args = @(); if (-not $defaultCard) { $capture_args += $Gpus[0] }
    & (Join-Path $BuildDir 'gfx/gfx_render_tests.exe') @capture_args --copy --capture $capture | Out-Host
    if ($LASTEXITCODE) { throw "gfx_render_tests failed ($LASTEXITCODE)" }
    if ($defaultCard) {
        & (Join-Path $BuildDir 'gfx/gfx_replay.exe') $capture | Out-Host
        if ($LASTEXITCODE) { throw "gfx_replay failed ($LASTEXITCODE)" }
        # The slow frames' causes over the same capture, a frame held up on purpose for each.
        & (Join-Path $BuildDir 'gfx/gfx_slow_frames_hook_tests.exe') $capture | Select-String 'checks,|\.cpp:[0-9]+:|skipped' | Out-Host
        if ($LASTEXITCODE) { throw "gfx_slow_frames_hook_tests failed ($LASTEXITCODE)" }
        $suiteRan += 'gfx_slow_frames_hook_tests'
    }
    # Two replays of each capture give the same frames on each GPU asked for (gfx_replay_determinism): the synthetic
    # capture above, and the title captures in ANY360_REPLAY_CAPTURES when it is set (never committed: title data).
    $env:ANY360_REPLAY_GPUS = (@($Gpus | Where-Object { $_ }) -join ';')
    try {
        & (Join-Path (Split-Path $cmake) 'ctest.exe') --test-dir $BuildDir -R '^gfx_replay_determinism$' --output-on-failure -V |
            Select-String 'gfx_replay_determinism:|tests passed|tests failed|Skipped' | Out-Host
        if ($LASTEXITCODE) { throw "gfx_replay_determinism failed ($LASTEXITCODE)" }
        $suiteRan += 'gfx_replay_determinism'
    } finally {
        Remove-Item Env:ANY360_REPLAY_GPUS -ErrorAction SilentlyContinue
    }
    # The GPU tests under the Vulkan validation layer, on each GPU asked for: no validation message allowed.
    $layers = @()
    $key = 'HKLM:\SOFTWARE\Khronos\Vulkan\ExplicitLayers'
    if (Test-Path $key) { $layers = @((Get-Item $key).Property | Where-Object { $_ -like '*VkLayer_khronos_validation.json' }) }
    if ($Part -eq 'Gpu' -and -not $NoValidation -and -not $layers.Count) { throw 'the Vulkan validation layer is not installed (-NoValidation leaves its runs out)' }
    if (-not $NoValidation -and $layers.Count) {
        $env:VK_INSTANCE_LAYERS = 'VK_LAYER_KHRONOS_validation'
        try {
            foreach ($gpu in $Gpus) {
                foreach ($test in @('gfx_vulkan_tests', 'gfx_render_tests', 'gfx_bind_bench', 'gfx_submit_tests', 'gfx_draw_bench', 'gfx_resolve_bench', 'gfx_resource_tests', 'gfx_overlay_tests', 'gfx_texture_watch_tests', 'gfx_present_queue_tests', 'gfx_child_present_tests', 'gfx_fsr_tests') | Where-Object { Test-Path (Join-Path $BuildDir "gfx/$_.exe") }) {
                    $suiteCovered += $test
                    $test_args = @(); if ($gpu) { $test_args += $gpu }
                    # gfx_render_tests and gfx_submit_tests under synchronization validation too: a missing barrier is reported every time
                    # rather than showing as a race now and then.
                    if ($test -in @('gfx_render_tests', 'gfx_submit_tests')) { $env:VK_LAYER_VALIDATE_SYNC = '1'; $env:VK_LAYER_SYNCVAL_SHADER_ACCESSES_HEURISTIC = '1' }
                    try {
                        # 'Continue' inside: under 'Stop', Windows PowerShell 5.1 takes a program's first stderr line for an error.
                        $out = & { $ErrorActionPreference = 'Continue'; & (Join-Path $BuildDir "gfx/$test.exe") @test_args 2>&1 | ForEach-Object { "$_" } }
                    } finally {
                        Remove-Item Env:VK_LAYER_VALIDATE_SYNC, Env:VK_LAYER_SYNCVAL_SHADER_ACCESSES_HEURISTIC -ErrorAction SilentlyContinue
                    }
                    if ($LASTEXITCODE) { $out | Out-Host; throw "$test failed under validation on '$gpu' ($LASTEXITCODE)" }
                    $errors = @($out | Select-String -SimpleMatch 'Validation Error')
                    $device = ($out | Select-String -Pattern '(NVIDIA|AMD|Intel|Radeon)[^,(]*' | Select-Object -First 1).Matches.Value
                    "$($test): validation layer on $(if ($device) { $device } elseif ($gpu) { $gpu } else { 'the default GPU' }), $($errors.Count) validation messages" | Out-Host
                    if ($errors.Count) { ($out | Select-String -SimpleMatch 'VUID' | Select-Object -First 5) | Out-Host; throw "$($test): validation errors on '$gpu'" }
                    $suiteRan += $test
                }
                # Depth surfaces forced to D32S8, the format of devices that cannot attach D24S8.
                $env:ANY360_DEPTH_D32S8 = '1'
                try {
                    $test_args = @(); if ($gpu) { $test_args += $gpu }
                    $out = & { $ErrorActionPreference = 'Continue'; & (Join-Path $BuildDir 'gfx/gfx_render_tests.exe') @test_args 2>&1 | ForEach-Object { "$_" } }
                    if ($LASTEXITCODE) { $out | Out-Host; throw "gfx_render_tests with D32S8 depth failed under validation on '$gpu' ($LASTEXITCODE)" }
                    $errors = @($out | Select-String -SimpleMatch 'Validation Error')
                    "gfx_render_tests with D32S8 depth: validation layer on $(if ($gpu) { $gpu } else { 'the default GPU' }), $($errors.Count) validation messages" | Out-Host
                    if ($errors.Count) { ($out | Select-String -SimpleMatch 'VUID' | Select-Object -First 5) | Out-Host; throw "gfx_render_tests with D32S8 depth: validation errors on '$gpu'" }
                } finally {
                    Remove-Item Env:ANY360_DEPTH_D32S8 -ErrorAction SilentlyContinue
                }
                if (Test-Path $bench) {
                    foreach ($scene in @('city', 'msaa --samples 2', 'msaa --samples 4', 'xma', 'stream', 'jobs', 'hdr', 'hdr --hdr-format 16', 'records', 'city --memexport', 'exports --bench v2', 'exports-stream --bench v2 --warmup 2 --frames 8', 'gpu --bench v2')) {
                        $bench_args = @('--frames', '120', '--sync-pipelines', '--timeout', '240', '--scene') + ($scene -split ' '); if ($gpu) { $bench_args = @($gpu) + $bench_args }
                        $out = & { $ErrorActionPreference = 'Continue'; & $bench @bench_args 2>&1 | ForEach-Object { "$_" } }
                        if ($LASTEXITCODE) { $out | Out-Host; throw "any360_bench $scene failed under validation on '$gpu' ($LASTEXITCODE)" }
                        $errors = @($out | Select-String -SimpleMatch 'Validation Error')
                        "any360_bench $($scene): validation layer on $(if ($gpu) { $gpu } else { 'the default GPU' }), $($errors.Count) validation messages" | Out-Host
                        if ($errors.Count) { ($out | Select-String -SimpleMatch 'VUID' | Select-Object -First 5) | Out-Host; throw "any360_bench $($scene): validation errors on '$gpu'" }
                    }
                }
            }
        } finally {
            Remove-Item Env:VK_INSTANCE_LAYERS -ErrorAction SilentlyContinue
        }
    }
    Invoke-SuiteTest 'sys_io_tests' 'sys_io_tests' '--trials', $Trials
    Invoke-SuiteTest 'sys_runtime_tests' 'sys_runtime_tests' '--trials', $Trials
    Invoke-SuiteTest 'host_rexglue_tests' 'host/rexglue/host_rexglue_tests'
    Invoke-SuiteTest 'host_players_tests' 'host/rexglue/host_players_tests'
    Invoke-SuiteTest 'host_one_player_tests' 'host/rexglue/host_one_player_tests'
    Invoke-SuiteTest 'host_system_tests' 'host/rexglue/host_system_tests'
    Invoke-SuiteTest 'host_direct_calls_tests' 'host/rexglue/host_direct_calls_tests'
    Invoke-SuiteTest 'host_direct_calls_tests_kept' 'host/rexglue/host_direct_calls_tests' 'kept'
    Invoke-SuiteTest 'host_abi_bench_pin' 'host/rexglue/host_abi_bench' '--check-pin'
    Invoke-SuiteTest 'host_crypt_bench_check' 'host/rexglue/host_crypt_bench' '--check'
    if ($Part -eq 'All') {
        $dispatchTable = Join-Path $BuildDir 'host/rexglue/host_dispatch_table_tests.exe'
        if (Test-Path $dispatchTable) {
            & $dispatchTable | Out-Host
            if ($LASTEXITCODE) { throw "host_dispatch_table_tests failed ($LASTEXITCODE)" }
        } else {
            Write-Host 'host_dispatch_table_tests: skipped (the reference runtime has no compact function table)'
        }
    }
    Invoke-SuiteTest 'host_diagnostics_tests' 'host/rexglue/host_diagnostics_tests'
    Invoke-SuiteTest 'host_thread_stacks_tests' 'host/rexglue/host_thread_stacks_tests'
    Invoke-SuiteTest 'host_hotkeys_tests' 'host/rexglue/host_hotkeys_tests'
    Invoke-SuiteTest 'host_title_window_tests' 'host/rexglue/host_title_window_tests'
    Invoke-SuiteTest 'host_keyboard_tests' 'host/rexglue/host_keyboard_tests'
    Invoke-SuiteTest 'host_xdk_sides_tests' 'host/rexglue/host_xdk_sides_tests'
    Invoke-SuiteTest 'host_d3d_ring_tests' 'host/rexglue/host_d3d_ring_tests'
    Invoke-SuiteTest 'host_module_imports_tests' 'host/rexglue/host_module_imports_tests'
    # built where FFmpeg is (Any360's own on x86-64)
    Invoke-SuiteTest 'xma_tests' 'xma_tests' -WhereBuilt
    if ($Part -eq 'Gpu') {
        # CTest's gpu tests none of the above runs by name, one at a time.
        if ($defaultCard) {
            Invoke-SuiteCTest @(Get-SuiteUncoveredTests $suiteRegistered ($suiteCovered + $suiteRan) $suitePrefixes | Where-Object { $suiteParts.Gpu -contains $_ }) 1 'gpu'
            $notRun = @(Get-SuiteNotRun $suiteParts.Gpu $suiteRan)
            if ($notRun.Count) { throw "the Gpu part left out: $($notRun -join ', ')" }
        }
        $suiteRan = @($suiteRan | Where-Object { $suiteParts.Gpu -contains $_ } | Sort-Object -Unique)
        "test.ps1: Gpu part passed on $(($Gpus | ForEach-Object { if ($_) { $_ } else { 'the default card' } }) -join ', '), $($suiteRan.Count) tests of $($suiteParts.Gpu.Count)$(if (-not $defaultCard) { ' (the rest runs on the default card)' })" | Out-Host
        $suiteResult = 'passed'
        return
    }
    # The FFmpeg glue as a title's build meets it: Any360's FFmpeg only (tests/ffmpeg_glue_tests.cmake).
    & $ctest --test-dir $BuildDir -R '^ffmpeg_glue_tests$' --output-on-failure |
        Select-String 'ffmpeg_glue_tests|tests passed|failed' | Out-Host
    if ($LASTEXITCODE) { throw "ffmpeg_glue_tests failed ($LASTEXITCODE)" }
    # The bench's XMA2 encoder and the xma scene's sound engine against the XMA decoder (bench/tests).
    foreach ($test in 'bench_xma_tests', 'bench_xma_voices_tests') {
        $exe = Join-Path $BuildDir "bench/$test.exe"
        if (Test-Path $exe) {
            & $exe | Out-Host
            if ($LASTEXITCODE) { throw "$test failed ($LASTEXITCODE)" }
        }
    }
    # The A/B tool's reading of the frame lines: frame figures, usage and efficiency (tools/frame_lows.py).
    $python = Get-Command python -ErrorAction SilentlyContinue
    if (-not $python) { throw 'tools_frame_lows_tests: no python on the PATH' }
    # A Python test's output, stderr included (unittest reports there), shown as text; its exit code decides.
    function Invoke-PythonTest([string]$Script, [string]$Name) {
        $ErrorActionPreference = 'Continue'
        & $python.Source -I (Join-Path $Root "tools\$Script") 2>&1 | ForEach-Object { "$_" -replace '^System\.Management\.Automation\.RemoteException$', '' } | Out-Host
        if ($LASTEXITCODE) { throw "$Name failed ($LASTEXITCODE)" }
    }
    Invoke-PythonTest 'test_frame_lows.py' 'tools_frame_lows_tests'
    # The e2e test's block markers and the constants its aimed states draw from (tools/cpu_e2e.py).
    Invoke-PythonTest 'test_cpu_e2e.py' 'tools_cpu_e2e_tests'
    # The CPU translator's function selection: a call cycle with a failing member drops the cycle (tools/ppc_translate.py).
    Invoke-PythonTest 'test_ppc_translate.py' 'tools_ppc_translate_tests'
    # The CPU translator's function discovery on a made-up image (tools/ppc_translate.py).
    Invoke-PythonTest 'test_ppc_discover.py' 'tools_ppc_discover_tests'
    # The instruction ids translated, tested and benched, against the database's state (tools/cpu_tested.py).
    Invoke-PythonTest 'test_cpu_tested.py' 'tools_cpu_tested_tests'
    # The generated functions' index: bodies by address read on demand, hooks, temp-folder cache (tools/ppc_model.py).
    Invoke-PythonTest 'test_ppc_model_index.py' 'tools_ppc_model_index_tests'
    # A title's generated code over several code modules: an executable and its XEX DLLs (tools/inventory.py).
    Invoke-PythonTest 'test_inventory_modules.py' 'tools_inventory_modules_tests'
    # Any360's version: VERSION + one number a commit (tools/any360_version.py).
    Invoke-PythonTest 'test_any360_version.py' 'tools_any360_version_tests'
    Invoke-PythonTest 'test_push.py' 'tools_push_tests'
    # The perf index's limit labels: stub originals, slower rows, stated differences, the limit factor (tools/perf_index.py).
    Invoke-PythonTest 'test_perf_index.py' 'tools_perf_index_tests'
    # The D3D layout mapper on each title: a fresh run keeps every committed field and value (tools/d3d_layout_map.py).
    Invoke-PythonTest 'test_d3d_layout_map.py' 'tools_d3d_layout_map_tests'
    # Library recognition across titles: branch offsets, address and stack offsets, moved fields against sibling
    # setters, the ports' binding forms (tools/native_recognise.py).
    Invoke-PythonTest 'test_native_recognise.py' 'tools_native_recognise_tests'
    # The functions blocking a port: the list's format, marking done with a version, the reports (tools/coverage.py).
    Invoke-PythonTest 'test_coverage_blockers.py' 'tools_coverage_blockers_tests'
    # The library functions in the database: identity, the matched step and its copy filter (tools/library_inventory.py).
    Invoke-PythonTest 'test_library_inventory.py' 'tools_library_inventory_tests'
    # The proofs of the natives in the titles: their shape and what makes one (db/native_proofs.json).
    Invoke-PythonTest 'test_native_proofs.py' 'tools_native_proofs_tests'
    # The C runtime names of the titles: their form, and a function of the title at each address (titles/<title>/crt_names.json).
    Invoke-PythonTest 'test_crt_names.py' 'tools_crt_names_tests'
    # Data commits put on a main that moved: the source files merged entry by entry (tools/push_data.py).
    Invoke-PythonTest 'test_push_data.py' 'tools_push_data_tests'
    # The catalogue of the natives a game can use: every handler in it, bind lines that exist, files up to date.
    Invoke-PythonTest 'test_native_catalogue.py' 'tools_native_catalogue_tests'
    # CTest's tests none of the above runs by name.
    $rest = Get-SuiteUncoveredTests $suiteRegistered $suiteCovered $suitePrefixes
    if ($rest.Count) {
        "ctest runs the tests not run by name: $($rest -join ', ')" | Out-Host
        $ErrorActionPreference = 'Continue'
        & $ctest --test-dir $BuildDir -R (Get-SuiteTestRegex $rest) --output-on-failure 2>&1 | ForEach-Object { "$_" } | Out-Host
        $ctestExit = $LASTEXITCODE
        $ErrorActionPreference = 'Stop'
        if ($ctestExit) { throw "ctest ($($rest -join ', ')) failed ($ctestExit)" }
    }
    $suiteRan = @($suiteRan + $suiteCovered + $rest | Where-Object { @($suiteRegistered | ForEach-Object { $_.Name }) -contains $_ } | Sort-Object -Unique)
    $suiteResult = 'passed'
} finally {
    foreach ($name in @([Environment]::GetEnvironmentVariables().Keys)) {
        if (-not $saved.Contains($name)) { Remove-Item -LiteralPath "Env:$name" -ErrorAction SilentlyContinue }
    }
    foreach ($name in $saved.Keys) { Set-Item -LiteralPath "Env:$name" -Value $saved[$name] }
    if ($Report) {
        if ($suiteResult -eq 'passed' -and (Get-SuiteTree) -ne $suiteTree) { $suiteResult = "failed: the tree changed, now $(Get-SuiteTree)" }
        $names = @($suiteRegistered | ForEach-Object { $_.Name })
        $json = [ordered]@{ commit = $suiteTree; part = $(if ($BuildOnly) { 'Build' } else { $Part }); gpus = @($Gpus); result = $suiteResult
            start = $suiteStart.ToString('s'); end = (Get-Date).ToString('s'); registered = $names; ran = @($suiteRan); skipped = @($suiteSkipped) } | ConvertTo-Json -Depth 4
        [IO.File]::WriteAllText($Report, $json)
    }
    if ($partTemp) { Remove-Item -LiteralPath $partTemp -Recurse -Force -ErrorAction SilentlyContinue }
}
