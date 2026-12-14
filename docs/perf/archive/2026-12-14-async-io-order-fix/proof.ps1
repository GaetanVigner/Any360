# opt2: the async-io fix's ctests first on the old files.cpp (expected to fail), then on the fix (expected to pass).
$ErrorActionPreference = 'Stop'
. F:\Crackdown\tools\machine-lock.ps1
$repo = 'F:\Any360\any360-aio-fix'
$out = 'F:\Crackdown\bench-runs\opt2\aio-fix-proof'
New-Item -ItemType Directory -Force $out | Out-Null
$nasm = 'F:\Crackdown\tools\nasm\nasm-2.16.03\nasm.exe'
$env:PATH = "$(Split-Path $nasm);$env:PATH"
$args1 = @('-Nasm', $nasm, '-ReferenceSdk', 'F:/Crackdown/crackdown-xbox360-recompiled/tools/rexglue/win-amd64', '-Gpus', 'NVIDIA')
$build = Join-Path $repo 'out\sys'
$src = Join-Path $repo 'layer\sys\src\files.cpp'
$fixed = [IO.File]::ReadAllBytes($src)

function Invoke-Proof([string]$label) {
  $exe = Get-ChildItem $build -Recurse -Filter sys_async_io_tests.exe | Select-Object -First 1
  $log = Join-Path $out "$label.txt"
  Invoke-Unlocked -Name "opt2 aio proof $label" -ScriptBlock {
    for ($i = 1; $i -le 5; $i++) {
      "--- run $i" | Add-Content $log
      & $exe.FullName *>> $log
      "exit $LASTEXITCODE" | Add-Content $log
    }
  }
  "${label}: " + ((Select-String $log -Pattern 'failing checks|^exit' | ForEach-Object Line) -join ' | ')
}

cmd /c "git -C $repo show 8f1c4ce7:layer/sys/src/files.cpp > $src"
if ($LASTEXITCODE) { throw 'git show failed' }
try {
  Invoke-SuiteBuild -Repo $repo -TestArgs $args1 -Name 'opt2 aio proof build (old files.cpp)' *> (Join-Path $out 'build-old.txt')
  Invoke-Proof 'old'
} finally {
  [IO.File]::WriteAllBytes($src, $fixed)
}
Invoke-Build -BuildDir $build -Target sys_async_io_tests -Name 'opt2 aio proof build (fix)' *> (Join-Path $out 'build-fix.txt')
Invoke-Proof 'fix'
"worktree clean vs commit: " + ((git -C $repo status --short) -join ' ')
