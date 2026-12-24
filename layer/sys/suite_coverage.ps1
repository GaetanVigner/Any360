<#
  The suite's coverage of the build's tests (test.ps1). Every test CTest knows and every *_tests executable the build
  makes runs in the suite: the ones test.ps1 runs by name, and the rest through CTest.
#>

# The CTest tests of a build directory: name and the file name of the program they run.
function Get-SuiteRegisteredTests([string]$Ctest, [string]$BuildDir) {
    $json = (& $Ctest --test-dir $BuildDir --show-only=json-v1) -join "`n"
    if ($LASTEXITCODE) { throw "ctest --show-only failed ($LASTEXITCODE)" }
    $list = @()
    foreach ($test in @(($json | ConvertFrom-Json).tests)) {
        $program = if ($test.command) { [IO.Path]::GetFileNameWithoutExtension([string]$test.command[0]) } else { '' }
        $list += [pscustomobject]@{ Name = [string]$test.name; Program = $program }
    }
    return $list
}

# The *_tests executables a build directory holds, by file name, CMake's own folders left out.
function Get-SuiteTestPrograms([string]$BuildDir) {
    $root = (Resolve-Path $BuildDir).Path
    return @(Get-ChildItem -LiteralPath $root -Recurse -File -Filter '*_tests*.exe' |
        Where-Object { $_.FullName.Substring($root.Length) -notmatch '\\(CMakeFiles|_deps)\\' } |
        ForEach-Object { $_.BaseName } | Sort-Object -Unique)
}

function Test-SuiteCovered([string]$Name, [string[]]$Covered, [string[]]$CoveredPrefixes) {
    if ($Covered -contains $Name) { return $true }
    foreach ($prefix in $CoveredPrefixes) { if ($Name.StartsWith($prefix)) { return $true } }
    return $false
}

# The CTest tests test.ps1 does not run by name: CTest runs them.
function Get-SuiteUncoveredTests($Registered, [string[]]$Covered, [string[]]$CoveredPrefixes) {
    return @($Registered | Where-Object { -not (Test-SuiteCovered $_.Name $Covered $CoveredPrefixes) } |
        ForEach-Object { $_.Name })
}

# The *_tests executables neither run by name nor run by a CTest test: built, never run.
function Get-SuiteUnrunPrograms([string[]]$Programs, $Registered, [string[]]$Covered, [string[]]$CoveredPrefixes) {
    $registeredPrograms = @($Registered | ForEach-Object { $_.Program })
    return @($Programs | Where-Object {
        -not (Test-SuiteCovered $_ $Covered $CoveredPrefixes) -and ($registeredPrograms -notcontains $_)
    })
}

# The regular expression CTest's -R takes for exactly these tests.
function Get-SuiteTestRegex([string[]]$Names) {
    return '^(' + (($Names | ForEach-Object { [regex]::Escape($_) }) -join '|') + ')$'
}
