param([ValidateSet('A','B')][string]$Lane = 'B', [int]$Runs = 5, [string]$Out, [string[]]$Caps = @('race','city','fc3'), [string[]]$Vars = @('instr','pro4'))
. F:\Crackdown\tools\machine-lock.ps1
$d = 'F:\Crackdown\scratch\gpu-opt-datapath'
$all = @{ race = 'F:\Split-Second\captures\ss_race.a360cap'; city = 'F:\Crackdown\captures\city.a360cap'; fc3 = 'D:\FarCry3\captures\fc3-0.1.968\fc3_ingame_0.1.968.a360cap' }
$gpu = @{ A = 'NVIDIA'; B = 'Radeon' }[$Lane]
New-Item -ItemType Directory -Force $Out | Out-Null
Invoke-WithMachineLock -Name "gpu-opt-datapath replay $Lane" -Lane $Lane {
  foreach ($c in $Caps) { for ($i = 0; $i -lt $Runs; $i++) {
    $vs = if ($i % 2) { [array]::Reverse(($x = $Vars.Clone())); $x } else { $Vars }
    foreach ($v in $vs) { & "$d\$v\gfx_replay.exe" $all[$c] --gpu $gpu --scale 2 --bench --repeat 3 > "$Out\$c-$Lane-$v-$i.txt" 2>&1; "$c $v $i exit $LASTEXITCODE" }
  } }
}

