# Simpsons with the heap probe, against the fx-guest-heap worktree, in its own build folder (title source untouched).
$ErrorActionPreference = 'Stop'
$S = 'F:\Crackdown\scratch\fx-kernel\heap\probe'
$Log = "$S\build_sim.log"
$root = 'F:\The simpsons\recomp-win\simpsons'
$build = 'F:\Crackdown\scratch\fx-kernel\sim-build'
$Any360 = 'F:/Any360/any360-fx-heap'
$env:ANY360_NASM_DIR = 'F:\Crackdown\tools\nasm\nasm-2.16.03'
. F:\Crackdown\tools\machine-lock.ps1
$env:PATH = "$env:PATH;$(Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer')"
$vs = 'F:\VisualStudio'
$llvm = "$vs\VC\Tools\Llvm\x64\bin"
$cmake = "$vs\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe"
$ninja = "$vs\Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja\ninja.exe"
foreach ($line in (cmd.exe /c "`"$vs\Common7\Tools\VsDevCmd.bat`" -arch=x64 -host_arch=x64 -no_logo >nul && set")) {
    if ($line -match '^([^=]+)=(.*)$') { Set-Item -Path "Env:$($Matches[1])" -Value $Matches[2] }
}
$env:PATH = "$llvm;$(Split-Path $cmake);$(Split-Path $ninja);$env:PATH"
"start $(Get-Date -Format s) any360 $(git -C $Any360 rev-parse --short HEAD)" | Out-File $Log -Encoding utf8
Invoke-Unlocked -Name 'fx-kernel simpsons probe configure' -ScriptBlock {
    $ErrorActionPreference = 'Continue'
    & $cmake -S $root -B $build -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ `
        "-DCMAKE_LINKER:FILEPATH=$llvm\lld-link.exe" "-DCMAKE_MAKE_PROGRAM:FILEPATH=$ninja" `
        "-DREXSDK_DIR=F:/The simpsons/recomp-win/tools/rexglue-sdk" "-DSIMPSONS_ANY360_DIR=$Any360" `
        "-DANY360_NASM=F:/Crackdown/tools/nasm/nasm-2.16.03/nasm.exe" "-DCMAKE_C_FLAGS=-march=x86-64-v3" "-DCMAKE_CXX_FLAGS=-march=x86-64-v3" `
        "-DCMAKE_PROJECT_simpsons_INCLUDE=$S/inject_simpsons.cmake" `
        -DREXGLUE_ENABLE_LTO=ON -DREXGLUE_ENABLE_TRACY=ON -DREXGLUE_ENABLE_PERF_COUNTERS=ON -DREXGLUE_USE_VULKAN=ON -DREXGLUE_BUILD_TESTS=OFF -DANY360_HOST_AUDIO=ON 2>&1 |
        ForEach-Object { "$_" } | Add-Content $Log
    "configure exit=$LASTEXITCODE" | Add-Content $Log
}
$ErrorActionPreference = 'Continue'
Invoke-Build -BuildDir $build -Target simpsons -Title 'simpsons-heap-probe' -Name 'fx-kernel simpsons heap probe' *>&1 | ForEach-Object { "$_" } | Add-Content $Log
$ErrorActionPreference = 'Stop'
Assert-FreshBuild $build
"ok $((Get-Item "$build\simpsons.exe").LastWriteTime.ToString('s'))" | Add-Content $Log
'BUILD OK'
