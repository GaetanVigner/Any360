param(
    [string[]]$Variants = @('simpsons-base', 'simpsons-compact'),
    [string]$Any360 = 'F:/Any360/any360-simpsons-ab',
    [string]$Log = 'F:\Crackdown\scratch\cpu-dispatch\simpsons_build.log'
)
$ErrorActionPreference = 'Stop'
$S = 'F:\Crackdown\scratch\cpu-dispatch'
$D = 'F:\Any360\sdk-dispatch'
$env:CMAKE_BUILD_PARALLEL_LEVEL = '1'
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
foreach ($v in $Variants) {
    $root = "$D\$v\simpsons"
    $build = "$root\out\build\rwdi"
    try {
        Invoke-Unlocked -Name "simpsons-ab configure $v" -ScriptBlock {
            $ErrorActionPreference = 'Continue'
            & $cmake -S $root -B $build -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ `
                "-DCMAKE_LINKER:FILEPATH=$llvm\lld-link.exe" "-DCMAKE_MAKE_PROGRAM:FILEPATH=$ninja" `
                "-DREXSDK_DIR=$D/$v/tools/rexglue-sdk" "-DSIMPSONS_ANY360_DIR=$Any360" `
                "-DANY360_NASM=F:/Crackdown/tools/nasm/nasm-2.16.03/nasm.exe" "-DGIT_EXECUTABLE=$S\fakegit\git.bat" "-DCMAKE_C_FLAGS=-march=x86-64-v3" "-DCMAKE_CXX_FLAGS=-march=x86-64-v3" `
                -DREXGLUE_ENABLE_LTO=ON -DREXGLUE_ENABLE_TRACY=ON -DREXGLUE_ENABLE_PERF_COUNTERS=ON -DREXGLUE_USE_D3D11=ON -DREXGLUE_BUILD_TESTS=OFF 2>&1 |
                ForEach-Object { "$_" } | Add-Content $Log
            "$v configure exit=$LASTEXITCODE" | Add-Content $Log
        }
        $stale = Select-String -LiteralPath "$build\CMakeCache.txt" -SimpleMatch 'any360-cpu-dispatch' -Quiet
        if ($stale) { throw "$v CMakeCache still points at the deleted worktree" }
        $ErrorActionPreference = 'Continue'
        Invoke-Build -BuildDir $build -Target simpsons -Title 'simpsons-ab' -Name "simpsons-ab build $v" *>&1 | ForEach-Object { "$_" } | Add-Content $Log
        $ErrorActionPreference = 'Stop'
        Assert-FreshBuild $build
        $exe = "$build\simpsons.exe"
        $hash = (Get-FileHash $exe -Algorithm SHA256).Hash.Substring(0, 16)
        $compact = [bool](Select-String -LiteralPath $exe -SimpleMatch 'PPCDispatchAnchor' -Quiet)
        "$v ok fresh exe=$hash anchor-string=$compact time=$((Get-Item $exe).LastWriteTime.ToString('s'))" | Add-Content $Log
        "$v ok fresh exe=$hash anchor-string=$compact"
    } catch {
        "$v FAILED: $_" | Add-Content $Log
        "$v FAILED: $_"
    }
}

