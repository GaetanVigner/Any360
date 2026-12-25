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
.EXAMPLE
  .\layer\sys\test.ps1
  .\layer\sys\test.ps1 -ReferenceSdk F:\...\tools\rexglue\win-amd64 -Trials 200
  .\layer\sys\test.ps1 -Gpus NVIDIA,Radeon
  .\layer\sys\test.ps1 -Nasm F:\...\nasm.exe
  .\layer\sys\test.ps1 -BuildOnly
#>
param(
    [string]$ReferenceSdk,
    [int]$Trials = 64,
    [string]$BuildDir,
    [string[]]$Gpus = @(''),
    [switch]$NoValidation,
    [string]$Nasm,
    [switch]$BuildOnly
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
    & $cmake -S (Join-Path $Root 'layer\sys') -B $BuildDir -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo `
        "-DCMAKE_CXX_COMPILER:FILEPATH=$(Join-Path $llvm 'clang++.exe')" "-DCMAKE_LINKER:FILEPATH=$(Join-Path $llvm 'lld-link.exe')" `
        "-DCMAKE_MAKE_PROGRAM:FILEPATH=$ninja" "-DANY360_REFERENCE_SDK=$ReferenceSdk" `
        $(if ($Nasm) { "-DANY360_NASM:FILEPATH=$Nasm" }) | Out-Host
    if ($LASTEXITCODE) { throw "CMake configure failed ($LASTEXITCODE)" }
    & $cmake --build $BuildDir | Out-Host
    if ($LASTEXITCODE) { throw "Build failed ($LASTEXITCODE)" }
    # Every test the build makes runs: the ones below by name, the rest of CTest's at the end (suite_coverage.ps1).
    . (Join-Path $PSScriptRoot 'suite_coverage.ps1')
    & (Join-Path $PSScriptRoot 'suite_coverage.selftest.ps1')
    if ($LASTEXITCODE) { throw "suite_coverage_tests failed ($LASTEXITCODE)" }
    $ctest = Join-Path (Split-Path $cmake) 'ctest.exe'
    $suiteRegistered = Get-SuiteRegisteredTests $ctest $BuildDir
    $suiteCovered = @('sys_object_tests', 'sys_version_tests', 'sys_processor_tests', 'sys_input_tests', 'sys_png_tests',
        'sys_ldi_tests', 'sys_adapter_tests', 'sys_net_tests', 'xdk_crt_tests', 'xdk_xapi_tests', 'xdk_xaudio_tests',
        'xdk_zlib_tests', 'xdk_libpng_tests', 'xdk_crt_math_tests', 'xdk_xaudio_reverb_tests', 'xdk_d3d_tests',
        'xdk_d3d_state_tests', 'cpu_isa_tests', 'cpu_imports_tests', 'cpu_bind_tests', 'cpu_isa_tests_rex', 'gfx_cp_tests',
        'gfx_flat_key_map_tests', 'gfx_recipe_store_tests', 'gfx_patch_tests', 'gfx_write_back_tests', 'gfx_shader_tests',
        'gfx_vulkan_tests', 'gfx_render_tests', 'gfx_fsr_tests', 'gfx_overlay_tests', 'gfx_texture_watch_tests', 'sys_io_tests',
        'sys_runtime_tests', 'host_rexglue_tests', 'host_players_tests', 'host_system_tests', 'host_direct_calls_tests',
        'host_direct_calls_tests_kept', 'host_diagnostics_tests', 'host_hotkeys_tests', 'host_title_window_tests',
        'host_keyboard_tests', 'host_xdk_sides_tests', 'host_d3d_ring_tests', 'host_module_imports_tests', 'xma_tests',
        'ffmpeg_glue_tests', 'bench_xma_tests', 'bench_xma_voices_tests', 'tools_frame_lows_tests', 'tools_cpu_e2e_tests',
        'tools_ppc_translate_tests', 'tools_ppc_discover_tests', 'tools_inventory_modules_tests',
        'tools_any360_version_tests', 'tools_library_inventory_tests')
    $suitePrefixes = @('cpu_e2e_tests')
    $unrun = Get-SuiteUnrunPrograms (Get-SuiteTestPrograms $BuildDir) $suiteRegistered $suiteCovered $suitePrefixes
    if ($unrun.Count) { throw "built, never run (no add_test, not in test.ps1): $($unrun -join ', ')" }
    if ($BuildOnly) { 'test.ps1: built, every test program runs in the suite' | Out-Host; return }
    # Objects allocated plain (AllocatePlainObject) take a short close path. From here on, in every test executable,
    # every hook and table still runs for them, and one that held state for such an object stops that test.
    $env:ANY360_VERIFY_OBJECT_HINTS = '1'
    & (Join-Path $BuildDir 'sys_object_tests.exe') | Out-Host
    if ($LASTEXITCODE) { throw "sys_object_tests failed ($LASTEXITCODE)" }
    & (Join-Path $BuildDir 'sys_version_tests.exe') | Out-Host
    if ($LASTEXITCODE) { throw "sys_version_tests failed ($LASTEXITCODE)" }
    & (Join-Path $BuildDir 'sys_dispatch_table_tests.exe') | Out-Host
    if ($LASTEXITCODE) { throw "sys_dispatch_table_tests failed ($LASTEXITCODE)" }
    & (Join-Path $BuildDir 'sys_processor_tests.exe') | Out-Host
    if ($LASTEXITCODE) { throw "sys_processor_tests failed ($LASTEXITCODE)" }
    & (Join-Path $BuildDir 'sys_guest_write_tests.exe') | Out-Host
    if ($LASTEXITCODE) { throw "sys_guest_write_tests failed ($LASTEXITCODE)" }
    & (Join-Path $BuildDir 'sys_async_io_tests.exe') | Out-Host
    if ($LASTEXITCODE) { throw "sys_async_io_tests failed ($LASTEXITCODE)" }
    & (Join-Path $BuildDir 'sys_input_tests.exe') | Out-Host
    if ($LASTEXITCODE) { throw "sys_input_tests failed ($LASTEXITCODE)" }
    & (Join-Path $BuildDir 'sys_png_tests.exe') | Out-Host
    if ($LASTEXITCODE) { throw "sys_png_tests failed ($LASTEXITCODE)" }
    & (Join-Path $BuildDir 'sys_ldi_tests.exe') | Out-Host
    if ($LASTEXITCODE) { throw "sys_ldi_tests failed ($LASTEXITCODE)" }
    & (Join-Path $BuildDir 'sys_adapter_tests.exe') | Out-Host
    if ($LASTEXITCODE) { throw "sys_adapter_tests failed ($LASTEXITCODE)" }
    & (Join-Path $BuildDir 'sys_net_tests.exe') | Out-Host
    if ($LASTEXITCODE) { throw "sys_net_tests failed ($LASTEXITCODE)" }
    & (Join-Path $BuildDir 'xdk/xdk_crt_tests.exe') | Out-Host
    if ($LASTEXITCODE) { throw "xdk_crt_tests failed ($LASTEXITCODE)" }
    & (Join-Path $BuildDir 'xdk/xdk_xapi_tests.exe') | Out-Host
    if ($LASTEXITCODE) { throw "xdk_xapi_tests failed ($LASTEXITCODE)" }
    & (Join-Path $BuildDir 'xdk/xdk_xaudio_tests.exe') | Out-Host
    if ($LASTEXITCODE) { throw "xdk_xaudio_tests failed ($LASTEXITCODE)" }
    & (Join-Path $BuildDir 'xdk/xdk_zlib_tests.exe') | Out-Host
    if ($LASTEXITCODE) { throw "xdk_zlib_tests failed ($LASTEXITCODE)" }
    & (Join-Path $BuildDir 'xdk/xdk_libpng_tests.exe') | Out-Host
    if ($LASTEXITCODE) { throw "xdk_libpng_tests failed ($LASTEXITCODE)" }
    & (Join-Path $BuildDir 'xdk/xdk_crt_math_tests.exe') | Out-Host
    if ($LASTEXITCODE) { throw "xdk_crt_math_tests failed ($LASTEXITCODE)" }
    & (Join-Path $BuildDir 'xdk/xdk_xaudio_reverb_tests.exe') | Out-Host
    if ($LASTEXITCODE) { throw "xdk_xaudio_reverb_tests failed ($LASTEXITCODE)" }
    & (Join-Path $BuildDir 'xdk/xdk_d3d_tests.exe') | Out-Host
    if ($LASTEXITCODE) { throw "xdk_d3d_tests failed ($LASTEXITCODE)" }
    & (Join-Path $BuildDir 'xdk/xdk_d3d_state_tests.exe') | Out-Host
    if ($LASTEXITCODE) { throw "xdk_d3d_state_tests failed ($LASTEXITCODE)" }
    & (Join-Path $BuildDir 'cpu/cpu_isa_tests.exe') | Out-Host
    if ($LASTEXITCODE) { throw "cpu_isa_tests failed ($LASTEXITCODE)" }
    $cpuImports = Join-Path $BuildDir 'cpu/cpu_imports_tests.exe'
    if (Test-Path $cpuImports) {
        & $cpuImports | Out-Host
        if ($LASTEXITCODE) { throw "cpu_imports_tests failed ($LASTEXITCODE)" }
    }
    $cpuBind = Join-Path $BuildDir 'cpu/cpu_bind_tests.exe'
    if (Test-Path $cpuBind) {
        & $cpuBind | Out-Host
        if ($LASTEXITCODE) { throw "cpu_bind_tests failed ($LASTEXITCODE)" }
    }
    $cpuIsaRex = Join-Path $BuildDir 'cpu/cpu_isa_tests_rex.exe'
    if (Test-Path $cpuIsaRex) {
        & $cpuIsaRex | Out-Host
        if ($LASTEXITCODE) { throw "cpu_isa_tests_rex failed ($LASTEXITCODE)" }
    }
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
    & (Join-Path $BuildDir 'gfx/gfx_cp_tests.exe') | Out-Host
    if ($LASTEXITCODE) { throw "gfx_cp_tests failed ($LASTEXITCODE)" }
    & (Join-Path $BuildDir 'gfx/gfx_cp_packet_tests.exe') | Out-Host
    if ($LASTEXITCODE) { throw "gfx_cp_packet_tests failed ($LASTEXITCODE)" }
    & (Join-Path $BuildDir 'gfx/gfx_flat_key_map_tests.exe') | Out-Host
    if ($LASTEXITCODE) { throw "gfx_flat_key_map_tests failed ($LASTEXITCODE)" }
    & (Join-Path $BuildDir 'gfx/gfx_recipe_store_tests.exe') | Out-Host
    if ($LASTEXITCODE) { throw "gfx_recipe_store_tests failed ($LASTEXITCODE)" }
    & (Join-Path $BuildDir 'gfx/gfx_patch_tests.exe') | Out-Host
    if ($LASTEXITCODE) { throw "gfx_patch_tests failed ($LASTEXITCODE)" }
    & (Join-Path $BuildDir 'gfx/gfx_index_tests.exe') | Out-Host
    if ($LASTEXITCODE) { throw "gfx_index_tests failed ($LASTEXITCODE)" }
    & (Join-Path $BuildDir 'gfx/gfx_write_back_tests.exe') | Out-Host
    if ($LASTEXITCODE) { throw "gfx_write_back_tests failed ($LASTEXITCODE)" }
    & (Join-Path $BuildDir 'gfx/gfx_watch_spans_tests.exe') | Out-Host
    if ($LASTEXITCODE) { throw "gfx_watch_spans_tests failed ($LASTEXITCODE)" }
    & (Join-Path $BuildDir 'gfx/gfx_shader_tests.exe') | Out-Host
    if ($LASTEXITCODE) { throw "gfx_shader_tests failed ($LASTEXITCODE)" }
    & (Join-Path $BuildDir 'gfx/gfx_vulkan_tests.exe') | Out-Host
    if ($LASTEXITCODE) { throw "gfx_vulkan_tests failed ($LASTEXITCODE)" }
    & (Join-Path $BuildDir 'gfx/gfx_render_tests.exe') | Out-Host
    if ($LASTEXITCODE) { throw "gfx_render_tests failed ($LASTEXITCODE)" }
    & (Join-Path $BuildDir 'gfx/gfx_fsr_tests.exe') | Out-Host
    if ($LASTEXITCODE) { throw "gfx_fsr_tests failed ($LASTEXITCODE)" }
    & (Join-Path $BuildDir 'gfx/gfx_bind_bench.exe') | Out-Host
    if ($LASTEXITCODE) { throw "gfx_bind_bench failed ($LASTEXITCODE)" }
    & (Join-Path $BuildDir 'gfx/gfx_submit_tests.exe') | Out-Host
    if ($LASTEXITCODE) { throw "gfx_submit_tests failed ($LASTEXITCODE)" }
    & (Join-Path $BuildDir 'gfx/gfx_draw_bench.exe') --frames 4 --draws 200 | Out-Host
    if ($LASTEXITCODE) { throw "gfx_draw_bench failed ($LASTEXITCODE)" }
    & (Join-Path $BuildDir 'gfx/gfx_overlay_tests.exe') | Out-Host
    if ($LASTEXITCODE) { throw "gfx_overlay_tests failed ($LASTEXITCODE)" }
    & (Join-Path $BuildDir 'gfx/gfx_texture_watch_tests.exe') | Out-Host
    if ($LASTEXITCODE) { throw "gfx_texture_watch_tests failed ($LASTEXITCODE)" }
    & (Join-Path $BuildDir 'gfx/gfx_texture_load_tests.exe') | Out-Host
    if ($LASTEXITCODE) { throw "gfx_texture_load_tests failed ($LASTEXITCODE)" }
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
    $bench = Join-Path $BuildDir 'bench/any360_bench.exe'
    $benchExpected = Join-Path $Root 'bench/expected'
    if (Test-Path $bench) {
        foreach ($scene in @(@('city', 'city.txt'), @('msaa --samples 2', 'msaa2.txt'), @('msaa --samples 4', 'msaa4.txt'), @('xma', 'xma.txt'), @('stream', 'stream.txt'), @('jobs', 'jobs.txt'), @('hdr', 'hdr.txt'), @('hdr --hdr-format 16', 'hdr16.txt'), @('records', 'records.txt'), @('city --memexport', 'memexport.txt'), @('exports --bench v2', 'exports.txt'), @('exports-stream --bench v2', 'exports-stream.txt', '--frames 12 --warmup 2'), @('gpu --bench v2', 'gpu.txt'))) {
            $scene_args = @('--scene') + ($scene[0] -split ' ') + @('--frames', '240', '--timeout', '120', '--check', (Join-Path $benchExpected $scene[1]))
            if ($scene.Count -gt 2) { $scene_args += $scene[2] -split ' ' }
            & $bench @scene_args | Select-String 'any360_bench: (check|scene|[0-9.]+ FPS|[0-9]+ failing|TIMEOUT)' | Out-Host
            if ($LASTEXITCODE) { throw "any360_bench $($scene[0]) failed ($LASTEXITCODE)" }
            $suiteCovered += 'any360_bench_' + ($scene[0] -split ' ')[0]
        }
    }
    $capture = Join-Path $BuildDir 'gfx/gfx_render_tests.a360cap'
    & (Join-Path $BuildDir 'gfx/gfx_render_tests.exe') --copy --capture $capture | Out-Host
    if ($LASTEXITCODE) { throw "gfx_render_tests failed ($LASTEXITCODE)" }
    & (Join-Path $BuildDir 'gfx/gfx_replay.exe') $capture | Out-Host
    if ($LASTEXITCODE) { throw "gfx_replay failed ($LASTEXITCODE)" }
    # The slow frames' causes over the same capture, a frame held up on purpose for each.
    & (Join-Path $BuildDir 'gfx/gfx_slow_frames_hook_tests.exe') $capture | Select-String 'checks,|\.cpp:[0-9]+:|skipped' | Out-Host
    if ($LASTEXITCODE) { throw "gfx_slow_frames_hook_tests failed ($LASTEXITCODE)" }
    # Two replays of each capture give the same frames on each GPU asked for (gfx_replay_determinism): the synthetic
    # capture above, and the title captures in ANY360_REPLAY_CAPTURES when it is set (never committed: title data).
    $env:ANY360_REPLAY_GPUS = (@($Gpus | Where-Object { $_ }) -join ';')
    try {
        & (Join-Path (Split-Path $cmake) 'ctest.exe') --test-dir $BuildDir -R '^gfx_replay_determinism$' --output-on-failure -V |
            Select-String 'gfx_replay_determinism:|tests passed|tests failed|Skipped' | Out-Host
        if ($LASTEXITCODE) { throw "gfx_replay_determinism failed ($LASTEXITCODE)" }
    } finally {
        Remove-Item Env:ANY360_REPLAY_GPUS -ErrorAction SilentlyContinue
    }
    # The GPU tests under the Vulkan validation layer, on each GPU asked for: no validation message allowed.
    $layers = @()
    $key = 'HKLM:\SOFTWARE\Khronos\Vulkan\ExplicitLayers'
    if (Test-Path $key) { $layers = @((Get-Item $key).Property | Where-Object { $_ -like '*VkLayer_khronos_validation.json' }) }
    if (-not $NoValidation -and $layers.Count) {
        $env:VK_INSTANCE_LAYERS = 'VK_LAYER_KHRONOS_validation'
        try {
            foreach ($gpu in $Gpus) {
                foreach ($test in @('gfx_vulkan_tests', 'gfx_render_tests', 'gfx_bind_bench', 'gfx_submit_tests', 'gfx_draw_bench', 'gfx_resolve_bench', 'gfx_resource_tests', 'gfx_overlay_tests', 'gfx_texture_watch_tests', 'gfx_present_queue_tests', 'gfx_fsr_tests') | Where-Object { Test-Path (Join-Path $BuildDir "gfx/$_.exe") }) {
                    $suiteCovered += $test
                    $test_args = @(); if ($gpu) { $test_args += $gpu }
                    # gfx_render_tests and gfx_submit_tests under synchronization validation too: a missing barrier is reported every time
                    # rather than showing as a race now and then.
                    if ($test -in @('gfx_render_tests', 'gfx_submit_tests')) { $env:VK_LAYER_VALIDATE_SYNC = '1'; $env:VK_LAYER_SYNCVAL_SHADER_ACCESSES_HEURISTIC = '1' }
                    try {
                        $out = & (Join-Path $BuildDir "gfx/$test.exe") @test_args 2>&1 | ForEach-Object { "$_" }
                    } finally {
                        Remove-Item Env:VK_LAYER_VALIDATE_SYNC, Env:VK_LAYER_SYNCVAL_SHADER_ACCESSES_HEURISTIC -ErrorAction SilentlyContinue
                    }
                    if ($LASTEXITCODE) { $out | Out-Host; throw "$test failed under validation on '$gpu' ($LASTEXITCODE)" }
                    $errors = @($out | Select-String -SimpleMatch 'Validation Error')
                    $device = ($out | Select-String -Pattern '(NVIDIA|AMD|Intel|Radeon)[^,(]*' | Select-Object -First 1).Matches.Value
                    "$($test): validation layer on $(if ($device) { $device } elseif ($gpu) { $gpu } else { 'the default GPU' }), $($errors.Count) validation messages" | Out-Host
                    if ($errors.Count) { ($out | Select-String -SimpleMatch 'VUID' | Select-Object -First 5) | Out-Host; throw "$($test): validation errors on '$gpu'" }
                }
                # Depth surfaces forced to D32S8, the format of devices that cannot attach D24S8.
                $env:ANY360_DEPTH_D32S8 = '1'
                try {
                    $test_args = @(); if ($gpu) { $test_args += $gpu }
                    $out = & (Join-Path $BuildDir 'gfx/gfx_render_tests.exe') @test_args 2>&1 | ForEach-Object { "$_" }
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
                        $out = & $bench @bench_args 2>&1 | ForEach-Object { "$_" }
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
    & (Join-Path $BuildDir 'sys_io_tests.exe') --trials $Trials | Out-Host
    if ($LASTEXITCODE) { throw "sys_io_tests failed ($LASTEXITCODE)" }
    & (Join-Path $BuildDir 'sys_runtime_tests.exe') --trials $Trials | Out-Host
    if ($LASTEXITCODE) { throw "sys_runtime_tests failed ($LASTEXITCODE)" }
    & (Join-Path $BuildDir 'host/rexglue/host_rexglue_tests.exe') | Out-Host
    if ($LASTEXITCODE) { throw "host_rexglue_tests failed ($LASTEXITCODE)" }
    & (Join-Path $BuildDir 'host/rexglue/host_players_tests.exe') | Out-Host
    if ($LASTEXITCODE) { throw "host_players_tests failed ($LASTEXITCODE)" }
    & (Join-Path $BuildDir 'host/rexglue/host_system_tests.exe') | Out-Host
    if ($LASTEXITCODE) { throw "host_system_tests failed ($LASTEXITCODE)" }
    & (Join-Path $BuildDir 'host/rexglue/host_direct_calls_tests.exe') | Out-Host
    if ($LASTEXITCODE) { throw "host_direct_calls_tests failed ($LASTEXITCODE)" }
    & (Join-Path $BuildDir 'host/rexglue/host_direct_calls_tests.exe') kept | Out-Host
    if ($LASTEXITCODE) { throw "host_direct_calls_tests kept failed ($LASTEXITCODE)" }
    & (Join-Path $BuildDir 'host/rexglue/host_abi_bench.exe') --check-pin | Out-Host
    if ($LASTEXITCODE) { throw "host_abi_bench --check-pin failed ($LASTEXITCODE)" }
    & (Join-Path $BuildDir 'host/rexglue/host_crypt_bench.exe') --check | Out-Host
    if ($LASTEXITCODE) { throw "host_crypt_bench --check failed ($LASTEXITCODE)" }
    $dispatchTable = Join-Path $BuildDir 'host/rexglue/host_dispatch_table_tests.exe'
    if (Test-Path $dispatchTable) {
        & $dispatchTable | Out-Host
        if ($LASTEXITCODE) { throw "host_dispatch_table_tests failed ($LASTEXITCODE)" }
    } else {
        Write-Host 'host_dispatch_table_tests: skipped (the reference runtime has no compact function table)'
    }
    & (Join-Path $BuildDir 'host/rexglue/host_diagnostics_tests.exe') | Out-Host
    if ($LASTEXITCODE) { throw "host_diagnostics_tests failed ($LASTEXITCODE)" }
    & (Join-Path $BuildDir 'host/rexglue/host_thread_stacks_tests.exe') | Out-Host
    if ($LASTEXITCODE) { throw "host_thread_stacks_tests failed ($LASTEXITCODE)" }
    & (Join-Path $BuildDir 'host/rexglue/host_hotkeys_tests.exe') | Out-Host
    if ($LASTEXITCODE) { throw "host_hotkeys_tests failed ($LASTEXITCODE)" }
    & (Join-Path $BuildDir 'host/rexglue/host_title_window_tests.exe') | Out-Host
    if ($LASTEXITCODE) { throw "host_title_window_tests failed ($LASTEXITCODE)" }
    & (Join-Path $BuildDir 'host/rexglue/host_keyboard_tests.exe') | Out-Host
    if ($LASTEXITCODE) { throw "host_keyboard_tests failed ($LASTEXITCODE)" }
    & (Join-Path $BuildDir 'host/rexglue/host_xdk_sides_tests.exe') | Out-Host
    if ($LASTEXITCODE) { throw "host_xdk_sides_tests failed ($LASTEXITCODE)" }
    & (Join-Path $BuildDir 'host/rexglue/host_d3d_ring_tests.exe') | Out-Host
    if ($LASTEXITCODE) { throw "host_d3d_ring_tests failed ($LASTEXITCODE)" }
    & (Join-Path $BuildDir 'host/rexglue/host_d3d_layout_tests.exe') | Out-Host
    if ($LASTEXITCODE) { throw "host_d3d_layout_tests failed ($LASTEXITCODE)" }
    & (Join-Path $BuildDir 'host/rexglue/host_module_imports_tests.exe') | Out-Host
    if ($LASTEXITCODE) { throw "host_module_imports_tests failed ($LASTEXITCODE)" }
    $xma = Join-Path $BuildDir 'xma_tests.exe'  # built where FFmpeg is (Any360's own on x86-64)
    if (Test-Path $xma) {
        & $xma | Out-Host
        if ($LASTEXITCODE) { throw "xma_tests failed ($LASTEXITCODE)" }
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
} finally {
    foreach ($name in @([Environment]::GetEnvironmentVariables().Keys)) {
        if (-not $saved.Contains($name)) { Remove-Item -LiteralPath "Env:$name" -ErrorAction SilentlyContinue }
    }
    foreach ($name in $saved.Keys) { Set-Item -LiteralPath "Env:$name" -Value $saved[$name] }
}
