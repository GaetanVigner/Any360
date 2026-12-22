# One pass of the yield-pacing A/B under both lanes (-Check: a first launch with a screenshot on the walk).
param([long]$Mask, [string]$Device = '', [string]$Pass, [switch]$Check, [int]$Shift = 0, [string]$Lot = '')
. F:\Crackdown\tools\machine-lock.ps1
$abDir = 'F:\Crackdown\scratch\functions-handler\yield-ab'
$runsFile = "$abDir\runs-$Pass.txt"
$checkFile = "$abDir\check-$Pass.txt"
$lock = if ($Lot) { @{ Lot = $Lot } } else { @{ Lane = 'AB' } }
Invoke-WithMachineLock @lock -Name "functions-handler yield A/B $Pass" -ScriptBlock {
  if ($Check) { & "$abDir\yield-ab.ps1" -Mask $Mask -Device $Device -Seconds 270 -ShotAt 250 -Out $checkFile }
  & "$abDir\yield-ab.ps1" -Mask $Mask -Device $Device -Runs 5 -Shift $Shift -Out $runsFile
}.GetNewClosure()
