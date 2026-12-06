# The whole live loop, without the game: start a stand-in process, inject the plugin, talk to
# it over the pipe, read and write the stand-in's memory, eject, inject again.
#
# It proves the tooling (bf6d, the plugin's probe layer, the pipe protocol, clean unload). It
# proves nothing about Battlefield 6 itself.
#
# Needs a full build (scripts/build.ps1). Exits non-zero on any failure.

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$bf6d = Join-Path $root 'build\tool\bf6d.exe'
$stub = Join-Path $root 'build\tests\host_stub.exe'
$dll = Join-Path $root 'build\plugin\bf6director.dll'
$log = Join-Path $root 'build\live\bf6director.log'
$scratch = Join-Path $root 'build\tests\live-loop'

$script:checks = 0
$script:failures = 0
function Check([string]$name, $condition) {
  $script:checks++
  if (-not $condition) {
    $script:failures++
    Write-Host "FAIL $name"
  }
}

# Who the plugin's pipe lets in. `me` is true when the account running this test may read
# and write; `others` names every other account with access, apart from the system and the
# administrators group.
function Get-PipeAccess([int]$id) {
  $rights = [IO.Pipes.PipeAccessRights]::ReadData -bor [IO.Pipes.PipeAccessRights]::WriteData -bor
            [IO.Pipes.PipeAccessRights]::ReadPermissions
  $client = New-Object IO.Pipes.NamedPipeClientStream('.', "bf6director-$id", $rights, [IO.Pipes.PipeOptions]::None,
    [Security.Principal.TokenImpersonationLevel]::None, [IO.HandleInheritability]::None)
  try {
    $client.Connect(3000)
    $rules = $client.GetAccessControl().GetAccessRules($true, $false, [Security.Principal.SecurityIdentifier])
    $mine = [Security.Principal.WindowsIdentity]::GetCurrent().User.Value
    $readWrite = [IO.Pipes.PipeAccessRights]::ReadData -bor [IO.Pipes.PipeAccessRights]::WriteData
    $me = $false
    $others = @()
    foreach ($rule in $rules) {
      if ($rule.AccessControlType -ne 'Allow') { continue }
      $sid = $rule.IdentityReference.Value
      if ($sid -eq $mine) {
        if (($rule.PipeAccessRights -band $readWrite) -eq $readWrite) { $me = $true }
      } elseif ($sid -ne 'S-1-5-18' -and $sid -ne 'S-1-5-32-544') {
        $others += $sid
      }
    }
    [pscustomobject]@{ me = $me; others = ($others -join ' ') }
  } catch {
    [pscustomobject]@{ me = $false; others = "error: $_" }
  } finally {
    $client.Dispose()
  }
}

# Runs bf6d and parses the one JSON object it prints. Write the argument separator as '--':
# a bare -- is PowerShell's own end-of-parameters marker and never reaches bf6d.
function Tool {
  $out = & $bf6d @args 2>&1
  $code = $LASTEXITCODE
  $json = $null
  $last = ($out | Select-Object -Last 1)
  if ($last) { try { $json = "$last" | ConvertFrom-Json } catch { $json = $null } }
  [pscustomobject]@{ code = $code; json = $json; raw = ($out -join "`n") }
}

function Start-Stub([bool]$allowForeign) {
  $status = Join-Path $scratch ("stub-{0}.txt" -f ([guid]::NewGuid().ToString('N')))
  $old = $env:BF6D_ALLOW_FOREIGN
  if ($allowForeign) { $env:BF6D_ALLOW_FOREIGN = '1' } else { Remove-Item Env:BF6D_ALLOW_FOREIGN -ErrorAction SilentlyContinue }
  try {
    $proc = Start-Process -FilePath $stub -ArgumentList "`"$status`"" -PassThru -WindowStyle Hidden
  } finally {
    if ($null -ne $old) { $env:BF6D_ALLOW_FOREIGN = $old } else { Remove-Item Env:BF6D_ALLOW_FOREIGN -ErrorAction SilentlyContinue }
  }
  $null = $proc.Handle  # keep the handle so ExitCode stays readable
  $info = Read-StubStatus $status
  if (-not $info.marker) { throw "stub did not publish its status file" }
  [pscustomobject]@{ proc = $proc; id = $proc.Id; marker = $info.marker; value = $info.value
                     thread = $info.thread; tick = $info.tick; add = $info.add; addThread = $info.add_thread
                     object = $info.object; objectTotal = $info.object_total; camera = $info.camera; fov = $info.fov }
}

# The 64-bit number a read of eight bytes returned.
function U64Of($reply) {
  if (-not $reply.json -or -not $reply.json.hex) { return $null }
  [BitConverter]::ToUInt64([byte[]]($reply.json.hex -split '(..)' -ne '' | ForEach-Object { [Convert]::ToByte($_, 16) }), 0)
}

# The stand-in renames its status file into place once it is complete. Returns an empty
# table when the file never appears, so the caller's checks fail instead of the script.
function Read-StubStatus([string]$status) {
  $info = @{}
  $deadline = (Get-Date).AddSeconds(6)
  while (-not (Test-Path -LiteralPath $status)) {
    if ((Get-Date) -gt $deadline) { return $info }
    Start-Sleep -Milliseconds 50
  }
  foreach ($line in Get-Content -LiteralPath $status) { $k, $v = $line -split '=', 2; $info[$k] = $v }
  $info
}

function Stop-Pid($id) {
  if ($id) { Stop-Process -Id $id -Force -ErrorAction SilentlyContinue }
}

# Every value in the compatibility-settings key except the stand-in's own, as one string, so
# a test can prove it left the user's settings for other programs exactly as they were.
function Get-OtherLayers {
  if (-not (Test-Path $layersKey)) { return '' }
  $key = Get-Item $layersKey
  (@($key.Property | Where-Object { $_ -ne $stub } | Sort-Object | ForEach-Object { "$_=$($key.GetValue($_))" })) -join "`n"
}

function Test-Elevated {
  $principal = New-Object Security.Principal.WindowsPrincipal([Security.Principal.WindowsIdentity]::GetCurrent())
  $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
}

function Stop-Stub($s) {
  if ($s -and -not $s.proc.HasExited) { try { $s.proc.Kill() } catch {} }
}

foreach ($f in $bf6d, $stub, $dll) {
  if (-not (Test-Path $f)) { Write-Host "FAIL live_loop_tests: missing $f (run scripts/build.ps1)"; exit 1 }
}
New-Item -ItemType Directory -Force -Path $scratch | Out-Null
Get-ChildItem $scratch -Filter 'stub-*.txt' -ErrorAction SilentlyContinue | Remove-Item -Force -ErrorAction SilentlyContinue

$markerHex = -join ([Text.Encoding]::ASCII.GetBytes('BF6D-STUB-MARKER') | ForEach-Object { $_.ToString('x2') })
$a = $null
$b = $null
$launched = @()
$layerSet = $false
# Per-user compatibility flags: where Windows keeps "Run this program as an administrator".
$layersKey = 'HKCU:\Software\Microsoft\Windows NT\CurrentVersion\AppCompatFlags\Layers'
# A run that was killed before its cleanup can leave the stand-in's own flag behind.
if (Test-Path $layersKey) { Remove-ItemProperty -Path $layersKey -Name $stub -ErrorAction SilentlyContinue }
try {
  # 1. A process that is not the supported build is refused: the plugin unloads itself.
  $a = Start-Stub $false
  $r = Tool inject --pid $a.id --dll $dll
  Check 'refused: inject reports failure' ($r.code -ne 0 -and $r.json -and $r.json.ok -eq $false)
  Check 'refused: error names the unsupported build' ($r.json -and "$($r.json.error)" -match 'unsupported')
  $s = Tool status --pid $a.id
  Check 'refused: plugin is not left loaded' ($s.json -and $s.json.running -eq $true -and $s.json.loaded -eq $false)
  Check 'refused: stand-in keeps running' (-not $a.proc.HasExited)
  Check 'refused: log records the refusal' ((Test-Path $log) -and ((Get-Content $log -Tail 20) -join "`n") -match 'unsupported')
  Stop-Stub $a

  # 2. With the explicit opt-in the probe layer runs in a foreign process.
  $b = Start-Stub $true
  $r = Tool inject --pid $b.id --dll $dll
  Check 'inject succeeds' ($r.code -eq 0 -and $r.json.ok -eq $true)
  Check 'inject loads a copy, not the build output' ($r.json.module -and ($r.json.module -ne $dll) -and (Test-Path $r.json.module))

  $r = Tool inject --pid $b.id --dll $dll
  Check 'second inject is rejected while loaded' ($r.code -ne 0 -and "$($r.json.error)" -match 'already')

  $r = Tool cmd --pid $b.id ping
  Check 'ping answers' ($r.code -eq 0 -and $r.json.ok -eq $true -and $r.json.pid -eq $b.id -and $r.json.protocol -eq 1)

  # The pipe belongs to the account the host runs as. That is what lets these tools, which
  # are not elevated, reach a plugin inside a game that was started as administrator; and it
  # is no reason to let anyone else in.
  $access = Get-PipeAccess $b.id
  Check 'pipe: the account running the host may read and write' ($access.me)
  Check 'pipe: no other account is let in' ($access.others -eq '')
  $r = Tool cmd --pid $b.id ping
  Check 'pipe: answers again after the access check' ($r.code -eq 0 -and $r.json.ok -eq $true)

  # census: pointers into the stand-in's own image, found in its private memory.
  $r = Tool cmd --pid $b.id info
  $base = [Convert]::ToUInt64(("$($r.json.base)" -replace '^0x', ''), 16)
  $size = [Convert]::ToUInt64(("$($r.json.size_of_image)" -replace '^0x', ''), 16)
  $low = '0x{0:X}' -f $base
  $high = '0x{0:X}' -f ($base + $size)
  $r = Tool cmd --pid $b.id census $low $high $low $high 50
  Check 'census walks the process and finishes' ($r.code -eq 0 -and $r.json.ok -eq $true -and $r.json.complete -eq $true -and $r.json.scanned -gt 0)
  Check 'census reports entries, most common first' ($r.json.entries.Count -ge 1 -and
    ($r.json.entries.Count -lt 2 -or $r.json.entries[0][1] -ge $r.json.entries[1][1]))
  Check 'census gives where a counted pointer was found' ($r.json.entries.Count -ge 1 -and "$($r.json.entries[0][2][0])" -match '^0x')
  $r = Tool cmd --pid $b.id census $high $low $low $high
  Check 'census refuses an empty range' ($r.code -ne 0 -and $r.json.ok -eq $false)
  $r = Tool cmd --pid $b.id census 0x1000
  Check 'census without its arguments is an error' ($r.code -ne 0 -and $r.json.ok -eq $false)
  Check 'stand-in survived the census' (-not $b.proc.HasExited)

  $r = Tool cmd --pid $b.id info
  Check 'info names the host executable' ($r.json.ok -eq $true -and $r.json.exe -eq 'host_stub.exe')
  Check 'info reports an unsupported build' ($r.json.supported -eq $false)
  $exeBase = [Convert]::ToUInt64(("$($r.json.base)" -replace '^0x', ''), 16)

  $r = Tool cmd --pid $b.id r $b.marker 16
  Check 'read returns the marker bytes' ($r.json.ok -eq $true -and $r.json.hex -eq $markerHex)

  $rva = [Convert]::ToUInt64(($b.marker -replace '^0x', ''), 16) - $exeBase
  $r = Tool cmd --pid $b.id r ("exe+0x{0:X}" -f $rva) 16
  Check 'module-relative address reads the same bytes' ($r.json.ok -eq $true -and $r.json.hex -eq $markerHex)

  $r = Tool cmd --pid $b.id q $b.marker
  Check 'query describes the page' ($r.json.ok -eq $true -and $r.json.state -eq 'commit' -and $r.json.type -eq 'image')

  # The reads above copied the marker through the plugin's own buffers. A search must still
  # report only the real one, or every search after a read would list the plugin's leftovers.
  $r = Tool cmd --pid $b.id find $markerHex
  Check 'find reports the marker once, not the plugin''s own copies of it' ($r.json.ok -eq $true -and $r.json.count -eq 1 -and $r.json.hits[0] -eq $b.marker)
  $r = Tool cmd --pid $b.id find $markerHex 64 8
  Check 'find honours alignment' ($r.json.ok -eq $true -and $r.json.count -eq 1)
  $r = Tool cmd --pid $b.id find $markerHex 64 4096
  Check 'find skips hits off the alignment' ($r.json.ok -eq $true -and $r.json.count -eq 0)

  $r = Tool cmd --pid $b.id str $b.marker
  Check 'str reads a C string' ($r.json.ok -eq $true -and $r.json.text -eq 'BF6D-STUB-MARKER')

  $r = Tool cmd --pid $b.id mods
  Check 'mods lists the executable and the plugin' ($r.json.ok -eq $true -and
    ($r.json.modules | Where-Object { $_.name -eq 'host_stub.exe' }) -and
    ($r.json.modules | Where-Object { $_.name -like 'bf6director*' }))

  $r = Tool cmd --pid $b.id r 0x10 16
  Check 'unreadable address is an error, not a crash' ($r.code -ne 0 -and $r.json.ok -eq $false)
  $r = Tool cmd --pid $b.id w 0x10 00
  Check 'unwritable address is an error, not a crash' ($r.code -ne 0 -and $r.json.ok -eq $false)
  $r = Tool cmd --pid $b.id zap
  Check 'unknown command is an error' ($r.code -ne 0 -and $r.json.ok -eq $false -and "$($r.json.error)" -match 'unknown')
  $r = Tool cmd --pid $b.id r
  Check 'missing arguments are an error' ($r.code -ne 0 -and $r.json.ok -eq $false)
  Check 'stand-in survived the bad commands' (-not $b.proc.HasExited)

  # A probe is a hook on a point the host passes through by itself (here the stand-in's tick,
  # in the game a per-frame update). It counts the passes and says which thread makes them.
  $r = Tool cmd --pid $b.id probe add $b.tick
  Check 'probe: installs on the stand-in''s tick' ($r.code -eq 0 -and $r.json.ok -eq $true)
  Start-Sleep -Milliseconds 400
  $r = Tool cmd --pid $b.id probe list
  $p = $r.json.probes | Where-Object { $_.address -eq $b.tick }
  Check 'probe: counts the passes' ($r.json.ok -eq $true -and $p -and $p.hits -ge 5)
  Check 'probe: names the thread that passes' ($p -and "$($p.thread)" -eq $b.thread)
  $r = Tool cmd --pid $b.id probe add $b.tick
  Check 'probe: a second one on the same address is refused' ($r.code -ne 0 -and $r.json.ok -eq $false)
  $r = Tool cmd --pid $b.id probe add 0x10
  Check 'probe: an address that is not code is an error, not a crash' ($r.code -ne 0 -and $r.json.ok -eq $false -and -not $b.proc.HasExited)

  # A call is run at a probe, by the host's own thread, and its answer comes back.
  $r = Tool cmd --pid $b.id call $b.tick $b.add 2 40
  Check 'call: runs and returns the value' ($r.code -eq 0 -and $r.json.ok -eq $true -and $r.json.value -eq '0x2A')
  $ranOn = Tool cmd --pid $b.id r $b.addThread 4
  $ranOnId = [BitConverter]::ToUInt32([byte[]]($ranOn.json.hex -split '(..)' -ne '' | ForEach-Object { [Convert]::ToByte($_, 16) }), 0)
  Check 'call: ran on the host''s own thread, not the plugin''s' ("$ranOnId" -eq $b.thread -and "$($r.json.thread)" -eq $b.thread)
  $r = Tool cmd --pid $b.id call $b.add $b.add 1 1
  Check 'call: needs a probe at the named address' ($r.code -ne 0 -and "$($r.json.error)" -match 'probe')
  $r = Tool cmd --pid $b.id call $b.tick 0x10
  Check 'call: a function that faults is reported, the host lives' ($r.code -ne 0 -and "$($r.json.error)" -match 'fault' -and -not $b.proc.HasExited)
  $r = Tool cmd --pid $b.id call $b.tick $b.add 1 2
  Check 'call: works again after a fault' ($r.code -eq 0 -and $r.json.value -eq '0x3')

  $r = Tool cmd --pid $b.id probe remove $b.tick
  Check 'probe: removes' ($r.code -eq 0 -and $r.json.ok -eq $true)
  $r = Tool cmd --pid $b.id probe list
  Check 'probe: none left after removal' ($r.json.ok -eq $true -and @($r.json.probes).Count -eq 0)
  $r = Tool cmd --pid $b.id call $b.tick $b.add 1 2
  Check 'call: refused once its probe is gone' ($r.code -ne 0 -and $r.json.ok -eq $false)
  $before = (Tool cmd --pid $b.id r $b.tick 16).json.hex
  $r = Tool cmd --pid $b.id probe add $b.tick
  $patched = (Tool cmd --pid $b.id r $b.tick 16).json.hex
  Check 'probe: installing changes the code at the address' ($r.json.ok -eq $true -and $patched -ne $before)

  # A table probe watches the functions of one object without touching any code: the object
  # is given a copy of its function table whose entries pass through the plugin. It is the
  # probe to use where no memory near the code is free for a hook, as in the real game.
  $table = (Tool cmd --pid $b.id r $b.object 8).json.hex
  $r = Tool cmd --pid $b.id vprobe add $b.object
  Check 'vprobe: attaches to the stand-in''s object' ($r.code -eq 0 -and $r.json.ok -eq $true -and $r.json.slots -ge 3)
  Check 'vprobe: the object carries another table now' ($table -and (Tool cmd --pid $b.id r $b.object 8).json.hex -ne $table)
  $totalA = U64Of (Tool cmd --pid $b.id r $b.objectTotal 8)
  Start-Sleep -Milliseconds 400
  $totalB = U64Of (Tool cmd --pid $b.id r $b.objectTotal 8)
  $r = Tool cmd --pid $b.id vprobe list
  $o = $r.json.probes | Where-Object { $_.object -eq $b.object }
  $step = $o.passed | Where-Object { $_.slot -eq 1 }
  Check 'vprobe: counts the calls through a slot' ($r.json.ok -eq $true -and $step -and $step.hits -ge 5)
  Check 'vprobe: names the thread that calls' ($step -and "$($step.thread)" -eq $b.thread)
  Check 'vprobe: a slot nobody calls is not listed' ($o -and -not ($o.passed | Where-Object { $_.slot -eq 2 }))
  Check 'vprobe: the host''s calls still get their arguments and results' ($totalB -gt $totalA -and ($totalA % 3) -eq 0 -and ($totalB % 3) -eq 0)
  $r = Tool cmd --pid $b.id vprobe add $b.object
  Check 'vprobe: a second one on the same object is refused' ($r.code -ne 0 -and $r.json.ok -eq $false)
  $r = Tool cmd --pid $b.id vprobe add 0x10
  Check 'vprobe: something that is not an object is an error, not a crash' ($r.code -ne 0 -and $r.json.ok -eq $false -and -not $b.proc.HasExited)

  $r = Tool cmd --pid $b.id vcall $b.object 1 $b.add 40 2
  Check 'vcall: runs at a slot and returns the value' ($r.code -eq 0 -and $r.json.ok -eq $true -and $r.json.value -eq '0x2A')
  Check 'vcall: ran on the host''s own thread' ("$($r.json.thread)" -eq $b.thread)
  $r = Tool cmd --pid $b.id vcall $b.object 2 $b.add 1 1
  Check 'vcall: withdrawn when the slot is never called' ($r.code -ne 0 -and "$($r.json.error)" -match 'did not run')
  $r = Tool cmd --pid $b.id vcall $b.object 1 0x10
  Check 'vcall: a function that faults is reported, the host lives' ($r.code -ne 0 -and "$($r.json.error)" -match 'fault' -and -not $b.proc.HasExited)
  $r = Tool cmd --pid $b.id vcall $b.marker 1 $b.add 1 1
  Check 'vcall: needs a table probe on the object' ($r.code -ne 0 -and "$($r.json.error)" -match 'probe')

  $r = Tool cmd --pid $b.id vprobe remove $b.object
  Check 'vprobe: removes' ($r.code -eq 0 -and $r.json.ok -eq $true)
  Check 'vprobe: the object has its own table back' ((Tool cmd --pid $b.id r $b.object 8).json.hex -eq $table)
  $r = Tool cmd --pid $b.id vprobe list
  Check 'vprobe: none left after removal' ($r.json.ok -eq $true -and @($r.json.probes).Count -eq 0)
  $r = Tool cmd --pid $b.id vcall $b.object 1 $b.add 1 2
  Check 'vcall: refused once its probe is gone' ($r.code -ne 0 -and $r.json.ok -eq $false)
  $totalA = U64Of (Tool cmd --pid $b.id r $b.objectTotal 8)
  Start-Sleep -Milliseconds 200
  $totalB = U64Of (Tool cmd --pid $b.id r $b.objectTotal 8)
  Check 'vprobe: the host goes on calling its object after removal' ($totalB -gt $totalA -and ($totalB % 3) -eq 0)
  $r = Tool cmd --pid $b.id vprobe add $b.object
  Check 'vprobe: attaches again' ($r.code -eq 0 -and $r.json.ok -eq $true)
  # A game that rebuilds an object in place puts the object's own table back. The probe
  # that was on the old object is then stale and must not stand in the way of a new one.
  $r = Tool cmd --pid $b.id w $b.object $table
  $r = Tool cmd --pid $b.id vprobe add $b.object
  Check 'vprobe: attaches to an object that was rebuilt under an old probe' ($r.code -eq 0 -and $r.json.ok -eq $true)
  $r = Tool cmd --pid $b.id vprobe list
  Check 'vprobe: the stale probe is gone from the list' (@($r.json.probes).Count -eq 1)

  # The fly camera steers a transform from the mouse and keyboard, which it takes for
  # itself while it flies. Synthetic input is not sent here (it would reach whatever the
  # person at this machine is doing), so this covers starting, holding still and stopping.
  $r = Tool cmd --pid $b.id fly on $b.camera
  Check 'fly: starts on a transform' ($r.code -eq 0 -and $r.json.ok -eq $true)
  Start-Sleep -Milliseconds 300
  $r = Tool cmd --pid $b.id fly state
  Check 'fly: reports that it is flying, from where the transform was' ($r.json.ok -eq $true -and $r.json.flying -eq $true -and
    [math]::Abs($r.json.x - 1) -lt 0.001 -and [math]::Abs($r.json.y - 2) -lt 0.001 -and [math]::Abs($r.json.z - 3) -lt 0.001)
  Check 'fly: has taken the mouse and keyboard' ($r.json.input -eq $true)
  $r = Tool cmd --pid $b.id fly on $b.camera
  Check 'fly: a second start is refused' ($r.code -ne 0 -and $r.json.ok -eq $false)
  $r = Tool cmd --pid $b.id fly speed 12.5
  Check 'fly: takes a speed' ($r.code -eq 0 -and [math]::Abs((Tool cmd --pid $b.id fly state).json.speed - 12.5) -lt 0.001)
  # With a second address it zooms too: the field of view kept there, in degrees.
  $r = Tool cmd --pid $b.id fly fov 40
  Check 'fly: no zoom without a field of view to change' ($r.code -ne 0 -and $r.json.ok -eq $false)
  $null = Tool cmd --pid $b.id fly off
  $r = Tool cmd --pid $b.id fly on $b.camera 0x10
  Check 'fly: a field of view that cannot be read is an error' ($r.code -ne 0 -and $r.json.ok -eq $false -and
    (Tool cmd --pid $b.id fly state).json.flying -eq $false)
  $r = Tool cmd --pid $b.id fly on $b.camera $b.fov
  Check 'fly: starts on a transform and a field of view' ($r.code -eq 0 -and $r.json.ok -eq $true)
  $r = Tool cmd --pid $b.id fly state
  Check 'fly: reports the field of view and a level camera' ([math]::Abs($r.json.fov - 55) -lt 0.001 -and [math]::Abs($r.json.roll) -lt 0.001)
  $r = Tool cmd --pid $b.id fly fov 40
  Start-Sleep -Milliseconds 150
  Check 'fly: a field of view is written where the host keeps it' ($r.code -eq 0 -and
    (Tool cmd --pid $b.id r $b.fov 4).json.hex -eq '00002042' -and [math]::Abs((Tool cmd --pid $b.id fly state).json.fov - 40) -lt 0.001)
  $r = Tool cmd --pid $b.id fly fov 900
  Start-Sleep -Milliseconds 150
  Check 'fly: the field of view stops at the widest lens' ([math]::Abs((Tool cmd --pid $b.id fly state).json.fov - 150) -lt 0.001)
  $r = Tool cmd --pid $b.id fly off
  Check 'fly: stops' ($r.code -eq 0 -and $r.json.ok -eq $true -and (Tool cmd --pid $b.id fly state).json.flying -eq $false)
  $r = Tool cmd --pid $b.id fly on 0x10
  Check 'fly: a transform that cannot be read is an error, not a crash' ($r.code -ne 0 -and $r.json.ok -eq $false -and -not $b.proc.HasExited)
  $r = Tool cmd --pid $b.id freecam on
  Check 'freecam: refused outside the supported game build' ($r.code -ne 0 -and "$($r.json.error)" -match 'build')
  $r = Tool cmd --pid $b.id fly on $b.camera
  Check 'fly: starts again' ($r.code -eq 0 -and $r.json.ok -eq $true)

  # 3. Eject leaves the process running and the plugin gone; a new inject works (hot reload).
  # A probe and a table probe are still installed and the fly camera is flying at this point:
  # leaving must take them out and give the input back first.
  $r = Tool eject --pid $b.id
  Check 'eject succeeds' ($r.code -eq 0 -and $r.json.ok -eq $true)
  $s = Tool status --pid $b.id
  Check 'after eject: process alive, plugin gone' ($s.json.running -eq $true -and $s.json.loaded -eq $false -and -not $b.proc.HasExited)
  $r = Tool cmd --pid $b.id ping
  Check 'after eject: pipe is closed' ($r.code -ne 0)
  Start-Sleep -Milliseconds 300
  Check 'after eject: the probed code is back and the host still ticks' (-not $b.proc.HasExited)

  $r = Tool reload --pid $b.id --dll $dll
  Check 'reload injects when nothing is loaded' ($r.code -eq 0 -and $r.json.ok -eq $true)
  $first = $r.json.module
  $r = Tool reload --pid $b.id --dll $dll
  Check 'reload swaps a loaded plugin' ($r.code -eq 0 -and $r.json.ok -eq $true -and $r.json.module -ne $first)
  $r0module = $r.json.module
  $r = Tool cmd --pid $b.id ping
  Check 'ping answers after reload' ($r.code -eq 0 -and $r.json.ok -eq $true)
  Check 'the code under the removed probe is what it was' ((Tool cmd --pid $b.id r $b.tick 16).json.hex -eq $before)
  Check 'the object the table probe was on has its own table back' ((Tool cmd --pid $b.id r $b.object 8).json.hex -eq $table)
  $totalA = U64Of (Tool cmd --pid $b.id r $b.objectTotal 8)
  Start-Sleep -Milliseconds 200
  $totalB = U64Of (Tool cmd --pid $b.id r $b.objectTotal 8)
  Check 'the host goes on calling its object after the plugin left' ($totalB -gt $totalA -and ($totalB % 3) -eq 0)

  # A loaded plugin can bring in its own replacement, so swapping needs no access to the
  # process from outside (which, for a game started as administrator, would need a prompt).
  $second = Join-Path (Split-Path -Parent $r0module) ("bf6director-swap-{0}.dll" -f $b.id)
  Copy-Item -LiteralPath $dll -Destination $second -Force
  $r = Tool cmd --pid $b.id load $second
  Check 'load: brings in a second copy from the plugin''s own folder' ($r.code -eq 0 -and $r.json.ok -eq $true)
  $r = Tool cmd --pid $b.id load (Join-Path $env:WINDIR 'System32\version.dll')
  Check 'load: refuses a file from anywhere else' ($r.code -ne 0 -and $r.json.ok -eq $false)
  $r = Tool cmd --pid $b.id unload
  Start-Sleep -Milliseconds 1500
  $r = Tool cmd --pid $b.id mods
  $names = @($r.json.modules | Where-Object { $_.name -like 'bf6director*' } | ForEach-Object { $_.name })
  Check 'load: after the old copy leaves, the new one answers alone' ($r.code -eq 0 -and $names.Count -eq 1 -and $names[0] -eq (Split-Path -Leaf $second))

  # 4. A write lands in the target: the stand-in exits with 42 once its value becomes 0.5f.
  $r = Tool cmd --pid $b.id w $b.value 0000003f
  Check 'write reports four bytes' ($r.json.ok -eq $true -and $r.json.written -eq 4)
  $exited = $b.proc.WaitForExit(5000)
  Check 'write reached the stand-in (exit code 42)' ($exited -and $b.proc.ExitCode -eq 42)

  $s = Tool status --pid $b.id
  Check 'status reports a process that is gone' ($s.json -and $s.json.running -eq $false)

  # 5. Launch: starts a process, passes arguments through, and can decline elevation.
  $spaced = Join-Path $scratch 'stub launch with spaces.txt'
  Remove-Item $spaced -ErrorAction SilentlyContinue
  $timer = [Diagnostics.Stopwatch]::StartNew()
  $r = Tool launch --exe $stub '--' $spaced
  $timer.Stop()
  Check 'launch starts the executable' ($r.code -eq 0 -and $r.json.ok -eq $true -and $r.json.pid -gt 0)
  $launched += $r.json.pid
  # A caller that captures bf6d's output must not be held until the target exits: the target
  # may be a game that runs for an hour.
  Check 'launch returns while the target keeps running' ($timer.Elapsed.TotalSeconds -lt 20 -and
    $r.json.pid -and (Get-Process -Id $r.json.pid -ErrorAction SilentlyContinue))
  $info = Read-StubStatus $spaced
  Check 'launch passes an argument with spaces as one argument' ($info.pid -eq "$($r.json.pid)" -and $info.args -eq '1')
  Check 'launch does not set a compatibility layer by default' ($info.compat -eq '')

  $plain = Join-Path $scratch 'stub-as-invoker.txt'
  Remove-Item $plain -ErrorAction SilentlyContinue
  $r = Tool launch --exe $stub --as-invoker '--' $plain
  $launched += $r.json.pid
  Check 'launch --as-invoker starts with the RunAsInvoker layer' ($r.code -eq 0 -and (Read-StubStatus $plain).compat -eq 'RunAsInvoker')

  $r = Tool launch --exe (Join-Path $scratch 'missing.exe')
  Check 'launch of a missing executable is an error' ($r.code -ne 0 -and $r.json.ok -eq $false)

  # A target that quits before it has a window: say so, with its exit code and lifetime.
  # (Without its status-file argument the stand-in exits at once with code 2.)
  $r = Tool launch --exe $stub --wait-window 5
  Check 'early exit is reported with the exit code' ($r.code -ne 0 -and "$($r.json.error)" -match 'exit code 2' -and "$($r.json.error)" -match 'before showing a window')
  Check 'early exit carries the code and lifetime as fields' ($r.json.exit_code -eq 2 -and $null -ne $r.json.ran_ms)

  # A target that runs but never shows a window: time out, and leave it running.
  $quiet = Join-Path $scratch 'stub-no-window.txt'
  Remove-Item $quiet -ErrorAction SilentlyContinue
  $r = Tool launch --exe $stub --wait-window 1 '--' $quiet
  if ($r.json.pid) { $launched += $r.json.pid }
  Check 'no window in time is reported, with the pid' ($r.code -ne 0 -and "$($r.json.error)" -match 'no window' -and $r.json.pid -gt 0)
  Check 'the windowless target is left running' ($r.json.pid -and (Get-Process -Id $r.json.pid -ErrorAction SilentlyContinue))

  # A target that shows a window: success, with the window's title and size.
  $windowed = Join-Path $scratch 'stub-window.txt'
  Remove-Item $windowed -ErrorAction SilentlyContinue
  $r = Tool launch --exe $stub --wait-window 10 '--' $windowed --window
  if ($r.json.pid) { $launched += $r.json.pid }
  Check 'a window is reported with its title and size' ($r.code -eq 0 -and $r.json.width -ge 320 -and $r.json.title -eq 'bf6d stand-in')

  # A target that hands over to a second process and exits, as the campaign executable does:
  # the second process is the one to wait for, inject into and report.
  $handed = Join-Path $scratch 'stub-handover.txt'
  Remove-Item $handed -ErrorAction SilentlyContinue
  $r = Tool launch --exe $stub --wait-window 10 '--' --relaunch $handed --window
  $info = Read-StubStatus $handed
  if ($info.pid) { $launched += [int]$info.pid }
  Check 'a hand-over to a second process is followed to its window' ($r.code -eq 0 -and $info.pid -and "$($r.json.pid)" -eq $info.pid)
  Check 'the hand-over is reported with the first exit code' ($r.json.launched_pid -gt 0 -and "$($r.json.launched_pid)" -ne $info.pid -and "$($r.json.handovers)" -match '0x1337')

  # ...and when the second process quits too, that exit is the one reported.
  $r = Tool launch --exe $stub --wait-window 10 '--' --relaunch --quit-after 1500
  Check 'an exit after a hand-over reports the last process' ($r.code -ne 0 -and "$($r.json.error)" -match 'exit code 7' -and "$($r.json.handovers)" -match '0x1337')

  # An executable flagged "Run as administrator" cannot be started from an unelevated
  # session without a prompt. That is the state the campaign executable was found in.
  if (Test-Elevated) {
    Write-Host 'SKIP run-as-administrator launch checks: this session is elevated'
  } else {
    # This key holds the user's compatibility settings for every program. Add one value for
    # the stand-in and nothing else: never create the key with -Force, which on an existing
    # registry key replaces it and deletes every value in it.
    if (-not (Test-Path $layersKey)) { New-Item -Path $layersKey | Out-Null }
    $othersBefore = Get-OtherLayers
    New-ItemProperty -Path $layersKey -Name $stub -Value 'RUNASADMIN' -PropertyType String | Out-Null
    $layerSet = $true
    $flagged = Join-Path $scratch 'stub-flagged.txt'
    Remove-Item $flagged -ErrorAction SilentlyContinue
    $r = Tool launch --exe $stub '--' $flagged
    if ($r.json.pid) { $launched += $r.json.pid }
    Check 'flagged executable: plain launch fails and says why' ($r.code -ne 0 -and "$($r.json.error)" -match 'administrator' -and "$($r.json.error)" -match 'as-invoker')
    $r = Tool launch --exe $stub --as-invoker '--' $flagged
    if ($r.json.pid) { $launched += $r.json.pid }
    Check 'flagged executable: --as-invoker starts it' ($r.code -eq 0 -and $r.json.ok -eq $true)
    Check 'flagged executable: it runs without elevation' ($r.code -eq 0 -and (Read-StubStatus $flagged).elevated -eq '0')
    Remove-ItemProperty -Path $layersKey -Name $stub -ErrorAction SilentlyContinue
    $layerSet = $false
    Check 'compatibility settings of other programs are untouched' ((Get-OtherLayers) -eq $othersBefore)
  }
} finally {
  if ($layerSet) { Remove-ItemProperty -Path $layersKey -Name $stub -ErrorAction SilentlyContinue }
  Stop-Stub $a
  Stop-Stub $b
  foreach ($id in $launched) { Stop-Pid $id }
}

if ($script:failures -eq 0) {
  Write-Host "PASS live_loop_tests ($($script:checks) checks)"
  exit 0
}
Write-Host "FAIL live_loop_tests ($($script:failures) of $($script:checks) checks failed)"
exit 1
