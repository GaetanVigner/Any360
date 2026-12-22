# Alternating bench runs on one lane: -Variants name=exe,... -Scenes ... -Lane A|B -Runs N -Seconds S -Out dir
param([string]$Variants, [string]$Scenes = 'city,stream,exports,exports-stream,gpu', [ValidateSet('A','B')][string]$Lane = 'A',
      [int]$Runs = 5, [int]$Seconds = 25, [string]$Out, [string]$Extra = '')
. F:\Crackdown\tools\machine-lock.ps1
New-Item -ItemType Directory -Force $Out | Out-Null
$names = [System.Collections.Generic.List[string]]::new(); $exes = [System.Collections.Generic.List[string]]::new()
foreach ($v in $Variants -split ',') { $p = $v -split '=', 2; $names.Add($p[0]); $exes.Add($p[1]) }
$gpu = @{ A = 'NVIDIA'; B = 'Radeon' }[$Lane]; $mask = @{ A = '0xFF'; B = '0x5000' }[$Lane]
# Approximate FPS at --scale 2 (2026-12-10/11 inventory) to size runs by time.
$fps = @{ A = @{ city = 700; stream = 640; exports = 166; 'exports-stream' = 244; gpu = 435 };
          B = @{ city = 170; stream = 170; exports = 85; 'exports-stream' = 100; gpu = 120 } }[$Lane]
Invoke-WithMachineLock -Name "gpu-opt-datapath bench $Lane" -Lane $Lane {
  foreach ($scene in $Scenes -split ',') { for ($r = 0; $r -lt $Runs; $r++) {
    $n = $names.Count
    $frames = [int]($(if ($fps.ContainsKey($scene)) { $fps[$scene] } else { 200 }) * $Seconds)
    for ($j = 0; $j -lt $n; $j++) {
      $i = if ($r % 2) { $n - 1 - $j } else { $j }
      $tag = "$($names[$i])-$scene-$Lane-$r"
      $a = @('--scene', $scene, '--scale', '2', '--frames', "$frames", '--gpu', $gpu, "--any360_cpu_affinity=$mask", '--json', "$Out\$tag.json")
      if ($Extra) { $a += ($Extra -split ' ') }
      & $exes[$i] @a *> "$Out\$tag.txt"
      "$tag exit $LASTEXITCODE"
    } } }
}
