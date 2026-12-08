param([int]$GamePid = 48268, [int]$Item = 3, [int[]]$Frames = @(0, 300, 60, 200, 0, 270))
# Regression (2026-12-08): scrubbing a glided walk with a stride on him left the actor where he was.
# For each playhead: the plan's place (actor where) against the soldier's (actor list), after 1.5 s.
$tool = 'F:\Development\Projects\BF6-Director\build\tool\bf6d.exe'
function Cmd([string[]]$words) { (& $tool cmd --pid $GamePid @words 2>&1 | Out-String) | ConvertFrom-Json }
$before = (Cmd @('film', 'state')).playhead
$bad = 0
foreach ($f in $Frames) {
  $null = Cmd @('film', 'playhead', "$f")
  Start-Sleep -Milliseconds 1500
  $w = Cmd @('actor', 'where', "$Item")
  $a = @((Cmd @('actor', 'list')).actors) | Where-Object { $_.item -eq $Item } | Select-Object -First 1
  $off = [Math]::Sqrt([Math]::Pow($a.x - $w.x, 2) + [Math]::Pow($a.z - $w.z, 2))
  $ok = $off -lt 0.15
  if (-not $ok) { $bad++ }
  '{0,4}  plan ({1:F2}, {2:F2})  soldier ({3:F2}, {4:F2})  off {5:F3} m  {6}' -f $f, $w.x, $w.z, $a.x, $a.z, $off, $(if ($ok) { 'ok' } else { 'FAR' })
}
$null = Cmd @('film', 'playhead', "$before")
if ($bad) { "FAILED: $bad of $($Frames.Count)"; exit 1 } else { 'PASSED' }
