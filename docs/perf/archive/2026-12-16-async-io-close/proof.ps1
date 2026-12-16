# opt2: the close ctest on the old files.cpp (expected to fail), on the fix (expected to pass), then the fast suite.
$ErrorActionPreference = 'Stop'
. F:\Crackdown\tools\machine-lock.ps1
$repo = 'F:\Any360\any360-aio-close'
$out = 'F:\Crackdown\scratch\opt2\aio-close-proof'
New-Item -ItemType Directory -Force $out | Out-Null
$nasm = 'F:\Crackdown\tools\nasm\nasm-2.16.03\nasm.exe'
$env:PATH = "$(Split-Path $nasm);$env:PATH"
$testArgs = @('-Nasm', $nasm, '-ReferenceSdk', 'F:/Crackdown/crackdown-xbox360-recompiled/tools/rexglue/win-amd64', '-Gpus', 'NVIDIA')
$build = Join-Path $repo 'out\sys'
$src = Join-Path $repo 'layer\sys\src\files.cpp'
$fixed = [IO.File]::ReadAllBytes($src)

function Invoke-Proof([string]$label) {
  $exe = (Get-ChildItem $build -Recurse -Filter sys_async_io_tests.exe | Select-Object -First 1).FullName
  $log = Join-Path $out "$label.txt"
  Invoke-Unlocked -Name "opt2 aio close proof $label" -ScriptBlock {
    for ($i = 1; $i -le 3; $i++) {
      "--- run $i" | Add-Content $log
      & $exe *>> $log
      "exit $LASTEXITCODE" | Add-Content $log
    }
  }
  "${label}: " + ((Select-String $log -Pattern 'failing checks|^exit' | ForEach-Object Line) -join ' | ')
}

cmd /c "git -C $repo show HEAD~1:layer/sys/src/files.cpp > $src"
if ($LASTEXITCODE) { throw 'git show failed' }
try {
  Invoke-SuiteBuild -Repo $repo -TestArgs $testArgs -Name 'opt2 aio close proof build (old files.cpp)' *> (Join-Path $out 'build-old.txt')
  Invoke-Proof 'old'
} finally {
  [IO.File]::WriteAllBytes($src, $fixed)
}
"worktree after restore: " + ((git -C $repo status --short) -join ' ')
& F:\Crackdown\bench-runs\opt2\suite.ps1 -Root $repo -Log F:\Crackdown\scratch\opt2\suite-aio-close.log -Name 'opt2 fast suite async-io close fix' -Gpus 'NVIDIA'
"suite exit $LASTEXITCODE"
Invoke-Proof 'fix'
