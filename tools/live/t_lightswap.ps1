# Lights over a swap (2026-12-09): a lamp the film holds off goes back to the level before the film
# is kept for the next plugin, so the next one takes the level's own state, holds the lamp off
# again, and gives it back lit when its film lets go. Swaps the plugin -Times times, each time a new
# copy of build\plugin\bf6director.dll. Removes its light at the end. The lamp is keyed off at frame
# 0: the film comes over with its playhead at 0, and a light keyed there is held by the next plugin
# the moment it opens the film, which is when the level's state could be misread. Usage:
# tools\live\t_lightswap.ps1 -Pid_ <pid> [-Times 3] [-Tag ls]
param([Parameter(Mandatory)][int]$Pid_, [int]$Times = 3, [string]$Tag = 'ls')
$root = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path
$b = Join-Path $root "build\tool\bf6d.exe"
function Cmd([string]$c) { $o = & $b cmd --pid $Pid_ @($c -split ' ') 2>&1 | Out-String -Width 8000; return $o.Trim() }
function J([string]$c) { return (Cmd $c) | ConvertFrom-Json }
$script:fails = 0
function Check([string]$name, [bool]$ok, [string]$detail = '') {
  $line = $(if ($ok) { 'PASS ' } else { 'FAIL ' }) + $name
  if ($detail) { $line += "  [$detail]" }
  $line
  if (-not $ok) { $script:fails++ }
}
function Until([scriptblock]$test, [double]$seconds) {
  $began = Get-Date
  while (((Get-Date) - $began).TotalSeconds -lt $seconds) {
    if (& $test) { return ((Get-Date) - $began).TotalSeconds }
    Start-Sleep -Milliseconds 20
  }
  return -1
}

$lamp = (J "light list 15 40").lights | Where-Object { $_.kind -eq 'lamp' -and $_.on } | Select-Object -First 1
if (-not $lamp) { 'no lamp that is on within 15 m of the camera'; exit 1 }
$item = (J "film light add $($lamp.entity)").item
$null = J "film light key $item off 0"
$took = Until { -not (J "light read $($lamp.entity)").on } 1
Check "the film holds lamp $($lamp.entity) off" ($took -ge 0) "$took s"

for ($i = 1; $i -le $Times; $i++) {
  $dll = Join-Path $root "build\live\bf6director-$Pid_-$Tag$i.dll"
  Copy-Item (Join-Path $root 'build\plugin\bf6director.dll') $dll -Force
  $null = Cmd "load $dll"
  Start-Sleep -Milliseconds 1500
  $null = Cmd "unload"
  # The new plugin opens the carried film and holds the lamp off again.
  $took = Until {
    $l = (J "film light list").lights | Where-Object { $_.item -eq $item }
    $l -and $l.held -and -not $l.on -and -not (J "light read $($lamp.entity)").on
  } 10
  $own = ((J "film light list").lights | Where-Object { $_.item -eq $item }).own
  Check "swap $i : the film came over and holds the lamp off, the level's state on" ($took -ge 0 -and $own) "$took s, own $own"
  # Its film lets go (the light left to the level): the lamp is given back as the level had it, lit.
  $null = J "film light use $item off"
  $took = Until { (J "light read $($lamp.entity)").on } 2
  Check "swap $i : let go, the lamp is lit again" ($took -ge 0) "$took s"
  $null = J "film light use $item on"
  $null = Until { -not (J "light read $($lamp.entity)").on } 1
}

$null = J "film light remove $item"
$took = Until { (J "light read $($lamp.entity)").on } 2
Check "the end: the light removed, the lamp lit" ($took -ge 0) "$took s"
$null = J "film playhead 0"
if ($script:fails) { "$($script:fails) FAILED"; exit 1 } else { 'ALL PASS' }
