<#
.SYNOPSIS
  Builds ReXGlue's code generator (rexglue.exe) from the pinned release source plus Any360's patch series
  (sdk\rexglue-sdk\patches), and installs it into a shared SDK every port's -Sdk / rexglue_DIR points to.

.DESCRIPTION
  The shared SDK is a copy of -Base (the SDK install the ports build against today: include\, lib\, bin\, its
  runtime and GPU plugin) with bin\rexglue.exe replaced by the patched build and the install patches
  (sdk\rexglue-sdk\install, paths of the install) applied to its files. The runtime a port links stays the one of
  -Base.
  The ReXGlue source is a clone of the release tag kept in <shared>\src (fetched once from the network); every run
  resets it to the pinned commit and applies the series in name order. The build tree (src\out) is kept.
  -Check runs tools\test_sdk_series.py (the series applies to the pinned commit, in a scratch index: no network, no
  build, the clone untouched) and, when the shared SDK exists, checks that it was built from the current series and
  -Base.

.EXAMPLE
  .\sdk\build-rexglue.ps1            # build and install <shared>\win-amd64
  .\sdk\build-rexglue.ps1 -Check     # the series applies to the pinned release; the install is current
#>
param(
    [string]$Shared,  # default: $env:ANY360_REXGLUE_DIR, else rexglue-sdk beside this checkout
    [string]$Base,    # default: "reference_sdk" of the first titles\<title>\pipeline.json that names one
    [switch]$Check,
    [int]$Jobs = 0
)
$ErrorActionPreference = 'Stop'
$Root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$SeriesDir = Join-Path $PSScriptRoot 'rexglue-sdk'
$PatchDir = Join-Path $SeriesDir 'patches'
$InstallPatchDir = Join-Path $SeriesDir 'install'
if (-not $Shared) { $Shared = if ($env:ANY360_REXGLUE_DIR) { $env:ANY360_REXGLUE_DIR } else { Join-Path (Split-Path $Root) 'rexglue-sdk' } }
$Src = Join-Path $Shared 'src'
$Install = Join-Path $Shared 'win-amd64'
$StampName = 'any360-rexglue.txt'

function Read-KeyValueFile([string]$Path) {
    $values = [ordered]@{}
    foreach ($line in Get-Content -LiteralPath $Path) {
        if ($line -match '^\s*(#|$)') { continue }
        if ($line -notmatch '^([^=]+)=(.*)$') { throw "${Path}: not KEY=VALUE: $line" }
        $values[$Matches[1].Trim()] = $Matches[2].Trim()
    }
    return $values
}

function Invoke-Native([string]$What, [scriptblock]$Command) {
    & $Command
    if ($LASTEXITCODE) { throw "$What failed ($LASTEXITCODE)" }
}

function Get-Sha256([string]$Path) { return (Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash }

function Get-BaseSdk {
    if ($Base) { return (Resolve-Path $Base).Path }
    foreach ($cfg in Get-ChildItem (Join-Path $Root 'titles\*\pipeline.json')) {
        $json = Get-Content $cfg -Raw | ConvertFrom-Json
        if ($json.reference_sdk -and (Test-Path $json.reference_sdk)) { return (Resolve-Path $json.reference_sdk).Path }
    }
    throw 'No base SDK: pass -Base or set "reference_sdk" in a titles\<title>\pipeline.json'
}

# The inputs the installed rexglue.exe was built from: the pinned release, each patch and the base SDK's files.
function Get-Inputs([string]$BaseSdk) {
    $lines = [Collections.Generic.List[string]]::new()
    $lines.Add("baseline=$($Baseline['SDK_TAG']) $($Baseline['SDK_COMMIT'])")
    foreach ($patch in $Patches) { $lines.Add("patch $($patch.Name)=$(Get-Sha256 $patch.FullName)") }
    foreach ($patch in $InstallPatches) { $lines.Add("install $($patch.Name)=$(Get-Sha256 $patch.FullName)") }
    $lines.Add("base=$BaseSdk")
    foreach ($leaf in @('bin\rexruntime.dll', 'bin\rexgpu-xenos.dll', 'lib\rexruntime.lib')) {
        $lines.Add("base $leaf=$(Get-Sha256 (Join-Path $BaseSdk $leaf))")
    }
    return $lines
}

# Windows checks out libmspack's symlinks as text files; the build needs the files they point to.
function Repair-SymlinkCopies([string]$Folder) {
    foreach ($line in (git -C $Folder ls-files -s)) {
        if ($line -notmatch '^120000 \S+ \d\t(.+)$') { continue }
        $file = Join-Path $Folder $Matches[1]
        $item = Get-Item -LiteralPath $file
        if ($item.LinkType -or $item.Length -gt 260) { continue }
        $target = Join-Path (Split-Path $file) (Get-Content -LiteralPath $file -Raw).Trim()
        if (Test-Path -LiteralPath $target -PathType Leaf) { Copy-Item -LiteralPath $target $file -Force }
    }
}

function Initialize-Source {
    if (-not (Test-Path -LiteralPath (Join-Path $Src '.git'))) {
        Write-Host "Fetching ReXGlue $($Baseline['SDK_TAG']) from $($Baseline['SDK_REPO']) (network)..."
        New-Item -ItemType Directory -Force $Shared | Out-Null
        Invoke-Native 'git clone' { git clone --branch $Baseline['SDK_TAG'] --depth 1 --recurse-submodules --shallow-submodules --jobs 8 $Baseline['SDK_REPO'] $Src }
    }
    $commit = "$(git -C $Src rev-parse HEAD)".Trim()
    if ($commit -ne $Baseline['SDK_COMMIT']) {
        throw "$Src is at $commit; expected $($Baseline['SDK_TAG']) $($Baseline['SDK_COMMIT']) (delete the folder to fetch it again)"
    }
    Invoke-Native 'git checkout' { git -C $Src checkout -- . }
    Invoke-Native 'git clean' { git -C $Src clean -fdq -e out }
    Repair-SymlinkCopies (Join-Path $Src 'thirdparty\libmspack')
    foreach ($patch in $Patches) { Invoke-Native "git apply $($patch.Name)" { git -C $Src apply $patch.FullName } }
}

function Import-Toolchain {
    $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
    $query = @('-latest', '-products', '*', '-requires', 'Microsoft.VisualStudio.Component.VC.Tools.x86.x64', 'Microsoft.VisualStudio.Component.VC.Llvm.Clang')
    $vsRoot = "$(& $vswhere @query -property installationPath)".Trim()
    if (-not $vsRoot) { throw 'Visual Studio with the C++ x64 tools and C++ Clang tools is required.' }
    $llvm = Join-Path $vsRoot 'VC\Tools\Llvm\x64\bin'
    $tc = @{
        CMake = Join-Path $vsRoot 'Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe'
        Ninja = Join-Path $vsRoot 'Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja\ninja.exe'
        Clang = Join-Path $llvm 'clang.exe'; ClangXX = Join-Path $llvm 'clang++.exe'; LldLink = Join-Path $llvm 'lld-link.exe'
    }
    $env:PATH = (($env:PATH -split ';') | Where-Object { $_ -and $_ -notmatch 'msys64' }) -join ';'
    foreach ($line in (cmd.exe /c "`"$(Join-Path $vsRoot 'Common7\Tools\VsDevCmd.bat')`" -arch=x64 -host_arch=x64 -no_logo >nul && set")) {
        if ($line -match '^([^=]+)=(.*)$') { Set-Item -Path "Env:$($Matches[1])" -Value $Matches[2] }
    }
    $env:PATH = "$llvm;$(Split-Path $tc.CMake);$(Split-Path $tc.Ninja);$env:PATH"
    return $tc
}

function Build-Codegen($Tc) {
    $flags = "$($Baseline['BUILD_FLAGS']) -ffile-prefix-map=$($Src.Replace('\', '/'))=."
    $parallel = @(if ($Jobs -gt 0) { '--parallel', $Jobs } else { '--parallel' })
    Push-Location $Src
    try {
        Invoke-Native 'ReXGlue configure' {
            & $Tc.CMake --preset $Baseline['BUILD_PRESET'] `
                "-DCMAKE_C_COMPILER:FILEPATH=$($Tc.Clang)" "-DCMAKE_CXX_COMPILER:FILEPATH=$($Tc.ClangXX)" `
                "-DCMAKE_LINKER:FILEPATH=$($Tc.LldLink)" "-DCMAKE_MAKE_PROGRAM:FILEPATH=$($Tc.Ninja)" `
                "-DCMAKE_C_FLAGS=$flags" "-DCMAKE_CXX_FLAGS=$flags" | Out-Host
        }
        Invoke-Native 'ReXGlue codegen build' {
            & $Tc.CMake --build "out/build/$($Baseline['BUILD_PRESET'])" --config Release --target rexglue @parallel | Out-Host
        }
    } finally { Pop-Location }
    $built = Join-Path $Src "out\$($Baseline['BUILD_PRESET'])\Release\rexglue.exe"
    if (-not (Test-Path -LiteralPath $built -PathType Leaf)) { throw "ReXGlue build output is missing: $built" }
    return $built
}

function Install-Sdk([string]$BaseSdk, [string]$Built, $Inputs) {
    $next = "$Install.next"
    if (Test-Path -LiteralPath $next) { Remove-Item -LiteralPath $next -Recurse -Force }
    & robocopy $BaseSdk $next /E /NFL /NDL /NJH /NJS /NP /R:1 /W:1 | Out-Null
    if ($LASTEXITCODE -ge 8) { throw "Copying $BaseSdk failed (robocopy $LASTEXITCODE)" }
    Remove-Item -LiteralPath (Join-Path $next 'rexruntime-patch*.txt') -ErrorAction SilentlyContinue
    $ceiling = $env:GIT_CEILING_DIRECTORIES
    $env:GIT_CEILING_DIRECTORIES = $Shared
    try {
        foreach ($patch in $InstallPatches) { Invoke-Native "git apply $($patch.Name)" { git -C $next apply $patch.FullName } }
    } finally { $env:GIT_CEILING_DIRECTORIES = $ceiling }
    $exe = Join-Path $next 'bin\rexglue.exe'
    Copy-Item -LiteralPath $Built -Destination $exe -Force
    if ((Get-Sha256 $exe) -ne (Get-Sha256 $Built)) { throw 'The copy of rexglue.exe does not match its build output' }
    $version = "$(& $exe --version 2>&1)".Trim()
    if ($LASTEXITCODE -or $version -ne $Baseline['SDK_VERSION']) { throw "The patched rexglue.exe does not start against $BaseSdk ('$version', exit $LASTEXITCODE)" }
    $stamp = @($Inputs) + "rexglue.exe=$(Get-Sha256 $exe)"
    Set-Content -LiteralPath (Join-Path $next $StampName) -Value $stamp -Encoding utf8
    if (Test-Path -LiteralPath $Install) {
        $old = "$Install.old"
        if (Test-Path -LiteralPath $old) { Remove-Item -LiteralPath $old -Recurse -Force }
        Rename-Item -LiteralPath $Install -NewName (Split-Path $old -Leaf)
        Rename-Item -LiteralPath $next -NewName (Split-Path $Install -Leaf)
        Remove-Item -LiteralPath $old -Recurse -Force
    } else {
        Rename-Item -LiteralPath $next -NewName (Split-Path $Install -Leaf)
    }
}

function Get-InstallProblems([string]$BaseSdk) {
    $stampFile = Join-Path $Install $StampName
    if (-not (Test-Path -LiteralPath $stampFile)) { return @("$Install has no $StampName (run sdk\build-rexglue.ps1)") }
    $stamp = @(Get-Content -LiteralPath $stampFile | Where-Object { $_ -notlike 'rexglue.exe=*' })
    $want = @(Get-Inputs $BaseSdk)
    if (($stamp -join "`n") -ne ($want -join "`n")) { return @("$Install was built from other inputs than the current series and base (run sdk\build-rexglue.ps1)") }
    $exeLine = Get-Content -LiteralPath $stampFile | Where-Object { $_ -like 'rexglue.exe=*' }
    if ($exeLine -ne "rexglue.exe=$(Get-Sha256 (Join-Path $Install 'bin\rexglue.exe'))") { return @("$Install\bin\rexglue.exe is not the one built from the series") }
    return @()
}

$Baseline = Read-KeyValueFile (Join-Path $SeriesDir 'baseline.env')
$Patches = @(Get-ChildItem -LiteralPath $PatchDir -Filter '*.patch' | Sort-Object Name)
$InstallPatches = @(Get-ChildItem -LiteralPath $InstallPatchDir -Filter '*.patch' | Sort-Object Name)
if (-not $Patches.Count) { throw "No patches in $PatchDir" }

if ($Check) {
    $env:ANY360_REXGLUE_DIR = $Shared
    & python -I (Join-Path $Root 'tools\test_sdk_series.py')
    if ($LASTEXITCODE) { exit 1 }
    if (Test-Path -LiteralPath $Install) {
        $problems = @(Get-InstallProblems (Get-BaseSdk))
        foreach ($problem in $problems) { Write-Host "  $problem" -ForegroundColor Red }
        if ($problems.Count) { exit 1 }
        Write-Host "rexglue-sdk install: $Install is current"
    } else {
        Write-Host "rexglue-sdk install: none at $Install"
    }
    exit 0
}

$baseSdk = Get-BaseSdk
if ((Test-Path -LiteralPath $Install) -and (Test-Path -LiteralPath $baseSdk) -and ((Resolve-Path $Install).Path -eq $baseSdk)) {
    throw '-Base cannot be the shared install itself'
}
$inputs = @(Get-Inputs $baseSdk)
$saved = [Environment]::GetEnvironmentVariables()
try {
    $tc = Import-Toolchain
    Initialize-Source
    $built = Build-Codegen $tc
    Install-Sdk $baseSdk $built $inputs
} finally {
    foreach ($name in @([Environment]::GetEnvironmentVariables().Keys)) { if (-not $saved.Contains($name)) { Remove-Item "Env:$name" -ErrorAction SilentlyContinue } }
    foreach ($name in $saved.Keys) { Set-Item -Path "Env:$name" -Value $saved[$name] }
}
Write-Host "Shared ReXGlue SDK installed: $Install (rexglue.exe from $($Baseline['SDK_TAG']) + $($Patches.Count) patches; runtime from $baseSdk)"
Write-Host "Ports: -Sdk $Install  (rexglue_DIR=$Install\lib\cmake\rexglue), then regenerate."
