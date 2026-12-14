# The suite for gpu-fn-resolve-sample: configure out\sys, build it in the title-build queue, check it is fresh, then
# layer\sys\test.ps1 on NVIDIA and Radeon under the machine lock (its own cmake --build is then a no-op).
$wt = 'F:\Any360\any360-gpufn-resolve'
$build = "$wt\out\sys"
$log = "$wt\out\runners\suite.log"
$nasm = 'F:\Crackdown\tools\nasm\nasm-2.16.03\nasm.exe'
. F:\Crackdown\tools\machine-lock.ps1

$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
$query = @('-latest', '-products', '*', '-requires', 'Microsoft.VisualStudio.Component.VC.Tools.x86.x64', 'Microsoft.VisualStudio.Component.VC.Llvm.Clang')
$vsRoot = "$(& $vswhere @query -property installationPath)".Trim()
$llvm = Join-Path $vsRoot 'VC\Tools\Llvm\x64\bin'
$cmake = Join-Path $vsRoot 'Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe'
$ninja = Join-Path $vsRoot 'Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja\ninja.exe'
$sdk = $null
foreach ($cfg in Get-ChildItem "$wt\titles\*\pipeline.json") {
    $json = Get-Content $cfg -Raw | ConvertFrom-Json
    if ($json.reference_sdk -and (Test-Path $json.reference_sdk)) { $sdk = $json.reference_sdk; break }
}
if (-not $sdk) { throw 'no reference SDK' }
foreach ($line in (cmd.exe /c "`"$(Join-Path $vsRoot 'Common7\Tools\VsDevCmd.bat')`" -arch=x64 -host_arch=x64 -no_logo >nul && set")) {
    if ($line -match '^([^=]+)=(.*)$') { Set-Item -Path "Env:$($Matches[1])" -Value $Matches[2] }
}
$env:PATH = "$llvm;$(Split-Path $cmake);$(Split-Path $ninja);F:\Crackdown\tools\nasm\nasm-2.16.03;$env:PATH"
if (-not (Test-Path "$build\build.ninja")) {
    Invoke-Unlocked -Name 'gpu-fn-resolve-sample configure sys' -ScriptBlock {
        & $cmake -S "$wt\layer\sys" -B $build -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo `
            "-DCMAKE_CXX_COMPILER:FILEPATH=$(Join-Path $llvm 'clang++.exe')" "-DCMAKE_LINKER:FILEPATH=$(Join-Path $llvm 'lld-link.exe')" `
            "-DCMAKE_MAKE_PROGRAM:FILEPATH=$ninja" "-DANY360_REFERENCE_SDK=$sdk" "-DANY360_NASM:FILEPATH=$nasm" | Out-Host
        if ($LASTEXITCODE) { throw "configure failed ($LASTEXITCODE)" }
    }
}
Invoke-Build -BuildDir $build -Title 'gpu-fn-resolve-sample suite' -Name 'gpu-fn-resolve-sample suite'
Assert-FreshBuild $build
Invoke-WithMachineLock -Lane AB -Cores 0x0F00 -Name 'gpu-fn-resolve-sample suite (NVIDIA, Radeon)' -ScriptBlock {
    Assert-FreshBuild $build
    $env:CMAKE_BUILD_PARALLEL_LEVEL = '1'
    "start $(Get-Date -Format s) commit $(git -C $wt rev-parse --short HEAD)" | Out-File $log -Encoding utf8
    & powershell -NoProfile -File "$wt\layer\sys\test.ps1" -ReferenceSdk $sdk -BuildDir $build -Gpus NVIDIA,Radeon -Nasm $nasm 2>&1 |
        ForEach-Object { "$_" } | Out-File $log -Append -Encoding utf8
    $code = $LASTEXITCODE
    "suite exit=$code end $(Get-Date -Format s)" | Add-Content $log
    "suite exit=$code, log $((Get-Item $log).Length) bytes"
}
