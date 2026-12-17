# opt2: the deferred-write order test on the old renderer (expected to fail), on the fix (expected to pass), then the
# fast suite on both GPUs. The old renderer gets only the released-batch count the test reads.
$ErrorActionPreference = 'Stop'
. F:\Crackdown\tools\machine-lock.ps1
$repo = 'F:\Any360\any360-ordered'
$out = 'F:\Crackdown\scratch\opt2\ordered-proof3'
New-Item -ItemType Directory -Force $out | Out-Null
$nasm = 'F:\Crackdown\tools\nasm\nasm-2.16.03\nasm.exe'
$env:PATH = "$(Split-Path $nasm);$env:PATH"
$testArgs = @('-Nasm', $nasm, '-ReferenceSdk', 'F:/Crackdown/crackdown-xbox360-recompiled/tools/rexglue/win-amd64', '-Gpus', 'NVIDIA')
$build = Join-Path $repo 'out\sys'
$files = 'src\vulkan\renderer.cpp', 'include\any360\gfx\vulkan\renderer.h'
$enc = New-Object Text.UTF8Encoding $false
$fixed = @{}
foreach ($f in $files) { $fixed[$f] = [IO.File]::ReadAllBytes((Join-Path $repo "layer\gfx\$f")) }

function Invoke-Proof([string]$label) {
  $exe = (Get-ChildItem $build -Recurse -Filter gfx_render_tests.exe | Select-Object -First 1).FullName
  $log = Join-Path $out "$label.txt"
  Invoke-Unlocked -Name "opt2 deferred-write order proof $label" -ScriptBlock {
    for ($i = 1; $i -le 3; $i++) {
      "--- run $i" | Add-Content $log
      cmd /c "`"$exe`" >> `"$log`" 2>&1"
      "exit $LASTEXITCODE" | Add-Content $log
    }
  }
  "${label}: " + ((Select-String $log -Pattern 'deferred writes in order|failing checks|^exit' | ForEach-Object Line) -join ' | ')
}

function Read-Crlf([string]$path) { [IO.File]::ReadAllText($path).Replace("`r`n", "`n").Replace("`n", "`r`n") }

try {
  foreach ($f in $files) {
    $g = $f.Replace('\', '/')
    cmd /c "git -C $repo show HEAD~1:layer/gfx/$g > $repo\layer\gfx\$f"
    if ($LASTEXITCODE) { throw 'git show failed' }
  }
  $oh = Join-Path $repo 'layer\gfx\include\any360\gfx\vulkan\renderer.h'
  $ht = Read-Crlf $oh
  $ha = '  uint32_t idle_waits = 0;           // waits for every batch in flight (WaitIdle)'
  if (-not $ht.Contains($ha)) { throw 'old header anchor' }
  [IO.File]::WriteAllText($oh, $ht.Replace($ha, $ha + "`r`n  uint32_t batches_released = 0;"), $enc)
  $oc = Join-Path $repo 'layer\gfx\src\vulkan\renderer.cpp'
  $ct = Read-Crlf $oc
  $ca = "    b.released = true;`r`n"
  if (([regex]::Matches($ct, [regex]::Escape($ca))).Count -ne 1) { throw 'old renderer anchor' }
  $count = "    std::atomic_ref<uint32_t>(stats_.batches_released).fetch_add(1, std::memory_order_relaxed);`r`n"
  [IO.File]::WriteAllText($oc, $ct.Replace($ca, $ca + $count), $enc)
  Invoke-SuiteBuild -Repo $repo -TestArgs $testArgs -Name 'opt2 deferred-write order proof build (old renderer)' *> (Join-Path $out 'build-old.txt')
  Invoke-Proof 'old'
} finally {
  foreach ($f in $files) { [IO.File]::WriteAllBytes((Join-Path $repo "layer\gfx\$f"), $fixed[$f]) }
}
"worktree after restore: " + ((git -C $repo status --short) -join ' ')
& F:\Crackdown\bench-runs\opt2\suite.ps1 -Root $repo -Log F:\Crackdown\scratch\opt2\suite-ordered.log -Name 'opt2 fast suite deferred-write order fix (bug fix)' -Gpus 'NVIDIA,Radeon' -Urgent
"suite exit $LASTEXITCODE"
Invoke-Proof 'fix'
