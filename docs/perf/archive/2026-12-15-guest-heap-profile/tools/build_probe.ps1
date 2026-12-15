# A title's heap-probe build in its own folder: the title's existing build settings (its CMakeCache), Any360 from the
# fx-guest-heap worktree, the probe added through CMAKE_PROJECT_<title>_INCLUDE (title source untouched).
param([Parameter(Mandatory)][string]$Title, [Parameter(Mandatory)][string]$SourceCache, [Parameter(Mandatory)][string]$Any360Var,
      [Parameter(Mandatory)][string]$Build)
$ErrorActionPreference = 'Stop'
$S = 'F:\Crackdown\scratch\fx-kernel\heap\probe'
$Log = "$S\build_$Title.log"
$Any360 = 'F:/Any360/any360-fx-heap'
. F:\Crackdown\tools\machine-lock.ps1
$env:ANY360_NASM_DIR = 'F:\Crackdown\tools\nasm\nasm-2.16.03'
$env:PATH = "$env:PATH;$(Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer')"
$vs = 'F:\VisualStudio'
$llvm = "$vs\VC\Tools\Llvm\x64\bin"
$cmake = "$vs\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe"
$ninja = "$vs\Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja\ninja.exe"
foreach ($line in (cmd.exe /c "`"$vs\Common7\Tools\VsDevCmd.bat`" -arch=x64 -host_arch=x64 -no_logo >nul && set")) {
    if ($line -match '^([^=]+)=(.*)$') { Set-Item -Path "Env:$($Matches[1])" -Value $Matches[2] }
}
$env:PATH = "$llvm;$(Split-Path $cmake);$(Split-Path $ninja);$env:PATH"
$src = ''
$init = New-Object Text.StringBuilder
foreach ($line in Get-Content -LiteralPath $SourceCache) {
    if ($line -match '^CMAKE_HOME_DIRECTORY:INTERNAL=(.*)$') { $src = $Matches[1]; continue }
    if ($line -notmatch '^([A-Za-z0-9_\-\.]+):([A-Z]+)=(.*)$') { continue }
    $name, $type, $value = $Matches[1], $Matches[2], $Matches[3]
    if ($type -in 'INTERNAL', 'STATIC') { continue }
    if ($name -like '*-ADVANCED' -or $name -like 'FETCHCONTENT_*') { continue }
    if ($name -like 'CMAKE_PROJECT_*_INCLUDE') { continue }
    if ($type -eq 'UNINITIALIZED') { $type = 'STRING' }
    if ($name -eq $Any360Var) { $value = $Any360 }
    [void]$init.AppendLine("set($name [==[$value]==] CACHE $type `"`")")
}
[void]$init.AppendLine("set(CMAKE_PROJECT_${Title}_INCLUDE [==[$S/inject_$Title.cmake]==] CACHE FILEPATH `"`")")
if ($init.ToString() -notmatch [regex]::Escape($Any360Var)) { [void]$init.AppendLine("set($Any360Var [==[$Any360]==] CACHE PATH `"`")") }
[IO.File]::WriteAllText("$S\init_$Title.cmake", $init.ToString())
"start $(Get-Date -Format s) source $src any360 $(git -C $Any360 rev-parse --short HEAD)" | Out-File $Log -Encoding utf8
Invoke-Unlocked -Name "fx-kernel $Title probe configure" -ScriptBlock {
    $ErrorActionPreference = 'Continue'
    & $cmake -S $src -B $Build -G Ninja -C "$S\init_$Title.cmake" 2>&1 | ForEach-Object { "$_" } | Add-Content $Log
    "configure exit=$LASTEXITCODE" | Add-Content $Log
}
$ErrorActionPreference = 'Continue'
Invoke-Build -BuildDir $Build -Target $Title -Title "$Title-heap-probe" -Name "fx-kernel $Title heap probe" *>&1 | ForEach-Object { "$_" } | Add-Content $Log
$ErrorActionPreference = 'Stop'
Assert-FreshBuild $Build
"ok $((Get-Item "$Build\$Title.exe").LastWriteTime.ToString('s'))" | Add-Content $Log
"$Title BUILD OK"
