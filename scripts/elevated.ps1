# Starting the campaign and attaching the plugin without an administrator prompt each time.
#
# The campaign executable is flagged to run as administrator, and a start without those rights
# stops on its logo. Attaching the plugin to an elevated game needs the same rights. Two
# scheduled tasks, registered once (one prompt), do both on request, as the person who
# registered them and with their full rights:
#
#   BF6 Director - Start campaign   this script with -Task start: starts <gameDir>\SP\bf6.exe
#                                   (gameDir from local.json); reply in build\live\start.json
#   BF6 Director - Attach           this script with -Task attach: bf6d inject --dll
#                                   build\plugin\bf6director.dll; reply in build\live\attach.json
#
# A task runs this script in a console host that has no window (conhost --headless), so nothing
# flashes on the screen, and at normal priority (a task's default, below normal, would pass on to
# the game). What a task does is written here, not in the task, so changing it needs no new
# registration and no prompt. The headless host does not pass on an exit code: the reply file is
# the result.
#
# Each task lets that account read and run it, so running one needs no prompt, and the game can
# be restarted and attached while nobody is at the screen. The cost: any program running as that
# person can do the same, that is start the game as administrator and load whatever is at
# build\plugin\bf6director.dll into it, and whatever this script says runs as administrator.
# (While the plugin is loaded, its pipe already takes commands from any such program.) -Remove
# takes the tasks away again, with one prompt. Nothing is written into the game folder.
#
#   scripts/elevated.ps1 -Install | -Remove   asks for administrator rights itself (one prompt)
#   scripts/elevated.ps1 -State               which tasks are registered, and what they run
#   scripts/elevated.ps1 -Start               start the campaign through its task
#   scripts/elevated.ps1 -Attach              attach the plugin through its task, print the reply

param([switch]$Install, [switch]$Remove, [switch]$State, [switch]$Start, [switch]$Attach,
      [string]$Task, [string]$ResultFile)

$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'common.ps1')
$root = $script:Bf6Root
$self = $PSCommandPath
$folder = '\'
$names = @{ start = 'BF6 Director - Start campaign'; attach = 'BF6 Director - Attach' }
$liveDir = Join-Path $root 'build\live'
$replies = @{ start = (Join-Path $liveDir 'start.json'); attach = (Join-Path $liveDir 'attach.json') }
$service = New-Object -ComObject Schedule.Service
$service.Connect()

function Test-Elevated {
  $principal = New-Object Security.Principal.WindowsPrincipal([Security.Principal.WindowsIdentity]::GetCurrent())
  $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
}

# The registered task, or $null. Through COM: for a session without elevation Get-ScheduledTask
# leaves the actions, the rights and the state empty.
function Get-Bf6Task([string]$name) {
  try { $service.GetFolder($folder).GetTask($name) } catch { $null }
}

# Runs this script elevated with one switch, waits for it and prints what it wrote.
function Invoke-Elevated([string]$switch) {
  New-Item -ItemType Directory -Force -Path $liveDir | Out-Null
  $result = Join-Path $liveDir "elevated-$($switch.TrimStart('-').ToLower()).txt"
  Remove-Item $result -ErrorAction SilentlyContinue
  $arguments = @('-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', "`"$self`"", $switch, '-ResultFile', "`"$result`"")
  try {
    $p = Start-Process -FilePath powershell.exe -ArgumentList $arguments -Verb RunAs -WindowStyle Hidden -Wait -PassThru
  } catch {
    throw "The administrator prompt was declined; nothing changed."
  }
  if (-not (Test-Path $result)) { throw "The elevated step left no result (exit $($p.ExitCode))." }
  Get-Content $result
  if ((Select-String -Path $result -Pattern '^failed:' -Quiet) -or ($null -ne $p.ExitCode -and $p.ExitCode -ne 0)) {
    throw "The elevated step failed."
  }
}

function Write-Result([string]$text) {
  if ($ResultFile) { Add-Content -Path $ResultFile -Value $text } else { Write-Host $text }
}

# What a task runs: this script, in a console host that has no window.
function New-Bf6TaskAction([string]$which) {
  $conhost = Join-Path $env:SystemRoot 'System32\conhost.exe'
  $powershell = Join-Path $env:SystemRoot 'System32\WindowsPowerShell\v1.0\powershell.exe'
  $arguments = "--headless `"$powershell`" -NoProfile -NonInteractive -ExecutionPolicy Bypass -File `"$self`" -Task $which"
  New-ScheduledTaskAction -Execute $conhost -Argument $arguments -WorkingDirectory $root
}

function Register-Bf6Tasks {
  # The person at the desktop, with their full rights, in their own session (the game needs the
  # desktop; a task of this kind only runs while they are signed in).
  $user = [Security.Principal.WindowsIdentity]::GetCurrent().Name
  $principal = New-ScheduledTaskPrincipal -UserId $user -LogonType Interactive -RunLevel Highest
  # Both runs end within seconds; the game the start task starts is not the task's process and
  # outlives it. Priority 4 is normal (the default, 7, is below normal and the game would inherit it).
  $settings = New-ScheduledTaskSettingsSet -AllowStartIfOnBatteries -DontStopIfGoingOnBatteries `
    -ExecutionTimeLimit (New-TimeSpan -Minutes 2) -MultipleInstances IgnoreNew -Priority 4
  $sid = [Security.Principal.WindowsIdentity]::GetCurrent().User.Value
  foreach ($which in 'start', 'attach') {
    Register-ScheduledTask -TaskPath $folder -TaskName $names[$which] -Action (New-Bf6TaskAction $which) `
      -Principal $principal -Settings $settings -Description "BF6 Director: scripts\elevated.ps1 -Task $which" -Force | Out-Null
    # Read and run for the account itself (administrators and the system keep full control), so
    # the task can be started from a session without elevation.
    $service.GetFolder($folder).GetTask($names[$which]).SetSecurityDescriptor("D:(A;;FA;;;BA)(A;;FA;;;SY)(A;;FRFX;;;$sid)", 0)
    Write-Result "registered: $folder$($names[$which]) -> $self -Task $which"
  }
}

function Unregister-Bf6Tasks {
  $removed = 0
  foreach ($which in 'start', 'attach') {
    if (Get-Bf6Task $names[$which]) {
      Unregister-ScheduledTask -TaskPath $folder -TaskName $names[$which] -Confirm:$false
      Write-Result "removed: $folder$($names[$which])"
      $removed++
    }
  }
  if (-not $removed) { Write-Result 'nothing was registered' }
}

# Inside a task (with the person's full rights): do the work, always leave a reply.
function Invoke-Bf6Task([string]$which) {
  New-Item -ItemType Directory -Force -Path $liveDir | Out-Null
  $reply = $replies[$which]
  try {
    if ($which -eq 'attach') {
      $tool = Get-Bf6Tool
      $dll = Join-Path $root 'build\plugin\bf6director.dll'
      # Anything on stderr comes back as an error record in PowerShell 5.1: keep it as text.
      $ErrorActionPreference = 'Continue'
      $lines = & $tool inject --dll $dll 2>&1 | ForEach-Object { "$_" }
      $code = $LASTEXITCODE
      Set-Content -Path $reply -Encoding ascii -Value ($lines -join "`r`n")
      return $code
    }
    $gameDir = Get-Bf6Setting 'gameDir' 'BF6_GAME_DIR'
    if (-not $gameDir) { throw 'Set gameDir in local.json (see local.example.json).' }
    $exe = Join-Path $gameDir 'SP\bf6.exe'
    if (-not (Test-Path $exe)) { throw "Campaign executable not found: $exe" }
    $game = Start-Process -FilePath $exe -WorkingDirectory (Split-Path $exe) -PassThru
    Set-Content -Path $reply -Encoding ascii -Value (@{ ok = $true; pid = $game.Id } | ConvertTo-Json -Compress)
    return 0
  } catch {
    Set-Content -Path $reply -Encoding ascii -Value (@{ ok = $false; error = "$($_.Exception.Message)" } | ConvertTo-Json -Compress)
    return 1
  }
}

# From a session without elevation: run a task, wait until it is done, return its reply.
function Invoke-Bf6TaskFromHere([string]$which, [int]$waitSeconds) {
  $name = $names[$which]
  if (-not (Get-Bf6Task $name)) { throw "Not set up: run 'bf6 elevated install' once (one administrator prompt)." }
  $reply = $replies[$which]
  Remove-Item $reply -ErrorAction SilentlyContinue
  $since = (Get-Date).AddSeconds(-2)
  Start-ScheduledTask -TaskPath $folder -TaskName $name
  $deadline = (Get-Date).AddSeconds($waitSeconds)
  do {
    Start-Sleep -Milliseconds 250
    $fresh = (Test-Path $reply) -and ((Get-Item $reply).LastWriteTime -ge $since)
    $running = (Get-Bf6Task $name).State -eq 4   # TASK_STATE_RUNNING
  } while ((-not $fresh -or $running) -and (Get-Date) -lt $deadline)
  if (-not $fresh) {
    $registered = Get-Bf6Task $name
    throw "No reply from '$folder$name' within $waitSeconds s (last run $($registered.LastRunTime), result $($registered.LastTaskResult))."
  }
  $text = (Get-Content -Raw $reply).Trim()
  $last = $text -split "`r?`n" | Where-Object { $_.Trim() } | Select-Object -Last 1
  $json = try { $last | ConvertFrom-Json } catch { $null }
  [pscustomobject]@{ Text = $text; Ok = [bool]($json -and $json.ok) }
}

if ($Task) {
  if (-not $replies.ContainsKey($Task)) { throw 'scripts/elevated.ps1 -Task start|attach' }
  exit (Invoke-Bf6Task $Task.ToLower())
}

if ($Install -or $Remove) {
  if (-not (Test-Elevated)) { Invoke-Elevated $(if ($Install) { '-Install' } else { '-Remove' }); exit 0 }
  try {
    if ($Install) { Register-Bf6Tasks } else { Unregister-Bf6Tasks }
    exit 0
  } catch {
    Write-Result "failed: $($_.Exception.Message)"
    exit 1
  }
}

if ($State) {
  foreach ($which in 'start', 'attach') {
    # Not $task or $state: PowerShell names ignore case, and those are the -Task and -State parameters.
    $registered = Get-Bf6Task $names[$which]
    if (-not $registered) { Write-Host "$folder$($names[$which]): not registered"; continue }
    $definition = $registered.Definition
    $action = $definition.Actions.Item(1)
    $rights = if ($definition.Principal.RunLevel -eq 1) { 'administrator' } else { 'limited' }
    $status = @{ 0 = 'unknown'; 1 = 'disabled'; 2 = 'queued'; 3 = 'ready'; 4 = 'running' }[[int]$registered.State]
    Write-Host ("{0}{1}: {2} {3}" -f $folder, $names[$which], $action.Path, $action.Arguments)
    Write-Host ("  rights {0}, priority {1}, {2}, last run {3}, result {4}" -f $rights, $definition.Settings.Priority, $status, $registered.LastRunTime, $registered.LastTaskResult)
  }
  exit 0
}

if ($Start) {
  $r = Invoke-Bf6TaskFromHere 'start' 30
  Write-Host $r.Text
  if ($r.Ok) { Write-Host "Started. The campaign's first process hands over to a second one; 'bf6 status' finds it." }
  exit ([int](-not $r.Ok))
}

if ($Attach) {
  $r = Invoke-Bf6TaskFromHere 'attach' 90
  Write-Host $r.Text
  exit ([int](-not $r.Ok))
}

Get-Content $self -TotalCount 29 | ForEach-Object { $_ -replace '^# ?', '' }
