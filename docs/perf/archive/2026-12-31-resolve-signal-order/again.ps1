$m = 'F:\Crackdown\scratch\fn-handler\libs\lotC\measure.ps1'
$on = 'Crackdown_captures_city', 'Crackdown_captures_interior', 'FarCry3_captures_fc3-0.1.1025_fc3_ingame_0.1.1025',
    'FarCry3_captures_fc3-0.1.1450_trails', 'Split-Second_captures_ss_mainmenu_0.1.761_natives_off', 'Split-Second_captures_ss_race', 'TDU_captures_drive'
foreach ($gpu in 'NVIDIA', 'Radeon') {
    & $m -Phase on -Gpu $gpu -Repeat 5 -Runs 8 -Only $on
    & $m -Phase off -Gpu $gpu -Repeat 5 -Runs 8 -Only 'FarCry3_captures_fc3-0.1.1450_trails', 'Crackdown_captures_interior'
    "done $gpu"
}
& $m -Phase packets -Runs 8
"ALLDONE"
