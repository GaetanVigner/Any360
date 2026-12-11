$ErrorActionPreference = 'Stop'
$root = 'F:\Any360\any360-gpufn-writeback'
$exp = 'C:\Users\Gaetan\AppData\Local\Temp\claude\s\722390857496\scratchpad\exp'
$cxx = 'F:\VisualStudio\VC\Tools\Llvm\x64\bin\clang++.exe'
$common = @('-O2', '-D_DLL', '-D_MT', '-Xclang', '--dependent-lib=msvcrt', '-DNDEBUG', '-std=gnu++23', '-DNOMINMAX', '-DWIN32_LEAN_AND_MEAN', '-DFMT_HEADER_ONLY',
  "-I$root/layer/gfx/include", "-I$root/layer/gfx/third_party/vulkan-headers/include", "-I$root/layer/sys/include",
  "-I$root/layer/xdk/include", '-isystem', "$root/layer/gfx/third_party/fmt/include")
. F:\Crackdown\tools\machine-lock.ps1
Invoke-Unlocked -ScriptBlock {
  & $cxx @common -c "$root\layer\gfx\src\vulkan\write_back.cpp" -o "$exp\wb_branch.obj"; if ($LASTEXITCODE) { exit 1 }
  & $cxx @common '-Dvk=vkmain' -c "$exp\..\wb_main.cpp" -o "$exp\wb_main.obj"; if ($LASTEXITCODE) { exit 1 }
  & $cxx @common -c "$exp\wbab2.cpp" -o "$exp\wbab2.obj"; if ($LASTEXITCODE) { exit 1 }
  & $cxx "$exp\wbab2.obj" "$exp\wb_branch.obj" "$exp\wb_main.obj" -o "$exp\wbab2.exe"; if ($LASTEXITCODE) { exit 1 }
}
