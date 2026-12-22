param([string]$V)
. F:\Crackdown\tools\machine-lock.ps1
Invoke-Unlocked -Name "cpu-perf ME $V build" -ScriptBlock {
  powershell -NoProfile -ExecutionPolicy Bypass -File "F:\Crackdown\scratch\cpu-perf\$V\build.ps1" -Sdk F:\Any360\rexglue-sdk\win-amd64 -Any360 F:\Any360\any360-cpuperf
  "build exit $LASTEXITCODE"
}
