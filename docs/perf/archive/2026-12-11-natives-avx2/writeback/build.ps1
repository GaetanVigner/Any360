param([string]$Root = 'F:\Any360\any360-avx2', [string]$BuildDir = 'F:\Any360\any360-avx2\out\sys', [string[]]$Targets = @(), [string]$Log)
$ErrorActionPreference = 'Stop'
$Targets = @($Targets | ForEach-Object { $_ -split "," } | Where-Object { $_ })
. F:\Crackdown\tools\machine-lock.ps1
$ReferenceSdk = $null
foreach ($cfg in Get-ChildItem (Join-Path $Root 'titles\*\pipeline.json')) {
    $json = Get-Content $cfg -Raw | ConvertFrom-Json
    if ($json.reference_sdk -and (Test-Path $json.reference_sdk)) { $ReferenceSdk = $json.reference_sdk; break }
}
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
$query = @('-latest', '-products', '*', '-requires', 'Microsoft.VisualStudio.Component.VC.Tools.x86.x64', 'Microsoft.VisualStudio.Component.VC.Llvm.Clang')
$vsRoot = "$(& $vswhere @query -property installationPath)".Trim()
$llvm = Join-Path $vsRoot 'VC\Tools\Llvm\x64\bin'
$cmake = Join-Path $vsRoot 'Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe'
$ninja = Join-Path $vsRoot 'Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja\ninja.exe'
$env:PATH = (($env:PATH -split ';') | Where-Object { $_ -and $_ -notmatch 'msys64' }) -join ';'
$env:PATH = "$env:PATH;$(Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer')"
foreach ($line in (cmd.exe /c "`"$(Join-Path $vsRoot 'Common7\Tools\VsDevCmd.bat')`" -arch=x64 -host_arch=x64 -no_logo >nul && set")) {
    if ($line -match '^([^=]+)=(.*)$') { Set-Item -Path "Env:$($Matches[1])" -Value $Matches[2] }
}
$env:PATH = "$llvm;$(Split-Path $cmake);$(Split-Path $ninja);$env:PATH"
if (-not (Test-Path (Join-Path $BuildDir 'CMakeCache.txt'))) {
    Invoke-Unlocked -Jobs 2 -Name "natives-avx2 configure $BuildDir" -ScriptBlock {
        & $cmake -S (Join-Path $Root 'layer\sys') -B $BuildDir -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo `
            "-DCMAKE_CXX_COMPILER:FILEPATH=$(Join-Path $llvm 'clang++.exe')" "-DCMAKE_LINKER:FILEPATH=$(Join-Path $llvm 'lld-link.exe')" `
            "-DCMAKE_MAKE_PROGRAM:FILEPATH=$ninja" "-DANY360_REFERENCE_SDK=$ReferenceSdk" "-DANY360_NASM:FILEPATH=F:/Crackdown/tools/nasm/nasm-2.16.03/nasm.exe" 2>&1 | Out-Null
        if ($LASTEXITCODE) { throw "configure failed $LASTEXITCODE" }
    }
}
Invoke-Build -BuildDir $BuildDir -Target $Targets -Name "natives-avx2 build $BuildDir" 2>&1 | Select-Object -Last 30 | Out-Host
Assert-FreshBuild -BuildDir $BuildDir
'BUILD OK' | Out-Host
