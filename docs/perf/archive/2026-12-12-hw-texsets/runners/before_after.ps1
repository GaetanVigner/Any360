param([string]$Tag = 'before')
$ErrorActionPreference = 'Stop'
$S = 'F:\Crackdown\scratch\hw-bindless-bda'
$Root = 'F:\Any360\any360-texsets'
$BuildDir = "$Root\out\sys"
& "$S\build_texsets.ps1"
. F:\Crackdown\tools\machine-lock.ps1
Assert-FreshBuild $BuildDir
$ab = "$Root\out\ab-$Tag"
New-Item -ItemType Directory -Force $ab | Out-Null
Copy-Item "$BuildDir\bench\*.exe" $ab -Force
Get-ChildItem "$BuildDir\bench" -Filter *.dll -ErrorAction SilentlyContinue | Copy-Item -Destination $ab -Force
"$(git -C $Root rev-parse --short HEAD) $(Get-Date -Format o)" | Set-Content "$ab\built-from.txt"
$exe = "$BuildDir\gfx\gfx_replay.exe"
$caps = @('F:\Crackdown\captures\city.a360cap', 'F:\COD BO\captures\ref_lamp.a360cap', 'F:\TDU\captures\drive.a360cap',
          'F:\The simpsons\captures\street.a360cap', 'F:\Split-Second\captures\ss_race.a360cap')
foreach ($lane in 'A', 'B') {
    $gpu = if ($lane -eq 'A') { 'NVIDIA' } else { 'Radeon' }
    $cores = if ($lane -eq 'A') { 0x0F00 } else { 0x5000 }
    $Out = "$S\replays_$Tag`_$lane.txt"
    Invoke-WithMachineLock -Lane $lane -Cores $cores -Name "hw-texsets replays $Tag" -ScriptBlock {
        $p = [Diagnostics.Process]::GetCurrentProcess(); $p.ProcessorAffinity = [IntPtr]$cores
        '' | Out-File $Out -Encoding utf8
        foreach ($c in $caps) {
            "== $c" | Out-File $Out -Append -Encoding utf8
            & $exe $c --gpu $gpu --threads 2 --repeat 3 2>&1 | ForEach-Object { "$_" } | Select-String -Pattern 'texture sets|us a draw|draws,|recording threads|compared|differ' | ForEach-Object { "$_" } | Out-File $Out -Append -Encoding utf8
        }
    }
}
"DONE $Tag"
