# The live workflow in one command. Run `bf6 help` (bf6.cmd at the repository root).
#
#   bf6 build | test                    build; build and run the offline gate
#   bf6 up [-WaitMinutes n|-IgnoreLock] take the machine, start the campaign, inject the plugin
#   bf6 start | attach                  start the campaign, attach the plugin: as administrator,
#                                       without a prompt, once `bf6 elevated install` is done
#   bf6 elevated install|remove|state   the two scheduled tasks behind that (scripts/elevated.ps1)
#   bf6 reload                          rebuild the plugin and swap it into the running game
#   bf6 cmd <command...>                one plugin command (ping, info, r, w, find, ...)
#   bf6 live <args...>                  tools/live/bf6live.py (settings, get, set, dump, raw)
#   bf6 shot [file.png]                 screenshot of the game window
#   bf6 key|click|type|focus ...        synthetic input to the game window
#   bf6 status | log                    state of game, plugin and machine lock; tail the log
#   bf6 down                            eject, close the game, release the machine
#
# The game folder, the xHook checkout and the shared machine lock come from local.json.
# Nothing is ever written into the game folder: the plugin is loaded from build\live.

param(
  [Parameter(Position = 0)][string]$Verb = 'help',
  [int]$WaitMinutes = 0,
  [switch]$IgnoreLock,
  [switch]$NoBuild,
  [Parameter(ValueFromRemainingArguments = $true)]$Rest
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
. (Join-Path $PSScriptRoot 'common.ps1')

$dll = Join-Path $root 'build\plugin\bf6director.dll'
$liveDir = Join-Path $root 'build\live'
$elevated = Join-Path $PSScriptRoot 'elevated.ps1'
$lockLabel = 'bf6 live'
if (-not $Rest) { $Rest = @() }

function Tool {
  $out = & (Get-Bf6Tool) @args
  $script:ToolExit = $LASTEXITCODE
  $out
}
function ToolJson {
  $out = Tool @args
  try { ($out | Select-Object -Last 1) | ConvertFrom-Json } catch { $null }
}

# --- shared machine lock -------------------------------------------------------------------
# Other projects on this machine start games too. Whoever holds the lock file owns the
# screen, the input and most of the RAM; everyone else waits.

function Get-LockPath { Get-Bf6Setting 'machineLock' 'BF6D_MACHINE_LOCK' }
function Get-LockText {
  $path = Get-LockPath
  if ($path -and (Test-Path $path)) { return ((Get-Content -Raw $path) + '').Trim() }
  return $null
}
function Test-LockIsOurs { $text = Get-LockText; return ($text -and $text.StartsWith($lockLabel)) }
function Get-BusyReason {
  $text = Get-LockText
  if ($text -and -not $text.StartsWith($lockLabel)) { return "machine lock held by: $text" }
  $names = @(Get-Bf6Setting 'machineBusyProcesses' $null @())
  if ($names.Count) {
    $busy = Get-Process -Name $names -ErrorAction SilentlyContinue | Select-Object -First 1
    if ($busy) { return "$($busy.Name) is running (pid $($busy.Id))" }
  }
  return $null
}
function Lock-Machine([int]$waitMinutes) {
  $path = Get-LockPath
  $deadline = (Get-Date).AddMinutes($waitMinutes)
  while ($true) {
    $reason = Get-BusyReason
    if ($reason -and $IgnoreLock) {
      # Run alongside whoever has the machine. Their lock is theirs: it is neither
      # overwritten now nor removed by `down`.
      Write-Host "Machine is busy ($reason); continuing because of -IgnoreLock."
      return
    }
    if (-not $reason) {
      if (-not $path -or (Test-LockIsOurs)) { return }
      try {
        # CreateNew fails if someone else took the lock since the check above.
        $stream = [IO.File]::Open($path, [IO.FileMode]::CreateNew, [IO.FileAccess]::Write)
        $bytes = [Text.Encoding]::ASCII.GetBytes("$lockLabel $(Get-Date -Format s)")
        $stream.Write($bytes, 0, $bytes.Length)
        $stream.Dispose()
        return
      } catch [IO.IOException] { $reason = 'machine lock was just taken' }
    }
    if ((Get-Date) -ge $deadline) { throw "Machine is busy: $reason. Try again later or pass -WaitMinutes." }
    Start-Sleep -Seconds 15
  }
}
function Unlock-Machine {
  $path = Get-LockPath
  if ($path -and (Test-LockIsOurs)) { Remove-Item -Force $path }
}

# --- verbs ---------------------------------------------------------------------------------

function Invoke-Build([string]$target) {
  & powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $PSScriptRoot 'build.ps1') -Target $target @Rest
  if ($LASTEXITCODE -ne 0) { throw "build failed" }
}

function Get-GameExe {
  $gameDir = Get-Bf6Setting 'gameDir' 'BF6_GAME_DIR'
  if (-not $gameDir) { throw "Set gameDir in local.json (see local.example.json)." }
  $exe = Join-Path $gameDir 'SP\bf6.exe'
  if (-not (Test-Path $exe)) { throw "Campaign executable not found: $exe" }
  return $exe
}

function Invoke-Up {
  if (-not (Test-Path $dll)) { throw "Plugin is not built. Run: bf6 build" }
  $exe = Get-GameExe
  $status = ToolJson status
  if ($status -and $status.running) {
    if (-not (Test-LockIsOurs)) { Lock-Machine $WaitMinutes }
    Write-Host "Game already running (pid $($status.pid))."
  } else {
    Lock-Machine $WaitMinutes
    try {
      # --as-invoker: the game must run at the same integrity level as these tools, so a
      # "Run as administrator" compatibility flag on the executable is declined per launch.
      Write-Host 'Starting the campaign and waiting for its window...'
      $launch = ToolJson launch --exe $exe --as-invoker --wait-window 240
      if (-not $launch -or -not $launch.ok) {
        # Keep the whole reply: exit code, lifetime and child processes explain an early exit.
        Write-Host ("launch reply: " + ($launch | ConvertTo-Json -Compress))
        throw "launch failed: $($launch.error)"
      }
      # The campaign's first process hands over to a second one; the pid below is the survivor.
      foreach ($note in @($launch.handovers)) { Write-Host "  $note" }
      Write-Host "Window after $([int]($launch.waited_ms / 1000)) s: '$($launch.title)' $($launch.width)x$($launch.height) (pid $($launch.pid))"
    } catch {
      Tool close --kill --timeout 5 | Out-Null
      Unlock-Machine
      throw
    }
  }
  $status = ToolJson status
  if (-not $status.loaded) {
    $inject = ToolJson inject --dll $dll
    if (-not $inject -or -not $inject.ok) { throw "inject failed: $($inject.error)  (game left running; 'bf6 down' closes it)" }
    Write-Host "Plugin loaded: build $($inject.build)"
  }
  Tool status
}

function Invoke-Down {
  $status = ToolJson status
  if ($status -and $status.running) {
    if ($status.loaded) { Tool eject | Out-Null }
    Tool close --kill --timeout 25
  } else {
    Write-Host 'Game is not running.'
  }
  Unlock-Machine
}

function Invoke-Shot {
  $out = if ($Rest.Count -and -not "$($Rest[0])".StartsWith('--')) { $Rest[0]; $Rest = @($Rest | Select-Object -Skip 1) } else {
    $dir = Join-Path $liveDir 'shots'
    New-Item -ItemType Directory -Force -Path $dir | Out-Null
    Join-Path $dir ("{0}.png" -f (Get-Date -Format 'yyyyMMdd-HHmmss-fff'))
  }
  $extra = @($Rest)
  if (-not ($extra -contains '--max-width')) { $extra += @('--max-width', '1600') }
  Tool shot --out $out @extra
}

switch ($Verb) {
  'build'  { Invoke-Build 'all' }
  'test'   { Invoke-Build 'all' }
  'up'     { Invoke-Up }
  'down'   { Invoke-Down }
  'reload' {
    if (-not $NoBuild) {
      & powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $PSScriptRoot 'build.ps1') -Target plugin -NoTests
      if ($LASTEXITCODE -ne 0) { throw "build failed" }
    }
    Tool reload --dll $dll @Rest
  }
  'inject' { Tool inject --dll $dll @Rest }
  'status' {
    Tool status @Rest
    $text = Get-LockText
    Write-Host ("machine lock: " + $(if ($text) { $text } else { '(free)' }))
    $reason = Get-BusyReason
    if ($reason) { Write-Host "busy: $reason" }
  }
  'log'    { $log = Join-Path $liveDir 'bf6director.log'; if (Test-Path $log) { Get-Content $log -Tail 40 } else { Write-Host 'No log yet.' } }
  'shot'   { Invoke-Shot }
  'live'   { & py -3.12 (Join-Path $root 'tools\live\bf6live.py') @Rest; $script:ToolExit = $LASTEXITCODE }
  'unlock' { Unlock-Machine; Write-Host ("machine lock: " + $(if (Get-LockText) { Get-LockText } else { '(free)' })) }
  'start'  { & $elevated -Start; $script:ToolExit = $LASTEXITCODE }
  'attach' { & $elevated -Attach; $script:ToolExit = $LASTEXITCODE }
  'elevated' {
    $what = if ($Rest.Count) { "$($Rest[0])" } else { 'state' }
    switch ($what) {
      'install' { & $elevated -Install }
      'remove'  { & $elevated -Remove }
      'state'   { & $elevated -State }
      default   { throw "bf6 elevated install|remove|state" }
    }
    $script:ToolExit = $LASTEXITCODE
  }
  'help'   { Get-Content $PSCommandPath -TotalCount 17 | ForEach-Object { $_ -replace '^# ?', '' } }
  default  { Tool $Verb @Rest }   # eject, cmd, key, click, type, focus, wait-window, close
}
if ($script:ToolExit) { exit $script:ToolExit }
