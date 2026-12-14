# Replays every capture at scale 1 (linear + FSR 1 at 0.2 and 0) and scale 2 (linear down to 1080p), presented into 1920x1080.
. F:\Crackdown\tools\machine-lock.ps1
$exe = 'F:\Any360\wt-fsr-ingame\out\fsr\gfx\gfx_replay.exe'
Invoke-WithMachineLock -Lane A -Cores 0x0F00 -Name 'fsr-ingame replays' -ScriptBlock {
  foreach ($cap in Get-ChildItem F:\Any360\fsr-ingame-work\captures -Filter *.a360cap) {
    foreach ($scale in 1, 2) {
      $dir = "F:\Any360\fsr-ingame-work\replays\$($cap.BaseName)-s$scale"
      New-Item -ItemType Directory -Force $dir | Out-Null
      "== $($cap.Name) scale $scale"
      & $exe $cap.FullName --gpu NVIDIA --scale $scale --swaps $dir --present 1920x1080 --fsr-sharpness 0.2,0 2>&1 |
        Select-String 'swap \d+,|error|cannot|usage' | Select-Object -First 40 | ForEach-Object { $_.Line }
    }
  }
}
