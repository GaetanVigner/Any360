$ErrorActionPreference = 'Stop'
$here = $PSScriptRoot
$llvm = 'F:\VisualStudio\VC\Tools\Llvm\x64\bin'
$z = 'F:\Crackdown\crackdown-bundler\out\bundler\_deps\crackdown_zstd-src\lib'
$root = 'F:\Any360\any360-stack-top'
$build = "$root\out\bench-p"
$obj = "$here\obj"
New-Item -ItemType Directory -Force $obj | Out-Null
$l = 'C:\Users\Gaetan\AppData\Local\Temp\claude\4b3779b33b6aeead\f8c9c5ca-f78f-4fc7-aaf7-9da93c7ac7b0\scratchpad\lz4-download\src\lz4-1.10.0\lib'
$sources = @(Get-ChildItem "$z\common\*.c", "$z\compress\*.c", "$z\decompress\*.c") + @(Get-Item "$l\lz4.c", "$l\lz4hc.c")
foreach ($c in $sources) {
  $o = Join-Path $obj ($c.Directory.Name + '_' + $c.BaseName + '.o')
  if (-not (Test-Path $o)) {
    & "$llvm\clang.exe" -c -O3 -DZSTD_DISABLE_ASM -DZSTD_MULTITHREAD=0 -I $z -I $l -o $o $c.FullName
    if ($LASTEXITCODE) { throw "zstd $($c.Name)" }
  }
}
& "$llvm\clang++.exe" -std=c++23 -O2 -DNDEBUG -D_DLL -D_MT -Xclang --dependent-lib=msvcrt `
  -I "$root\layer\sys\include" -I "$root\layer\sys\tests" -I $z -I $l `
  "$here\bench_codecs.cpp" (Get-ChildItem "$obj\*.o" | ForEach-Object FullName) `
  "$build\any360_sys.lib" "$build\any360_alloc_meter.lib" -lcabinet -fuse-ld=lld-link -o "$here\bench_codecs.exe"
if ($LASTEXITCODE) { throw 'link' }
'built'
