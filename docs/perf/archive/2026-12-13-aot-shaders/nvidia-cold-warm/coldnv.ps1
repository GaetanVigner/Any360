# NVIDIA cold/warm first-run split on a private driver cache (no user cache touched): per capture, an empty cache
# folder (cold run), then the same folder again (warm run). The folder's size after each run shows the driver used it.
$Aot = 'F:\Any360\any360-aot'
$out = "$Aot\out\coldnv"
New-Item -ItemType Directory -Force $out | Out-Null
. F:\Crackdown\tools\machine-lock.ps1
$env:ANY360_NASM_DIR = 'F:\Crackdown\tools\nasm\nasm-2.16.03'
Invoke-Build -BuildDir "$Aot\out\bench" -Target gfx_replay -Name 'any360-aot gfx_replay'
$caps = 'F:\Crackdown\captures\city.a360cap', 'F:\Crackdown\captures\interior.a360cap', 'F:\COD BO\captures\ref_spawn3.a360cap',
  'F:\Split-Second\captures\ss_race.a360cap', 'F:\TDU\captures\drive.a360cap', 'F:\The simpsons\captures\homer.a360cap'
Invoke-WithMachineLock -Lane A -Cores 0x0F00 -Name 'any360-aot NVIDIA cold/warm, private driver cache' -ScriptBlock {
  Assert-FreshBuild "$Aot\out\bench" -Target gfx_replay
  foreach ($c in $caps) {
    $n = [IO.Path]::GetFileNameWithoutExtension($c)
    $cache = "$out\cache-$n"
    if (Test-Path $cache) { Remove-Item -Recurse -Force $cache }   # our own folder from an earlier attempt
    New-Item -ItemType Directory -Force $cache | Out-Null
    $env:__GL_SHADER_DISK_CACHE = '1'
    $env:__GL_SHADER_DISK_CACHE_PATH = $cache
    $env:__GL_SHADER_DISK_CACHE_SKIP_CLEANUP = '1'
    foreach ($pass in 'cold', 'warm') {
      cmd /c "`"$Aot\out\bench\gfx\gfx_replay.exe`" `"$c`" --gpu NVIDIA > `"$out\$n-$pass.log`" 2>&1"
      $bytes = (Get-ChildItem -Recurse -File $cache -ErrorAction SilentlyContinue | Measure-Object Length -Sum).Sum
      "$n $pass exit $LASTEXITCODE, cache folder $([int]$bytes) bytes"
    }
  }
}
Get-ChildItem "$out\*.log" | ForEach-Object { "$($_.BaseName): " + ((Select-String -Path $_ -Pattern 'first-run costs' | Select-Object -First 1).Line -replace '.*first-run costs: ', '') }
