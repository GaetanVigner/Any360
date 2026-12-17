# opt2: the current-thread reference ctest on the old objects.cpp (expected to fail), on the fix (expected to pass), then the fast suite.
$ErrorActionPreference = 'Stop'
. F:\Crackdown\tools\machine-lock.ps1
$repo = 'F:\Any360\any360-curthread'
$out = 'F:\Crackdown\scratch\opt2\curthread-proof'
New-Item -ItemType Directory -Force $out | Out-Null
$nasm = 'F:\Crackdown\tools\nasm\nasm-2.16.03\nasm.exe'
$env:PATH = "$(Split-Path $nasm);$env:PATH"
$testArgs = @('-Nasm', $nasm, '-ReferenceSdk', 'F:/Crackdown/crackdown-xbox360-recompiled/tools/rexglue/win-amd64', '-Gpus', 'NVIDIA')
$build = Join-Path $repo 'out\sys'
$files = 'objects.cpp'
$fixed = @{}
foreach ($f in $files) { $fixed[$f] = [IO.File]::ReadAllBytes((Join-Path $repo "layer\sys\src\$f")) }

function Invoke-Proof([string]$label) {
  $exe = (Get-ChildItem $build -Recurse -Filter sys_object_tests.exe | Select-Object -First 1).FullName
  $log = Join-Path $out "$label.txt"
  Invoke-Unlocked -Name "opt2 current-thread reference proof $label" -ScriptBlock {
    for ($i = 1; $i -le 3; $i++) {
      "--- run $i" | Add-Content $log
      & $exe *>> $log
      "exit $LASTEXITCODE" | Add-Content $log
    }
  }
  "${label}: " + ((Select-String $log -Pattern 'failing checks|^exit' | ForEach-Object Line) -join ' | ')
}

foreach ($f in $files) {
  cmd /c "git -C $repo show HEAD~1:layer/sys/src/$f > $repo\layer\sys\src\$f"
  if ($LASTEXITCODE) { throw 'git show failed' }
}
try {
  Invoke-SuiteBuild -Repo $repo -TestArgs $testArgs -Name 'opt2 current-thread reference proof build (old objects.cpp)' *> (Join-Path $out 'build-old.txt')
  Invoke-Proof 'old'
} finally {
  foreach ($f in $files) { [IO.File]::WriteAllBytes((Join-Path $repo "layer\sys\src\$f"), $fixed[$f]) }
}
"worktree after restore: " + ((git -C $repo status --short) -join ' ')
& F:\Crackdown\bench-runs\opt2\suite.ps1 -Root $repo -Log F:\Crackdown\scratch\opt2\suite-curthread.log -Name 'opt2 fast suite current-thread reference fix (bug fix)' -Gpus 'NVIDIA' -Urgent
"suite exit $LASTEXITCODE"
Invoke-Proof 'fix'
