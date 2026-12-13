# Radeon cold/warm first-run split. No cache-path variable is known for AMD's Windows Vulkan driver, so the user's
# %LOCALAPPDATA%\AMD\VkCache is renamed aside for the run (nothing deleted), each capture's own run cache renamed
# aside after its warm pass, and the original put back in `finally`, then checked. The run is trusted only if cold
# creation is many times the warm one (the app may only see a private copy of %LOCALAPPDATA%).
$Aot = 'F:\Any360\any360-aot'
$out = "$Aot\out\coldamd"
New-Item -ItemType Directory -Force $out | Out-Null
. F:\Crackdown\tools\machine-lock.ps1
$env:ANY360_NASM_DIR = 'F:\Crackdown\tools\nasm\nasm-2.16.03'
Invoke-Build -BuildDir "$Aot\out\bench" -Target gfx_replay -Name 'any360-aot gfx_replay'
$caps = 'F:\Crackdown\captures\city.a360cap', 'F:\Crackdown\captures\interior.a360cap', 'F:\COD BO\captures\ref_spawn3.a360cap',
  'F:\Split-Second\captures\ss_race.a360cap', 'F:\TDU\captures\drive.a360cap', 'F:\The simpsons\captures\homer.a360cap'
$vk = Join-Path $env:LOCALAPPDATA 'AMD\VkCache'
$stamp = Get-Date -Format 'yyyyMMdd-HHmmss'
$aside = "$vk.aot-user-$stamp"
Invoke-WithMachineLock -Lane AB -Cores 0x5000 -Name 'any360-aot Radeon cold/warm (VkCache renamed aside)' -ScriptBlock {
  Assert-FreshBuild "$Aot\out\bench" -Target gfx_replay
  $before = (Get-ChildItem -Recurse -File $vk -ErrorAction SilentlyContinue | Measure-Object Length -Sum)
  "user VkCache before: $($before.Count) files, $([int64]$before.Sum) bytes"
  if (Test-Path $vk) { Rename-Item $vk $aside -ErrorAction Stop }
  try {
    foreach ($c in $caps) {
      $n = [IO.Path]::GetFileNameWithoutExtension($c)
      foreach ($pass in 'cold', 'warm') {
        cmd /c "`"$Aot\out\bench\gfx\gfx_replay.exe`" `"$c`" --gpu Radeon > `"$out\$n-$pass.log`" 2>&1"
        $now = (Get-ChildItem -Recurse -File $vk -ErrorAction SilentlyContinue | Measure-Object Length -Sum)
        "$n $pass exit $LASTEXITCODE, VkCache now $($now.Count) files, $([int64]$now.Sum) bytes"
      }
      if (Test-Path $vk) { Rename-Item $vk "$vk.aot-run-$stamp-$n" -ErrorAction Stop }
    }
  } finally {
    if (Test-Path $vk) { Rename-Item $vk "$vk.aot-run-$stamp-rest" }
    if (Test-Path $aside) { Rename-Item $aside $vk }
    $after = (Get-ChildItem -Recurse -File $vk -ErrorAction SilentlyContinue | Measure-Object Length -Sum)
    "user VkCache restored: $($after.Count) files, $([int64]$after.Sum) bytes (before $($before.Count) / $([int64]$before.Sum))"
    if ($after.Count -ne $before.Count -or $after.Sum -ne $before.Sum) { 'RESTORE MISMATCH' }
  }
}
Get-ChildItem "$out\*.log" | ForEach-Object { "$($_.BaseName): " + ((Select-String -Path $_ -Pattern 'first-run costs' | Select-Object -First 1).Line -replace '.*first-run costs: ', '') }
