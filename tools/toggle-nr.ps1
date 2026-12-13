# Toggles DLSS 5 (bridge + neural rendering) on/off in AMS2 while the game runs.
# The bridge re-reads dlss5-bridge.cfg about once a second: stage=0 = off, stage=3 = on.
param([ValidateSet('toggle', 'on', 'off')] [string]$Mode = 'toggle')
$cfg = 'C:\Program Files (x86)\Steam\steamapps\common\Automobilista 2\dlss5-bridge.cfg'
$text = [IO.File]::ReadAllText($cfg)
$on = $text -match '(?m)^stage=3\s*$'
$want = switch ($Mode) { 'on' { $true } 'off' { $false } default { -not $on } }
$new = [regex]::Replace($text, '(?m)^stage=\d+', $(if ($want) { 'stage=3' } else { 'stage=0' }))
[IO.File]::WriteAllText($cfg, $new)
"DLSS 5 bridge is now " + $(if ($want) { 'ON (stage=3)' } else { 'OFF (stage=0)' })
