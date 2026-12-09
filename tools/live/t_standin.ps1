# An actor's take from his body: the person's soldier and the actor's, before, during and after
# `record start for <item>`. Leaves a take on his track: undo it after. Usage:
# tools\live\t_standin.ps1 -Pid_ <pid> -Item <actor item> [-Hold <seconds>]
param([Parameter(Mandatory)][int]$Pid_, [Parameter(Mandatory)][int]$Item, [double]$Hold = 2.0)
$b = Join-Path $PSScriptRoot "..\..\build\tool\bf6d.exe"
function Cmd([string]$c) { $o = & $b cmd --pid $Pid_ @($c -split ' ') 2>&1 | Out-String -Width 4000; return $o.Trim() }
function Places([string]$tag) {
  $j = (Cmd "actor soldiers") | ConvertFrom-Json
  $own = $j.soldiers | Where-Object { $_.player } | Select-Object -First 1
  $act = $j.soldiers | Where-Object { $_.actor -eq $Item } | Select-Object -First 1
  "{0,-10} own ({1:F3}, {2:F3}, {3:F3}) visible={4}   actor {5} ({6:F3}, {7:F3}, {8:F3}) visible={9}" -f $tag, $own.x, $own.y, $own.z, $own.visible, $act.id, $act.x, $act.y, $act.z, $act.visible
}
Places "before"
"start: " + (Cmd "record start for $Item")
foreach ($i in 1..4) { Start-Sleep -Milliseconds ([int]($Hold * 250)); Places ("rec+" + ($i * $Hold / 4)) }
"stop: " + (Cmd "record stop")
foreach ($i in 1..4) { Start-Sleep -Milliseconds 500; Places ("after+" + ($i * 0.5)) }
(Cmd "actor list")
