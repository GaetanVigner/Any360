param([string]$Out = 'F:\Crackdown\scratch\hw-avx2-fma\micro-wb2', [int]$Runs = 3)
$ErrorActionPreference = 'Stop'
. F:\Crackdown\tools\machine-lock.ps1
Assert-FreshBuild 'F:\Any360\any360-avx2-base\out\sys'
Assert-FreshBuild 'F:\Any360\any360-avx2-wb\out\sys'
New-Item -ItemType Directory -Force $Out | Out-Null
Invoke-WithMachineLock -Lane A -Cores 0x0F00 -Name 'natives-avx2 write-back micro' -ScriptBlock {
  for ($i = 0; $i -lt $Runs; ++$i) {
    foreach ($t in @(@('F:\Any360\any360-avx2-base\out\sys\gfx\gfx_write_back_tests.exe', 'before'), @('F:\Any360\any360-avx2-wb\out\sys\gfx\gfx_write_back_tests.exe', 'after'))) {
      $p = Start-Process -FilePath $t[0] -ArgumentList '--bench' -NoNewWindow -PassThru -RedirectStandardOutput "$Out\$($t[1])-$i.txt"
      $p.ProcessorAffinity = [IntPtr]0x0F00
      $p.WaitForExit()
    }
  }
}
