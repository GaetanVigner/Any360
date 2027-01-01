<#
  The suite's coverage of the build's tests (test.ps1). Every test CTest knows and every *_tests executable the build
  makes runs in the suite: the ones test.ps1 runs by name, and the rest through CTest.
  The suite's parts (test.ps1 -Part): each registered test is in the Cpu or the Gpu part by its class, the CTest label
  set where it is registered (cmake/any360_test_class.cmake), and every part's report is held against that list.
#>

# Why the suite leaves a registered test out, or nothing: the end-to-end parts run when layer/cpu or the translator changes
# (docs/CPU.md, label e2e_full; an entry that is e2e_landing too stays), a disabled test lacks a title's files here.
function Get-SuiteLeftOut([string[]]$Labels, [bool]$Disabled) {
    if ($Disabled) { return 'disabled: files missing on this machine' }
    if ($Labels -contains 'e2e_full' -and $Labels -notcontains 'e2e_landing') { return 'e2e_full: run apart' }
}

# The CTest tests of a build directory: name and the file name of the program they run; the ones left out are printed.
function Get-SuiteRegisteredTests([string]$Ctest, [string]$BuildDir) {
    $json = (& $Ctest --test-dir $BuildDir --show-only=json-v1) -join "`n"
    if ($LASTEXITCODE) { throw "ctest --show-only failed ($LASTEXITCODE)" }
    $list = @()
    $left = @{}
    foreach ($test in @(($json | ConvertFrom-Json).tests)) {
        $program = if ($test.command) { [IO.Path]::GetFileNameWithoutExtension([string]$test.command[0]) } else { '' }
        $labels = @($test.properties | Where-Object { $_.name -eq 'LABELS' } | ForEach-Object { $_.value })
        $disabled = [bool]@($test.properties | Where-Object { $_.name -eq 'DISABLED' -and $_.value }).Count
        $why = Get-SuiteLeftOut $labels $disabled
        if ($why) { $left[$why] = @($left[$why] | Where-Object { $_ }) + [string]$test.name; continue }
        # The program and the ones a script is given (cmake -DEXE=<program>).
        $files = @($test.command | Where-Object { $_ -match '^(?:-D\w+=)?(.+\.exe)$' } | ForEach-Object { $_ -replace '^-D\w+=', '' })
        $list += [pscustomobject]@{ Name = [string]$test.name; Program = $program; Labels = $labels; Files = $files }
    }
    foreach ($why in $left.Keys) { "left out ($why): $($left[$why].Count) tests, $($left[$why] -join ', ')" | Out-Host }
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

# The programs of $Directory among the tests' that name a graphics loader (Vulkan, Direct3D, OpenGL), by full path.
function Get-SuiteGraphicsPrograms($Registered, [string]$Directory) {
    $root = (Resolve-Path $Directory).Path.TrimEnd('\') + '\'
    $latin = [Text.Encoding]::GetEncoding(28591)
    $loaders = @('vulkan-1.dll', 'd3d9.dll', 'd3d11.dll', 'd3d12.dll', 'dxgi.dll', 'opengl32.dll')
    $loaders += @($loaders | ForEach-Object { $latin.GetString([Text.Encoding]::Unicode.GetBytes($_)) })
    $found = @()
    foreach ($file in @($Registered | ForEach-Object { $_.Files } | ForEach-Object { [IO.Path]::GetFullPath($_) } | Sort-Object -Unique)) {
        if (-not $file.StartsWith($root, [StringComparison]::OrdinalIgnoreCase) -or -not (Test-Path -LiteralPath $file)) { continue }
        $text = $latin.GetString([IO.File]::ReadAllBytes($file))
        foreach ($loader in $loaders) {
            if ($text.IndexOf($loader, [StringComparison]::OrdinalIgnoreCase) -ge 0) { $found += $file; break }
        }
    }
    return $found
}

# A test's class: 'gpu' or 'cpu' as labelled, 'cpu' without a label, 'none' without a label when its program names a
# graphics loader, 'both' with the two labels.
function Get-SuiteTestClass($Test, [string[]]$GraphicsPrograms) {
    $labels = @($Test.Labels | Where-Object { $_ -in @('gpu', 'cpu') } | Sort-Object -Unique)
    if ($labels.Count -eq 2) { return 'both' }
    if ($labels.Count -eq 1) { return $labels[0] }
    foreach ($file in $Test.Files) { if ($GraphicsPrograms -contains [IO.Path]::GetFullPath($file)) { return 'none' } }
    return 'cpu'
}

# The names of a part's tests ('Cpu', 'Gpu'), as CTest registers them.
function Get-SuitePartTests($Registered, [string]$Part, [string[]]$GraphicsPrograms) {
    return @($Registered | Where-Object { (Get-SuiteTestClass $_ $GraphicsPrograms) -eq $Part } | ForEach-Object { $_.Name })
}

# What keeps the parts (name -> their tests) from being the whole suite: a registered test in no part or in two, a name
# in a part that is not registered, a test with no class or two, a *_tests executable no registered test runs.
function Get-SuitePartProblems($Registered, [hashtable]$Parts, [string[]]$Programs, [string[]]$GraphicsPrograms) {
    $problems = @()
    $names = @($Registered | ForEach-Object { $_.Name })
    foreach ($test in $Registered) {
        $class = Get-SuiteTestClass $test $GraphicsPrograms
        if ($class -eq 'none') { $problems += "$($test.Name): its program names a graphics loader and it has no gpu or cpu label" }
        if ($class -eq 'both') { $problems += "$($test.Name): labelled gpu and cpu" }
        $in = @($Parts.Keys | Where-Object { $Parts[$_] -contains $test.Name } | Sort-Object)
        if (-not $in.Count) { $problems += "$($test.Name): in no part" }
        if ($in.Count -gt 1) { $problems += "$($test.Name): in $($in -join ' and ')" }
    }
    foreach ($part in ($Parts.Keys | Sort-Object)) {
        foreach ($name in $Parts[$part]) { if ($names -notcontains $name) { $problems += "${name}: in $part, not registered" } }
    }
    $run = @($Registered | ForEach-Object { $_.Files } | ForEach-Object { [IO.Path]::GetFileNameWithoutExtension($_) })
    foreach ($program in $Programs) { if ($run -notcontains $program) { $problems += "${program}: built, run by no registered test" } }
    return $problems
}

# The tests of $Expected that are not among $Ran.
function Get-SuiteNotRun([string[]]$Expected, [string[]]$Ran) {
    return @($Expected | Where-Object { $Ran -notcontains $_ })
}

# CTest's JUnit report: the tests that ran and passed, the ones that ran and skipped themselves (SKIP_RETURN_CODE,
# SKIP_REGULAR_EXPRESSION), and the others with their state (failed, no executable, disabled).
function Read-SuiteJUnit([string]$Path) {
    $passed = @(); $skipped = @(); $other = @()
    foreach ($case in @(([xml][IO.File]::ReadAllText($Path)).testsuite.testcase)) {
        if ($case.status -eq 'run') { $passed += [string]$case.name }
        elseif ($case.status -eq 'notrun' -and "$($case.skipped.message)" -like 'SKIP_*') { $skipped += [string]$case.name }
        else { $other += "$($case.name) ($(if ($case.skipped) { $case.skipped.message } else { $case.status }))" }
    }
    return [pscustomobject]@{ Passed = $passed; Skipped = $skipped; Other = $other }
}

# What keeps the reports of the parts (test.ps1 -Report: build, cpu, one a graphics card) from being one whole suite
# that passed on $Commit: a part missing, not passed or of another commit, a registered test no report has.
function Get-SuiteReportProblems([hashtable]$Reports, [string[]]$Needed, [string]$Commit) {
    $problems = @()
    $ran = @()
    foreach ($part in $Needed) {
        $report = $Reports[$part]
        if (-not $report) { $problems += "${part}: no result"; continue }
        if ($report.result -ne 'passed') { $problems += "${part}: $($report.result)" }
        if ($report.commit -ne $Commit) { $problems += "${part}: ran on $($report.commit), not $Commit" }
        $ran += @($report.ran) + @($report.skipped)
    }
    $build = $Reports['Build']
    if ($build) {
        if (-not @($build.registered).Count) { $problems += 'Build: no registered test' }
        foreach ($name in (Get-SuiteNotRun @($build.registered) $ran)) { $problems += "${name}: run by no part" }
    }
    return $problems
}

# The regular expression CTest's -R takes for exactly these tests.
function Get-SuiteTestRegex([string[]]$Names) {
    return '^(' + (($Names | ForEach-Object { [regex]::Escape($_) }) -join '|') + ')$'
}
