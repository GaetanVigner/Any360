param([string]$Cap,[string]$Tag)
. F:\Crackdown\tools\machine-lock.ps1
$d='F:\Crackdown\scratch\fn-handler\arena\replay'; New-Item -ItemType Directory -Force $d | Out-Null
$q=@(Get-ChildItem F:\Crackdown\any360-machine-radeon.queue -File -ErrorAction SilentlyContinue)
if ($q.Count -or (Test-Path F:\Crackdown\any360-machine-radeon.lock)) { "lane B busy or queued: $($q.Name -join ' ')"; exit 3 }
$free=[math]::Round((Get-CimInstance Win32_OperatingSystem).FreePhysicalMemory/1MB,1); "free RAM $free GB"; if ($free -lt 6) { 'not enough RAM'; exit 4 }
Invoke-WithMachineLock -Lot R -Name 'fn-arena replay counts' -ScriptBlock {
  foreach ($n in 1,3) {
    $t=Get-Date
    cmd.exe /c "start `"`" /b /wait /affinity F000 F:\Any360\any360-fn-land2\out\sys\gfx\gfx_replay.exe `"$Cap`" --bench --async --repeat $n --scale 2 --gpu Radeon > `"$d\$Tag-rep$n.txt`" 2>&1"
    "$Tag rep$n exit $LASTEXITCODE $([int]((Get-Date)-$t).TotalSeconds) s"
  }
}
