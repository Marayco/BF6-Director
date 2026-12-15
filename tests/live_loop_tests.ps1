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
    # What the last call of bf6d said, so a run that fails from some point on shows why (the gate of
    # 2026-12-09 failed 96 checks in a row and said nothing more).
    if ($script:lastTool) { Write-Host "  last bf6d: $script:lastTool" }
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
  $raw = ($out -join "`n")
  $said = if ($raw.Length -gt 300) { $raw.Substring(0, 300) + '...' } else { $raw }
  $script:lastTool = "$($args -join ' ') -> $code`: $said"
  [pscustomobject]@{ code = $code; json = $json; raw = $raw }
}

function Start-Stub([bool]$allowForeign, [string]$mode = '') {
  $status = Join-Path $scratch ("stub-{0}.txt" -f ([guid]::NewGuid().ToString('N')))
  $old = $env:BF6D_ALLOW_FOREIGN
  if ($allowForeign) { $env:BF6D_ALLOW_FOREIGN = '1' } else { Remove-Item Env:BF6D_ALLOW_FOREIGN -ErrorAction SilentlyContinue }
  try {
    $stubArgs = "`"$status`""
    if ($mode) { $stubArgs += " $mode" }
    $proc = Start-Process -FilePath $stub -ArgumentList $stubArgs -PassThru -WindowStyle Hidden
  } finally {
    if ($null -ne $old) { $env:BF6D_ALLOW_FOREIGN = $old } else { Remove-Item Env:BF6D_ALLOW_FOREIGN -ErrorAction SilentlyContinue }
  }
  $null = $proc.Handle  # keep the handle so ExitCode stays readable
  $info = Read-StubStatus $status
  if (-not $info.marker) { throw "stub did not publish its status file" }
  [pscustomobject]@{ proc = $proc; id = $proc.Id; marker = $info.marker; value = $info.value
                     thread = $info.thread; tick = $info.tick; add = $info.add; addThread = $info.add_thread
                     object = $info.object; objectTotal = $info.object_total; camera = $info.camera; fov = $info.fov
                     timeScale = $info.time_scale; busyTotal = $info.busy_total
                     presenting = $info.presenting; debugLayer = $info.debug_layer; swap = $info.swap; queue = $info.queue
                     frames = $info.frames; framesLooked = $info.frames_looked; drawnPixels = $info.drawn_pixels
                     gpuErrors = $info.gpu_errors; gpuError = $info.gpu_error
                     pictureWidth = $info.picture_width; pictureHeight = $info.picture_height
                     rect = $info.rect; rectFlat = $info.rect_flat; rectTotal = $info.rect_total }
}

# Floats as the little-endian hex a write takes.
function FloatsHex([double[]]$values) {
  -join ($values | ForEach-Object { [BitConverter]::GetBytes([single]$_) | ForEach-Object { $_.ToString('x2') } })
}

# The flight's state once `when` holds of it, looked at every 50 ms for up to 2 s: the flight
# places the camera on its own thread, which a busy machine keeps waiting. The last state read.
function FlyStateWhen([int]$id, [scriptblock]$when) {
  $deadline = (Get-Date).AddSeconds(2)
  do {
    $state = (Tool cmd --pid $id fly state).json
    if (& $when $state) { break }
    Start-Sleep -Milliseconds 50
  } while ((Get-Date) -lt $deadline)
  $state
}

function Near($a, $b) { $null -ne $a -and [math]::Abs([double]$a - [double]$b) -lt 0.001 }

# What $Read returns once $Until holds of it, read every 50 ms for up to $Seconds (else the last
# read). For what the plugin or the stand-in does at a tick or a frame of its own (a tick is 20 ms
# and more; the stand-in looks at every fourth frame it presents): waited for instead of slept on, so
# a quick machine does not sit idle and a busy one gets the time it needs. A wait that measures time,
# or one in which something must not happen, stays a sleep of its own length.
function ReadWhen([scriptblock]$Read, [scriptblock]$Until, [double]$Seconds = 3) {
  $readDeadline = (Get-Date).AddSeconds($Seconds)
  while ($true) {
    $readValue = & $Read
    if ((& $Until $readValue) -or (Get-Date) -gt $readDeadline) { return , $readValue }
    Start-Sleep -Milliseconds 50
  }
}

# `still state` once the still asked for is done (busy no more), looked at every 100 ms for up to 10 s.
function StillWhenDone([int]$id) {
  $deadline = (Get-Date).AddSeconds(10)
  do {
    Start-Sleep -Milliseconds 100
    $r = Tool cmd --pid $id still state
  } while ($r.json.busy -and (Get-Date) -lt $deadline)
  $r
}

# The bits a channel a PNG says it holds (its IHDR's bit depth, byte 24), or -1.
function PngBitDepth([string]$path) {
  if (-not (Test-Path -LiteralPath $path)) { return -1 }
  $bytes = [IO.File]::ReadAllBytes($path)
  if ($bytes.Length -lt 25) { return -1 }
  [int]$bytes[24]
}

# An address a number of bytes further on.
function Offset([string]$address, [int]$bytes) { '0x{0:X}' -f ([Convert]::ToUInt64($address.Substring(2), 16) + $bytes) }

# What the plugin reads at an address, as upper-case hex.
function Bytes([int]$id, [string]$address, [int]$count) { "$((Tool cmd --pid $id r $address $count).json.hex)".ToUpper() }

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
$g = $null
$launched = @()
$layerSet = $false
# Per-user compatibility flags: where Windows keeps "Run this program as an administrator".
$layersKey = 'HKCU:\Software\Microsoft\Windows NT\CurrentVersion\AppCompatFlags\Layers'
# A run that was killed before its cleanup can leave the stand-in's own flag behind.
if (Test-Path $layersKey) { Remove-ItemProperty -Path $layersKey -Name $stub -ErrorAction SilentlyContinue }
# The person's film kept on disk for after a crash (core/film_carry.h kKeptFilmName) belongs to the game:
# a stand-in's plugin never reads or writes it.
$keptFilm = Join-Path ([Environment]::GetFolderPath('MyDocuments')) 'BF6 Director\kept-film.json'
function KeptFilmStamp {
  if (Test-Path -LiteralPath $keptFilm) { (Get-Item -LiteralPath $keptFilm).LastWriteTimeUtc.Ticks } else { 0 }
}
$keptBefore = KeptFilmStamp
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

  # A plugin handed in from the live folder itself: clearing out the earlier copies there must
  # not take it away before it is copied (on 2026-12-07 it did, and the inject failed).
  $a = Start-Stub $false
  $liveSource = Join-Path $root 'build\live\bf6director-handed-in.dll'
  Copy-Item $dll $liveSource -Force
  $r = Tool inject --pid $a.id --dll $liveSource
  Check 'a plugin handed in from the live folder is copied, not deleted' (
    (Test-Path $liveSource) -and "$($r.json.error)" -match 'unsupported')
  Stop-Stub $a
  Remove-Item $liveSource -ErrorAction SilentlyContinue

  # The plugin's last words (plugin/last_words.h): an abort in its code, std::terminate's default,
  # leaves the stack in the log before the process goes (regression, 2026-12-09: the gate's stand-in
  # died twice at abort, 0xC0000409, and nothing said where from).
  $dying = Start-Stub $true
  $null = Tool inject --pid $dying.id --dll $dll
  $r = Tool cmd --pid $dying.id crash
  Check 'crash: has to be told how' ($r.code -ne 0 -and "$($r.json.error)" -match 'usage')
  $null = Tool cmd --pid $dying.id crash terminate --timeout 3000
  $gone = $dying.proc.WaitForExit(10000)
  $words = @(Get-Content $log -Tail 120 | Where-Object { $_ -match "\[pid $($dying.id)\] (fatal: |  #)" })
  if (-not ($words | Where-Object { $_ -match 'fatal: abort' })) { Write-Host "  last words: $($words -join ' / ')" }
  Check 'crash: the stand-in ends, without a report to Windows' ($gone -and $dying.proc.ExitCode -eq 3)
  Check 'crash: the log says it was an abort' (@($words | Where-Object { $_ -match 'fatal: abort on thread \d+' }).Count -eq 1)
  Check 'crash: and gives the plugin''s frames as offsets the map names' (
    @($words | Where-Object { $_ -match '  #\d+ bf6director-[^ ]+\.dll\+0x[0-9A-F]+$' }).Count -ge 3)
  Stop-Stub $dying

  # A copy named ...-bare.dll holds nothing of the level: the copy to have in the game while a level
  # goes and another comes. inject --tag names it so. --beside is only for a copy that stayed loaded
  # and does not answer (2026-12-14: a swapped-out copy kept its picture hook in, so it stayed for
  # good without a pipe, and nothing could be injected past it).
  $bare = Start-Stub $true
  $r = Tool inject --pid $bare.id --dll $dll --tag 'Bare!'
  Check 'inject --tag: only small letters and digits' ($r.code -ne 0 -and "$($r.json.error)" -match 'tag')
  # A film the director before carried out waits for the next director: a bare copy leaves it lying
  # (2026-12-14: it took the Prologue's film and wrote it out again as new, a minute old).
  $carriedBare = Join-Path ([Environment]::GetFolderPath('MyDocuments')) ("BF6 Director\carried-film-{0}.json" -f $bare.id)
  New-Item -ItemType Directory -Force -Path (Split-Path $carriedBare) | Out-Null
  $plantedBare = "written $([DateTimeOffset]::UtcNow.ToUnixTimeSeconds())`n{}"
  [IO.File]::WriteAllText($carriedBare, $plantedBare, (New-Object Text.UTF8Encoding $false))
  $r = Tool inject --pid $bare.id --dll $dll --tag bare
  Check 'inject --tag bare: the copy is named so' (
    $r.code -eq 0 -and "$($r.json.module)" -match 'bf6director-\d+-[0-9a-f]+-bare\.dll$')
  Check 'bare: the copy says it holds nothing of the level' (
    @(Get-Content $log -Tail 60 | Where-Object { $_ -match "\[pid $($bare.id)\] bare: " }).Count -eq 1)
  Start-Sleep -Milliseconds 1500   # a director looks for a carried film twice a second
  Check 'bare: a film carried out for the next director is left lying' (
    (Test-Path -LiteralPath $carriedBare) -and [IO.File]::ReadAllText($carriedBare) -eq $plantedBare)
  $r = Tool inject --pid $bare.id --dll $dll --beside
  Check 'inject --beside: refused while a plugin answers' ($r.code -ne 0 -and "$($r.json.error)" -match 'answers')
  $r = Tool cmd --pid $bare.id ping
  Check 'inject --beside: the copy that answers is still the only one' ($r.code -eq 0 -and $r.json.ok -eq $true)

  # Another map is the game's own to load (bf6d map): here only what can be said without the game.
  $r = Tool map list
  Check 'map list: the nine missions, without a game' (
    $r.code -eq 0 -and @($r.json.missions).Count -eq 9 -and $r.json.missions[6].name -eq 'tankassault')
  $r = Tool map 9 --pid $bare.id
  Check 'map: a mission the game does not have is refused' ($r.code -ne 0 -and "$($r.json.error)" -match 'no such mission')
  $r = Tool map tank --pid $bare.id
  Check 'map: refused outside the campaign build' ($r.code -ne 0 -and "$($r.json.error)" -match 'unsupported')
  $r = Tool cmd --pid $bare.id ping
  Check 'map: and the plugin was not sent away for it' ($r.code -eq 0 -and $r.json.ok -eq $true)
  $r = Tool cmd --pid $bare.id map
  Check 'map (plugin): no map outside the game' ($r.code -eq 0 -and $r.json.mission -eq -1 -and $r.json.film -eq -1)
  $r = Tool cmd --pid $bare.id unload now
  Check 'unload: takes map or nothing' ($r.code -ne 0 -and "$($r.json.error)" -match 'usage')
  $r = Tool cmd --pid $bare.id unload map
  Check 'unload map: the plugin leaves' ($r.code -eq 0 -and $r.json.unloading -eq $true)
  $gone = $false
  foreach ($i in 1..100) {
    Start-Sleep -Milliseconds 100
    if ((Tool status --pid $bare.id).json.loaded -eq $false) { $gone = $true; break }
  }
  Check 'unload map: and is out of the process' $gone
  Check 'bare: and it wrote no film of its own as it left' (
    (Test-Path -LiteralPath $carriedBare) -and [IO.File]::ReadAllText($carriedBare) -eq $plantedBare)
  Remove-Item -LiteralPath $carriedBare -ErrorAction SilentlyContinue
  Stop-Stub $bare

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

  # seek: where 8-byte values sit, read from the pages in memory. The stand-in's object lives on
  # its heap; seeking its function table finds the object.
  $r = Tool cmd --pid $b.id r $b.object 8
  $tableBytes = @(for ($i = 0; $i -lt 16; $i += 2) { "$($r.json.hex)".Substring($i, 2) })
  [array]::Reverse($tableBytes)
  $value = '0x' + ($tableBytes -join '')
  $r = Tool cmd --pid $b.id seek $value
  Check 'seek starts a scan' ($r.code -eq 0 -and $r.json.ok -eq $true)
  $r = Tool cmd --pid $b.id seek $value
  Check 'seek refuses a second scan while one runs, or has finished already' ($r.code -eq 0 -or "$($r.json.error)" -match 'running')
  $deadline = (Get-Date).AddSeconds(60)
  do {
    Start-Sleep -Milliseconds 50
    $r = Tool cmd --pid $b.id seek state
  } while ($r.json.scanning -and (Get-Date) -lt $deadline)
  Check 'seek finishes and says what it read' ($r.code -eq 0 -and $r.json.done -eq $true -and $r.json.scanning -eq $false -and
    $r.json.read_bytes -gt 0 -and @($r.json.values).Count -ge 1)
  $r = Tool cmd --pid $b.id seek hits $value 4096
  $found = @($r.json.hits | ForEach-Object { [Convert]::ToUInt64(("$_" -replace '^0x', ''), 16) })
  $objectAt = [Convert]::ToUInt64(("$($b.object)" -replace '^0x', ''), 16)
  Check 'seek finds the object by its function table' ($r.code -eq 0 -and $r.json.total -ge 1 -and $found -contains $objectAt)
  # The marker's first eight bytes are only in the stand-in's image: private memory has no copy,
  # and the plugin keeps none of the values it was asked for where its own scan would see them.
  $pairs = @(for ($i = 0; $i -lt 16; $i += 2) { $markerHex.Substring($i, 2) })
  [array]::Reverse($pairs)
  $markerQword = '0x' + ($pairs -join '')
  $r = Tool cmd --pid $b.id seek $markerQword
  $deadline = (Get-Date).AddSeconds(60)
  do {
    Start-Sleep -Milliseconds 50
    $r = Tool cmd --pid $b.id seek state
  } while ($r.json.scanning -and (Get-Date) -lt $deadline)
  $r = Tool cmd --pid $b.id seek hits $markerQword 16
  Check 'seek does not find the plugin''s own copy of what it seeks' ($r.code -eq 0 -and $r.json.total -eq 0)
  $r = Tool cmd --pid $b.id seek hits 0x1234 5
  Check 'seek: hits only for a value the last scan sought' ($r.code -ne 0 -and $r.json.ok -eq $false)
  $r = Tool cmd --pid $b.id seek
  Check 'seek without a value is an error' ($r.code -ne 0 -and "$($r.json.error)" -match 'usage')
  $r = Tool cmd --pid $b.id seek nothex
  Check 'seek: values are numbers' ($r.code -ne 0 -and $r.json.ok -eq $false)
  $r = Tool cmd --pid $b.id seek 0
  Check 'seek: zero is not sought' ($r.code -ne 0 -and $r.json.ok -eq $false)
  Check 'stand-in survived the seeks' (-not $b.proc.HasExited)

  # Typed writes, and memory of the plugin's own for structs passed into the game. A pointer
  # write refuses a value that does not point at readable memory: a mistyped pointer written
  # into the game crashes it later, in the game's own code (it did, 2026-12-06 23:23).
  $r = Tool cmd --pid $b.id mem alloc 64
  Check 'mem alloc: gives a block' ($r.code -eq 0 -and $r.json.ok -eq $true -and "$($r.json.addr)" -match '^0x' -and $r.json.size -ge 64)
  $block = "$($r.json.addr)"
  $blockAt = [Convert]::ToUInt64(($block -replace '^0x', ''), 16)
  function At([uint64]$offset) { '0x{0:X}' -f ($blockAt + $offset) }
  Check 'mem alloc: the block reads as zeros' ((Bytes $b.id $block 32) -eq ('00' * 32))
  $r = Tool cmd --pid $b.id wq $block 0x1122334455667788
  Check 'wq: says what was there and what is there now' ($r.code -eq 0 -and $r.json.ok -eq $true -and $r.json.before -eq '0x0' -and $r.json.after -eq '0x1122334455667788')
  Check 'wq: eight bytes, little-endian' ((Bytes $b.id $block 8) -eq '8877665544332211')
  $r = Tool cmd --pid $b.id wd (At 8) 0xAABBCCDD
  Check 'wd: four bytes' ($r.code -eq 0 -and $r.json.after -eq '0xAABBCCDD' -and (Bytes $b.id (At 8) 4) -eq 'DDCCBBAA')
  $r = Tool cmd --pid $b.id wb (At 12) 0x7F
  Check 'wb: one byte' ($r.code -eq 0 -and $r.json.after -eq '0x7F' -and (Bytes $b.id (At 12) 4) -eq '7F000000')
  $r = Tool cmd --pid $b.id wf (At 16) 0.5
  Check 'wf: a float' ($r.code -eq 0 -and $r.json.after -eq '0.5' -and (Bytes $b.id (At 16) 4) -eq '0000003F')
  $r = Tool cmd --pid $b.id wd (At 8) 0x100000000
  Check 'wd: refuses a value wider than four bytes' ($r.code -ne 0 -and $r.json.ok -eq $false -and (Bytes $b.id (At 8) 4) -eq 'DDCCBBAA')
  $r = Tool cmd --pid $b.id wb (At 12) 256
  Check 'wb: refuses a value wider than a byte' ($r.code -ne 0 -and $r.json.ok -eq $false)
  $r = Tool cmd --pid $b.id wf (At 16) nan
  Check 'wf: refuses what is not a finite number' ($r.code -ne 0 -and $r.json.ok -eq $false -and (Bytes $b.id (At 16) 4) -eq '0000003F')
  $blockLe = (@(for ($i = 0; $i -lt 8; $i++) { '{0:X2}' -f (($blockAt -shr (8 * $i)) -band 0xFF) }) -join '')
  $r = Tool cmd --pid $b.id wptr (At 24) $block
  Check 'wptr: writes a pointer to readable memory' ($r.code -eq 0 -and $r.json.ok -eq $true -and (Bytes $b.id (At 24) 8) -eq $blockLe)
  $r = Tool cmd --pid $b.id wptr (At 24) 0x10
  Check 'wptr: refuses a value that points nowhere readable, and writes nothing' ($r.code -ne 0 -and "$($r.json.error)" -match 'readable' -and (Bytes $b.id (At 24) 8) -eq $blockLe)
  $r = Tool cmd --pid $b.id wptr (At 24) 0
  Check 'wptr: null is a pointer' ($r.code -eq 0 -and $r.json.after -eq '0x0' -and (Bytes $b.id (At 24) 8) -eq ('00' * 8))
  $r = Tool cmd --pid $b.id wq 0x10 1
  Check 'wq: unwritable address is an error, not a crash' ($r.code -ne 0 -and $r.json.ok -eq $false)
  $r = Tool cmd --pid $b.id wq $block
  Check 'wq without a value is an error' ($r.code -ne 0 -and "$($r.json.error)" -match 'usage')
  $r = Tool cmd --pid $b.id mem list
  Check 'mem list: names the block' ($r.code -eq 0 -and (@($r.json.blocks | ForEach-Object { $_.addr }) -contains $block))
  $r = Tool cmd --pid $b.id mem free 0x10
  Check 'mem free: refuses what the plugin did not give out' ($r.code -ne 0 -and $r.json.ok -eq $false)
  $r = Tool cmd --pid $b.id mem free $block
  Check 'mem free: gives a block back' ($r.code -eq 0 -and $r.json.ok -eq $true)
  $r = Tool cmd --pid $b.id mem list
  Check 'mem list: the block is gone' ($r.code -eq 0 -and -not (@($r.json.blocks | ForEach-Object { $_.addr }) -contains $block))
  $r = Tool cmd --pid $b.id r $block 8
  Check 'mem free: the memory is gone' ($r.code -ne 0 -and $r.json.ok -eq $false)
  $r = Tool cmd --pid $b.id mem alloc 0
  Check 'mem alloc: refuses nothing' ($r.code -ne 0 -and $r.json.ok -eq $false)
  $r = Tool cmd --pid $b.id mem alloc 2000000
  Check 'mem alloc: refuses more than a megabyte' ($r.code -ne 0 -and $r.json.ok -eq $false)
  $r = Tool cmd --pid $b.id mem alloc 100
  Check 'mem alloc: a block left in place at unload' ($r.code -eq 0 -and $r.json.ok -eq $true)
  Check 'stand-in survived the typed writes' (-not $b.proc.HasExited)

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
  $r = ReadWhen { Tool cmd --pid $b.id probe list } { param($l) @($l.json.probes | Where-Object { $_.address -eq $b.tick -and $_.hits -ge 5 }).Count -gt 0 }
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

  # watch: which code writes an address (plugin/data_watch.h), here the total the stand-in's object
  # writes every tick. Windows calls the watch's handler through a gate (core/handler_gate) that `watch
  # stop`, and the plugin's unload, close and take out of the chain of vectored handlers: a gate left
  # open and in would send the host's next exception, once the plugin is gone, into code that is no
  # longer there. The call that faults (the probe on the tick is still in) is such an exception.
  $r = Tool cmd --pid $b.id watch $b.objectTotal size 8
  Check 'watch: gives the stand-in''s threads the breakpoint' ($r.code -eq 0 -and $r.json.ok -eq $true -and $r.json.threads -ge 1)
  $w = ReadWhen { (Tool cmd --pid $b.id watch state).json } { param($s) $s.total -ge 3 }
  $hit = @($w.hits) | Select-Object -First 1
  Check 'watch: sees the stand-in''s writes, made by its own thread' ($w.on -eq $true -and $w.total -ge 3 -and $hit -and
    "$($hit.thread)" -eq $b.thread)
  Check 'watch: its gate is open and in the chain while it watches' ($w.gate_open -eq $true -and $w.gate_in_chain -eq $true -and
    "$($w.gate)" -ne '0x0' -and $w.reached -ge 1)
  $gateCode = "$($w.gate)"
  $r = Tool cmd --pid $b.id watch stop
  Check 'watch stop: answers' ($r.code -eq 0 -and $r.json.ok -eq $true)
  $w = (Tool cmd --pid $b.id watch state).json
  Check 'watch stop: the gate is closed and out of the chain' ($w.on -eq $false -and $w.gate_open -eq $false -and
    $w.gate_in_chain -eq $false -and "$($w.gate)" -eq $gateCode)
  $r = Tool cmd --pid $b.id call $b.tick 0x10
  $after = (Tool cmd --pid $b.id watch state).json
  Check 'watch stop: the host''s next exception does not reach the handler' ($r.code -ne 0 -and "$($r.json.error)" -match 'fault' -and
    $null -ne $after.reached -and $after.reached -eq $w.reached)
  Check 'watch stop: the writes are not watched any more' ($after.total -eq $w.total)
  $r = Tool cmd --pid $b.id watch $b.objectTotal size 8
  $w = ReadWhen { (Tool cmd --pid $b.id watch state).json } { param($s) $s.total -ge 1 }
  Check 'watch: starts again on the same gate' ($r.code -eq 0 -and $w.gate_open -eq $true -and $w.gate_in_chain -eq $true -and
    "$($w.gate)" -eq $gateCode -and $w.total -ge 1)
  $null = Tool cmd --pid $b.id watch stop
  Check 'stand-in survived the watch' (-not $b.proc.HasExited)

  # watch stop with a thread in the middle of its traps (2026-12-09 review): Windows gives a thread the
  # debug registers its exception record holds, so one on its way through a trap as Stop cleared them
  # went back armed, and its next write after the handler was gone was an exception nobody handled. The
  # busy stand-in's thread writes its total 2,000 times a millisecond: watched, it is nearly always in a
  # trap. Then the same with the plugin's unload, a watch still on.
  $busy = Start-Stub $true '--busy'
  $null = Tool inject --pid $busy.id --dll $dll
  $rounds = 0
  for ($i = 0; $i -lt 12 -and -not $busy.proc.HasExited; $i++) {
    $r = Tool cmd --pid $busy.id watch $busy.busyTotal size 8
    if ($r.code -ne 0) { break }
    $null = ReadWhen { (Tool cmd --pid $busy.id watch state).json } { param($s) $s.total -ge 200 }
    $r = Tool cmd --pid $busy.id watch stop
    if ($r.code -ne 0) { break }
    $rounds++
  }
  $from = U64Of (Tool cmd --pid $busy.id r $busy.busyTotal 8)
  $on = ReadWhen { U64Of (Tool cmd --pid $busy.id r $busy.busyTotal 8) } { param($t) $null -ne $from -and $t -gt $from + 20000 }
  Check 'watch stop: a thread in the middle of its traps goes on unwatched, every time' (
    $rounds -eq 12 -and -not $busy.proc.HasExited -and $null -ne $from -and $on -gt $from + 20000)
  $r = Tool cmd --pid $busy.id watch $busy.busyTotal size 8
  $null = ReadWhen { (Tool cmd --pid $busy.id watch state).json } { param($s) $s.total -ge 200 }
  $r = Tool eject --pid $busy.id
  Start-Sleep -Milliseconds 300
  Check 'eject: with a watch on, a thread in the middle of its traps goes on' ($r.code -eq 0 -and -not $busy.proc.HasExited)
  Stop-Stub $busy

  # guard state: the physics guard goes in only in the supported build (plugin/physics_guard.h), so in
  # the stand-in its fault guard's gate was never made and lets nothing through.
  # vehicle event: research for the Explode cue. The stand-in has no vehicle, so it is refused; and a word
  # it does not know is answered with the ones it does.
  $r = Tool cmd --pid $b.id vehicle event 999 destroy
  Check 'vehicle event: refused without a vehicle of the item' ($r.code -ne 0 -and "$($r.json.error)" -match 'no vehicle')
  $r = Tool cmd --pid $b.id vehicle event 999 explode
  Check 'vehicle event: an event it does not know is refused' ($r.code -ne 0 -and "$($r.json.error)" -match 'say destroy')

  $r = Tool cmd --pid $b.id guard state
  Check 'guard: the fault guard stays out of a build it does not know' ($r.code -eq 0 -and $r.json.on -eq $false -and
    $r.json.handler_gate_open -eq $false -and "$($r.json.handler_gate)" -eq '0x0' -and $r.json.handler_reached -eq 0)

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
  # A copy shorter than the real table hands the game a null for every slot past its end: on
  # 2026-12-07 `vprobe add <brain> 48` crashed the game when it called slot 62. So a count
  # below the table's length is raised to the whole table.
  $r = Tool cmd --pid $b.id vprobe add $b.object 1
  Check 'vprobe: a count shorter than the table still copies the whole table' ($r.code -eq 0 -and $r.json.ok -eq $true -and $r.json.slots -ge 3)
  $null = Tool cmd --pid $b.id vprobe remove $b.object
  $r = Tool cmd --pid $b.id vprobe add $b.object
  Check 'vprobe: attaches to the stand-in''s object' ($r.code -eq 0 -and $r.json.ok -eq $true -and $r.json.slots -ge 3)
  Check 'vprobe: the object carries another table now' ($table -and (Tool cmd --pid $b.id r $b.object 8).json.hex -ne $table)
  $totalA = U64Of (Tool cmd --pid $b.id r $b.objectTotal 8)
  $got = ReadWhen { [pscustomobject]@{ total = U64Of (Tool cmd --pid $b.id r $b.objectTotal 8); list = Tool cmd --pid $b.id vprobe list } } {
    param($x) $x.total -gt $totalA -and @(($x.list.json.probes | Where-Object { $_.object -eq $b.object }).passed |
      Where-Object { $_.slot -eq 1 -and $_.hits -ge 5 }).Count -gt 0 }
  $totalB = $got.total
  $r = $got.list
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
  # The stage calls into the supported build's code only: anywhere else it refuses.
  $r = Tool cmd --pid $b.id stage refresh
  Check 'stage: refused outside the supported build' ($r.code -ne 0 -and $r.json.ok -eq $false -and -not $b.proc.HasExited)
  $r = Tool cmd --pid $b.id stage mark $b.object 0 0 0
  Check 'stage: a mark outside the supported build is refused' ($r.code -ne 0 -and $r.json.ok -eq $false -and -not $b.proc.HasExited)
  $r = Tool cmd --pid $b.id stage own $b.object 0 0 0
  Check 'stage own: the person is moved nowhere outside the supported build' ($r.code -ne 0 -and $r.json.ok -eq $false -and "$($r.json.error)" -notmatch 'usage' -and -not $b.proc.HasExited)
  # The walker calls the game's path follower only for a soldier the stage knows: here none.
  $r = Tool cmd --pid $b.id stage walk $b.object walk 1 0 2
  Check 'stage walk: refused outside the supported build, and nothing is called' ($r.code -ne 0 -and $r.json.ok -eq $false -and -not $b.proc.HasExited)
  $r = Tool cmd --pid $b.id stage walking $b.object
  Check 'stage walking: nothing to read outside the supported build' ($r.code -ne 0 -and $r.json.ok -eq $false -and -not $b.proc.HasExited)
  $r = Tool cmd --pid $b.id stage halt $b.object
  Check 'stage halt: nothing was sent, nothing to stop' ($r.code -eq 0 -and -not $b.proc.HasExited)

  $r = Tool cmd --pid $b.id vcall $b.object 1 $b.add 40 2
  Check 'vcall: runs at a slot and returns the value' ($r.code -eq 0 -and $r.json.ok -eq $true -and $r.json.value -eq '0x2A')
  Check 'vcall: ran on the host''s own thread' ("$($r.json.thread)" -eq $b.thread)
  $r = Tool cmd --pid $b.id vcall $b.object 2 $b.add 1 1
  Check 'vcall: withdrawn when the slot is never called' ($r.code -ne 0 -and "$($r.json.error)" -match 'did not run')
  $r = Tool cmd --pid $b.id vcall $b.object 1 0x10
  Check 'vcall: a function that faults is reported, the host lives' ($r.code -ne 0 -and "$($r.json.error)" -match 'fault' -and -not $b.proc.HasExited)
  $r = Tool cmd --pid $b.id vcall $b.marker 1 $b.add 1 1
  Check 'vcall: needs a table probe on the object' ($r.code -ne 0 -and "$($r.json.error)" -match 'probe')

  # A slot can be pointed at another function: the host's calls then run that one instead.
  # The stand-in's object is asked for a total every tick; pointed at the adder, the answer
  # it gets is the object's own address plus the 1 it passes.
  $objectPlusOne = [Convert]::ToUInt64($b.object.Substring(2), 16) + 1
  $r = Tool cmd --pid $b.id vprobe redirect $b.object 1 $b.add
  $null = ReadWhen { U64Of (Tool cmd --pid $b.id r $b.objectTotal 8) } { param($t) $t -eq $objectPlusOne }
  Check 'vprobe redirect: the host''s calls run the other function' ($r.code -eq 0 -and $r.json.ok -eq $true -and
    (U64Of (Tool cmd --pid $b.id r $b.objectTotal 8)) -eq $objectPlusOne)
  $o = (Tool cmd --pid $b.id vprobe list).json.probes | Where-Object { $_.object -eq $b.object }
  $step = $o.passed | Where-Object { $_.slot -eq 1 }
  Check 'vprobe redirect: the list says where the slot leads' ($step -and $step.redirect -eq $b.add)
  $r = Tool cmd --pid $b.id vprobe redirect $b.object 1 $b.marker
  Check 'vprobe redirect: something that is not code is refused' ($r.code -ne 0 -and $r.json.ok -eq $false)
  $r = Tool cmd --pid $b.id vprobe redirect $b.object 900 $b.add
  Check 'vprobe redirect: a slot the probe does not have is refused' ($r.code -ne 0 -and $r.json.ok -eq $false)
  $r = Tool cmd --pid $b.id vprobe restore $b.object 1
  $totalA = ReadWhen { U64Of (Tool cmd --pid $b.id r $b.objectTotal 8) } { param($t) $null -ne $t -and $t -ne $objectPlusOne }
  $totalB = ReadWhen { U64Of (Tool cmd --pid $b.id r $b.objectTotal 8) } { param($t) $t -gt $totalA }
  Check 'vprobe restore: the slot runs its own function again' ($r.code -eq 0 -and $totalB -gt $totalA -and
    $totalA -ne $objectPlusOne -and ($totalB % 3) -eq 0)
  # Left pointing elsewhere for the removal below: taking the probe off must undo it too.
  $null = Tool cmd --pid $b.id vprobe redirect $b.object 1 $b.add

  $r = Tool cmd --pid $b.id vprobe remove $b.object
  Check 'vprobe: removes' ($r.code -eq 0 -and $r.json.ok -eq $true)
  Check 'vprobe: the object has its own table back' ((Tool cmd --pid $b.id r $b.object 8).json.hex -eq $table)
  $r = Tool cmd --pid $b.id vprobe list
  Check 'vprobe: none left after removal' ($r.json.ok -eq $true -and @($r.json.probes).Count -eq 0)
  $r = Tool cmd --pid $b.id vcall $b.object 1 $b.add 1 2
  Check 'vcall: refused once its probe is gone' ($r.code -ne 0 -and $r.json.ok -eq $false)
  $totalA = U64Of (Tool cmd --pid $b.id r $b.objectTotal 8)
  $totalB = ReadWhen { U64Of (Tool cmd --pid $b.id r $b.objectTotal 8) } { param($t) $t -gt $totalA }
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
  # Holding still: with no input the camera stays where the transform was for this long.
  Start-Sleep -Milliseconds 300
  $r = Tool cmd --pid $b.id fly state
  Check 'fly: reports that it is flying, from where the transform was' ($r.json.ok -eq $true -and $r.json.flying -eq $true -and
    [math]::Abs($r.json.x - 1) -lt 0.001 -and [math]::Abs($r.json.y - 2) -lt 0.001 -and [math]::Abs($r.json.z - 3) -lt 0.001)
  Check 'fly: has taken the mouse and keyboard' ($r.json.input -eq $true)
  Check 'input: holds the raw mouse and keyboard while flying' ((Tool cmd --pid $b.id input state).json.holds_raw_input -eq $true)
  $r = Tool cmd --pid $b.id fly on $b.camera
  Check 'fly: a second start is refused' ($r.code -ne 0 -and $r.json.ok -eq $false)
  $r = Tool cmd --pid $b.id fly speed 12.5
  Check 'fly: takes a speed' ($r.code -eq 0 -and [math]::Abs((Tool cmd --pid $b.id fly state).json.speed - 12.5) -lt 0.001)
  # With a second address it zooms too: the field of view kept there, in degrees.
  $r = Tool cmd --pid $b.id fly fov 40
  Check 'fly: no zoom without a field of view to change' ($r.code -ne 0 -and $r.json.ok -eq $false)
  $null = Tool cmd --pid $b.id fly off
  Check 'input: lets the raw mouse and keyboard go after flying' ((Tool cmd --pid $b.id input state).json.holds_raw_input -eq $false)
  $r = Tool cmd --pid $b.id fly on $b.camera 0x10
  Check 'fly: a field of view that cannot be read is an error' ($r.code -ne 0 -and $r.json.ok -eq $false -and
    (Tool cmd --pid $b.id fly state).json.flying -eq $false)
  $r = Tool cmd --pid $b.id fly on $b.camera $b.fov
  Check 'fly: starts on a transform and a field of view' ($r.code -eq 0 -and $r.json.ok -eq $true)
  $r = Tool cmd --pid $b.id fly state
  Check 'fly: reports the field of view and a level camera' ([math]::Abs($r.json.fov - 55) -lt 0.001 -and [math]::Abs($r.json.roll) -lt 0.001)
  $r = Tool cmd --pid $b.id fly fov 40
  $null = ReadWhen { [pscustomobject]@{ hex = (Tool cmd --pid $b.id r $b.fov 4).json.hex; fov = (Tool cmd --pid $b.id fly state).json.fov } } {
    param($x) $x.hex -eq '00002042' -and $null -ne $x.fov -and [math]::Abs($x.fov - 40) -lt 0.001 }
  Check 'fly: a field of view is written where the host keeps it' ($r.code -eq 0 -and
    (Tool cmd --pid $b.id r $b.fov 4).json.hex -eq '00002042' -and [math]::Abs((Tool cmd --pid $b.id fly state).json.fov - 40) -lt 0.001)
  $r = Tool cmd --pid $b.id fly fov 900
  $null = FlyStateWhen $b.id { param($f) [math]::Abs($f.fov - 150) -lt 0.001 }
  Check 'fly: the field of view stops at the widest lens' ([math]::Abs((Tool cmd --pid $b.id fly state).json.fov - 150) -lt 0.001)

  # The camera can be put somewhere by command, which is also how these tests move it.
  # Angles are in radians, as `fly state` reports them.
  $r = Tool cmd --pid $b.id fly to 10 20 30
  $s = (Tool cmd --pid $b.id fly state).json
  Check 'fly to: the camera goes where it is sent' ($r.code -eq 0 -and (Near $s.x 10) -and (Near $s.y 20) -and (Near $s.z 30))
  Check 'fly to: the host''s transform holds the new position' ((Bytes $b.id (Offset $b.camera 0x30) 12) -eq '000020410000A0410000F041')
  $r = Tool cmd --pid $b.id fly to 1 2 3 1.0 0.25 0.5
  $s = (Tool cmd --pid $b.id fly state).json
  Check 'fly to: takes a heading, a pitch and a roll' ($r.code -eq 0 -and (Near $s.yaw 1.0) -and (Near $s.pitch 0.25) -and (Near $s.roll 0.5))
  $r = Tool cmd --pid $b.id fly to 1 2 nowhere
  Check 'fly to: something that is not a number is an error' ($r.code -ne 0 -and $r.json.ok -eq $false)

  # A camera path: views placed one after another, then flown through in one smooth move.
  # Each key keeps the field of view it was placed with.
  $r = Tool cmd --pid $b.id path state
  Check 'path: starts with no keys' ($r.code -eq 0 -and $r.json.keys -eq 0 -and $r.json.playing -eq $false)
  $null = Tool cmd --pid $b.id fly fov 40
  $s = FlyStateWhen $b.id { param($f) [math]::Abs($f.fov - 40) -lt 0.01 }
  if ([math]::Abs($s.fov - 40) -ge 0.01) { Write-Host "  film: the field of view asked for (40) reads $($s.fov)" }
  $null = Tool cmd --pid $b.id fly to 0 0 0 0 0 0
  $r = Tool cmd --pid $b.id path add
  Check 'path: a key is placed at the view being flown' ($r.code -eq 0 -and $r.json.keys -eq 1)
  $r = Tool cmd --pid $b.id path play
  Check 'path: one key is not a path to fly' ($r.code -ne 0 -and $r.json.ok -eq $false)
  $null = Tool cmd --pid $b.id fly fov 80
  $s = FlyStateWhen $b.id { param($f) [math]::Abs($f.fov - 80) -lt 0.01 }
  if ([math]::Abs($s.fov - 80) -ge 0.01) { Write-Host "  film: the field of view asked for (80) reads $($s.fov)" }
  $null = Tool cmd --pid $b.id fly to 10 0 0
  $null = Tool cmd --pid $b.id path add
  $null = Tool cmd --pid $b.id fly to 10 0 10
  $r = Tool cmd --pid $b.id path add
  Check 'path: keys are three seconds apart until told otherwise' ($r.json.keys -eq 3 -and (Near $r.json.duration 6))
  $r = Tool cmd --pid $b.id path seconds 1
  Check 'path: the time from key to key can be set' ($r.code -eq 0 -and (Near $r.json.duration 2))
  $null = Tool cmd --pid $b.id path seconds 3
  $r = Tool cmd --pid $b.id path play
  Check 'path: plays' ($r.code -eq 0 -and $r.json.playing -eq $true)
  $null = ReadWhen { [pscustomobject]@{ p = (Tool cmd --pid $b.id path state).json; s = (Tool cmd --pid $b.id fly state).json } } {
    param($x) $x.p.time -gt 0.2 -and $x.s.x -gt 0.2 }
  $s = (Tool cmd --pid $b.id fly state).json
  $p = (Tool cmd --pid $b.id path state).json
  Check 'path: the camera is on its way from the first key to the second' ($p.playing -eq $true -and $p.time -gt 0.2 -and
    $p.time -lt 3.0 -and $s.x -gt 0.2 -and $s.x -lt 10)
  $null = Tool cmd --pid $b.id path pause
  $t1 = (Tool cmd --pid $b.id path state).json
  Start-Sleep -Milliseconds 200
  $t2 = (Tool cmd --pid $b.id path state).json
  Check 'path: a pause holds the flight where it is' ($t1.paused -eq $true -and $t2.playing -eq $true -and $t2.time -eq $t1.time)
  $null = Tool cmd --pid $b.id path resume
  $t3 = ReadWhen { (Tool cmd --pid $b.id path state).json } { param($t) $t.paused -eq $false -and $t.time -gt $t2.time }
  Check 'path: and it goes on from there' ($t3.paused -eq $false -and $t3.time -gt $t2.time)
  $r = Tool cmd --pid $b.id path stop
  $s = (Tool cmd --pid $b.id fly state).json
  Check 'path: stops, and leaves the camera where it had got to' ($r.code -eq 0 -and $r.json.playing -eq $false -and $s.x -gt 0.2)
  $r = Tool cmd --pid $b.id path remove
  Check 'path: the last key can be taken away' ($r.code -eq 0 -and $r.json.keys -eq 2)
  $null = Tool cmd --pid $b.id path seconds 0.2
  $null = Tool cmd --pid $b.id fly fov 40
  $null = FlyStateWhen $b.id { param($f) [math]::Abs($f.fov - 40) -lt 0.01 }
  $null = Tool cmd --pid $b.id fly to 5 5 5
  $null = Tool cmd --pid $b.id path play
  $deadline = (Get-Date).AddSeconds(5)
  do {
    Start-Sleep -Milliseconds 50
    $p = (Tool cmd --pid $b.id path state).json
  } while ($p.playing -and (Get-Date) -lt $deadline)
  $s = (Tool cmd --pid $b.id fly state).json
  Check 'path: ends on its last key' ($p.playing -eq $false -and (Near $s.x 10) -and (Near $s.y 0) -and (Near $s.z 0))
  Check 'path: the host''s transform and field of view are the last key''s' (
    (Bytes $b.id (Offset $b.camera 0x30) 12) -eq '000020410000000000000000' -and (Bytes $b.id $b.fov 4) -eq '0000A042')
  $r = Tool cmd --pid $b.id path clear
  Check 'path: can be cleared' ($r.code -eq 0 -and $r.json.keys -eq 0)

  # The film: the editor's timeline, run by command. A key is the flown camera's view at a
  # frame; wherever the playhead goes, the camera goes where its keys say.
  $r = Tool cmd --pid $b.id film clear
  Check 'film: starts with one camera and no keys' ($r.code -eq 0 -and $r.json.cameras -eq 1 -and "$($r.json.keys)" -eq '' -and
    $r.json.fps -eq 60 -and $r.json.playhead -eq 0)
  Check 'film: the view is the director''s own camera at first, at the film''s own speed' ($r.json.view -eq 'free' -and
    [math]::Abs($r.json.speed - 1) -lt 0.001)
  # Looking through the film's camera: the view goes where the playhead is.
  $r = Tool cmd --pid $b.id film view camera
  Check 'film view: looks through the film''s camera' ($r.code -eq 0 -and $r.json.view -eq 'camera')
  $null = Tool cmd --pid $b.id fly fov 50
  $s = FlyStateWhen $b.id { param($f) [math]::Abs($f.fov - 50) -lt 0.01 }
  $null = Tool cmd --pid $b.id fly to 3 0 0 0 0 0
  $r = Tool cmd --pid $b.id film key
  Check 'film: a key goes on the playhead, and the playhead stays' ($r.code -eq 0 -and "$($r.json.keys)" -eq '0' -and
    $r.json.playhead -eq 0)
  # Keyed again on a frame that has a key: that key takes the new view. The halfway check below
  # fails (6.5, not 5) if the first view stayed.
  $null = Tool cmd --pid $b.id fly fov 40
  $s = FlyStateWhen $b.id { param($f) [math]::Abs($f.fov - 40) -lt 0.01 }
  if ([math]::Abs($s.fov - 40) -ge 0.01) { Write-Host "  film: the field of view asked for (40) reads $($s.fov)" }
  $null = Tool cmd --pid $b.id fly to 0 0 0 0 0 0
  $r = Tool cmd --pid $b.id film key
  Check 'film: keyed on a key, that key takes the view, no other is added' ($r.code -eq 0 -and "$($r.json.keys)" -eq '0' -and
    $r.json.playhead -eq 0)
  $null = Tool cmd --pid $b.id film playhead 60
  Start-Sleep -Milliseconds 150
  $null = Tool cmd --pid $b.id fly fov 80
  $s = FlyStateWhen $b.id { param($f) [math]::Abs($f.fov - 80) -lt 0.01 }
  if ([math]::Abs($s.fov - 80) -ge 0.01) { Write-Host "  film: the field of view asked for (80) reads $($s.fov)" }
  $null = Tool cmd --pid $b.id fly to 10 0 0
  $r = Tool cmd --pid $b.id film key
  Check 'film: a second key on its own frame' ($r.code -eq 0 -and "$($r.json.keys)" -eq '0 60' -and $r.json.playhead -eq 60)
  $r = Tool cmd --pid $b.id film playhead 30
  $s = FlyStateWhen $b.id { param($f) [math]::Abs($f.x - 5) -lt 0.01 -and [math]::Abs($f.fov - 60) -lt 0.5 }
  if ([math]::Abs($s.x - 5) -ge 0.01 -or [math]::Abs($s.fov - 60) -ge 0.5) { Write-Host "  halfway: x $($s.x), y $($s.y), fov $($s.fov)" }
  Check 'film: halfway between two keys the camera is halfway' ($r.code -eq 0 -and [math]::Abs($s.x - 5) -lt 0.01 -and
    [math]::Abs($s.y) -lt 0.01 -and [math]::Abs($s.fov - 60) -lt 0.5)
  Check 'film: the host''s transform follows the playhead' ([BitConverter]::ToSingle([byte[]]((Bytes $b.id (Offset $b.camera 0x30) 4) -split '(..)' -ne '' | ForEach-Object { [Convert]::ToByte($_, 16) }), 0) -gt 4.99)
  # How the camera comes to a key and leaves it. Come to at rest, the camera is past halfway
  # there at half time; held, the view stays on the key until the next one's time.
  $r = Tool cmd --pid $b.id film ease 60 ease
  Check 'film ease: a key takes an ease by its name' ($r.code -eq 0 -and "$($r.json.eases)" -eq 'smooth ease')
  $s = FlyStateWhen $b.id { param($f) $f.x -gt 6.3 -and $f.x -lt 6.8 }
  if (-not ($s.x -gt 6.3 -and $s.x -lt 6.8)) { Write-Host "  eased: x $($s.x), y $($s.y)" }
  Check 'film ease: come to at rest, the camera is past halfway at half time' ($s.x -gt 6.3 -and $s.x -lt 6.8 -and
    [math]::Abs($s.y) -lt 0.01)
  $r = Tool cmd --pid $b.id film ease 0 hold
  $s = FlyStateWhen $b.id { param($f) [math]::Abs($f.x) -lt 0.01 }
  Check 'film ease: a held key keeps its view until the next one' ($r.code -eq 0 -and "$($r.json.eases)" -eq 'hold ease' -and
    [math]::Abs($s.x) -lt 0.01)
  $r = Tool cmd --pid $b.id film ease 7 ease
  Check 'film ease: no key at that frame is an error' ($r.code -ne 0 -and "$($r.json.error)" -match 'no key')
  $r = Tool cmd --pid $b.id film ease 0 bouncy
  Check 'film ease: an ease it does not know is an error' ($r.code -ne 0 -and "$($r.json.error)" -match 'not an ease')
  $null = Tool cmd --pid $b.id film ease 0 smooth
  $r = Tool cmd --pid $b.id film ease 60 smooth
  $s = FlyStateWhen $b.id { param($f) [math]::Abs($f.x - 5) -lt 0.01 }
  Check 'film ease: smooth again, the camera is halfway again' ($r.code -eq 0 -and "$($r.json.eases)" -eq 'smooth smooth' -and
    [math]::Abs($s.x - 5) -lt 0.01)
  # N's work by command: the film plays and pauses where it is, and the world is left alone. The
  # stand-in has no world, which N needed until then.
  $r = Tool cmd --pid $b.id film pause
  Check 'film pause: plays the film, with no world to freeze' ($r.code -eq 0 -and $r.json.playing -eq $true)
  $r = Tool cmd --pid $b.id film pause
  Check 'film pause: again pauses it' ($r.code -eq 0 -and $r.json.playing -eq $false)
  $r = Tool cmd --pid $b.id film move 60 30
  Check 'film: a key can be moved' ($r.code -eq 0 -and "$($r.json.keys)" -eq '0 30')
  $r = Tool cmd --pid $b.id film move 5 6
  Check 'film: no key to move is an error' ($r.code -ne 0 -and $r.json.ok -eq $false)
  $r = Tool cmd --pid $b.id film length 20
  Check 'film: cannot end before its last key' ($r.code -ne 0 -and $r.json.ok -eq $false)
  $r = Tool cmd --pid $b.id film length 40
  Check 'film: its length can be set' ($r.code -eq 0 -and $r.json.length -eq 40)
  $r = Tool cmd --pid $b.id film play cinematic
  Check 'film: two keys are not a cinematic yet' ($r.code -ne 0 -and $r.json.ok -eq $false)
  $null = Tool cmd --pid $b.id film playhead 15
  $null = FlyStateWhen $b.id { param($f) [math]::Abs($f.x - 5) -lt 0.01 }
  $r = Tool cmd --pid $b.id film key
  Check 'film: on a frame without a key, the key goes there' ($r.code -eq 0 -and "$($r.json.keys)" -eq '0 15 30' -and
    $r.json.playhead -eq 15)
  # At a quarter of the speed, so the cinematic (half a second at 60 frames a second) is still under
  # way after the three calls of bf6d below: on a busy machine each takes a few hundred ms, and the
  # gate of 2026-12-09 read the camera after the film had ended. Back to full speed for its end.
  $null = Tool cmd --pid $b.id film speed 0.25
  $r = Tool cmd --pid $b.id film play cinematic
  Check 'film: the cinematic plays from the first key' ($r.code -eq 0 -and $r.json.playing -eq $true -and $r.json.playhead -eq 0)
  $null = ReadWhen { (Tool cmd --pid $b.id film state).json } { param($p) $p.time -gt 3 }
  $s = (Tool cmd --pid $b.id fly state).json
  $p = (Tool cmd --pid $b.id film state).json
  if (-not ($p.playing -eq $true -and $s.x -gt 0.1 -and $s.x -lt 9.9)) { Write-Host "  playing: playing $($p.playing), time $($p.time), x $($s.x)" }
  Check 'film: playing, the camera moves along on its own' ($p.playing -eq $true -and $s.x -gt 0.1 -and $s.x -lt 9.9)
  $null = Tool cmd --pid $b.id film speed 1
  $deadline = (Get-Date).AddSeconds(5)
  do {
    Start-Sleep -Milliseconds 50
    $p = (Tool cmd --pid $b.id film state).json
  } while ($p.playing -and (Get-Date) -lt $deadline)
  $s = FlyStateWhen $b.id { param($f) (Near $f.x 10) -and [math]::Abs($f.fov - 80) -lt 0.01 }
  if (-not ($p.playhead -eq 30 -and (Near $s.x 10) -and [math]::Abs($s.fov - 80) -lt 0.01)) { Write-Host "  cinematic: playing $($p.playing), playhead $($p.playhead), x $($s.x), fov $($s.fov)" }
  Check 'film: the cinematic ends on the last key, before the end of the film' ($p.playing -eq $false -and $p.playhead -eq 30 -and
    (Near $s.x 10) -and (Near $s.y 0) -and [math]::Abs($s.fov - 80) -lt 0.01)
  # The director's own camera: the playhead leaves it where it is; a film that plays carries it
  # along and brings it back where it was when it stops.
  $r = Tool cmd --pid $b.id film view free
  $null = Tool cmd --pid $b.id fly to 3 2 1
  $s = FlyStateWhen $b.id { param($f) (Near $f.x 3) -and (Near $f.y 2) }
  $null = Tool cmd --pid $b.id film playhead 15
  Start-Sleep -Milliseconds 300
  $s = (Tool cmd --pid $b.id fly state).json
  Check 'film view free: moving the playhead leaves the camera where it is' ($r.json.view -eq 'free' -and (Near $s.x 3) -and
    (Near $s.y 2) -and (Near $s.z 1))
  # A key dropped while the film plays leaves it playing. Slowed so the playhead is well clear of
  # the keys at 0, 15 and 30; taken away again so the cinematic below keeps its keys.
  $null = Tool cmd --pid $b.id film speed 0.25
  $null = Tool cmd --pid $b.id film playhead 2
  $null = Tool cmd --pid $b.id film pause
  $r = Tool cmd --pid $b.id film key
  $keyed = [int]$r.json.playhead
  if (-not ($r.json.playing -eq $true)) { Write-Host "  key while playing: playing $($r.json.playing), keys $($r.json.keys)" }
  Check 'film: a key dropped while the film plays, the film plays on' ($r.code -eq 0 -and $r.json.playing -eq $true -and
    @("$($r.json.keys)" -split ' ').Count -eq 4)
  $null = Tool cmd --pid $b.id film stop
  $null = Tool cmd --pid $b.id film unkey $keyed
  $r = Tool cmd --pid $b.id film speed 1
  Check 'film: the key dropped while playing is taken away again' ("$($r.json.keys)" -eq '0 15 30')
  # N in the director's own view: the film plays and the camera stays where the director put it;
  # only Play cinematic flies it. At a quarter of the speed, so the film (two thirds of a second) is
  # still playing when it is paused.
  $null = Tool cmd --pid $b.id film speed 0.25
  $null = Tool cmd --pid $b.id film playhead 0
  $r = Tool cmd --pid $b.id film pause
  Start-Sleep -Milliseconds 300
  $s = (Tool cmd --pid $b.id fly state).json
  $p = (Tool cmd --pid $b.id film state).json
  Check 'film pause in the free view: the film plays, the camera stays where it is' ($r.json.playing -eq $true -and
    $r.json.cinematic -eq $false -and $p.time -gt 1 -and (Near $s.x 3) -and (Near $s.y 2) -and (Near $s.z 1))
  $r = Tool cmd --pid $b.id film pause
  Check 'film pause: a paused film says so' ($r.json.playing -eq $false -and $r.json.paused -eq $true)
  $null = Tool cmd --pid $b.id film stop
  $null = Tool cmd --pid $b.id film playhead 15
  # The free view is restored at the last key. Give the half-second path ten seconds and
  # observe the flight itself, so a slow command between two reads can't miss the whole path.
  $null = Tool cmd --pid $b.id film speed 0.05
  $r = Tool cmd --pid $b.id film play cinematic
  $inFlight = { param($f) $f.x -gt 0.05 -and $f.x -lt 9.95 -and (Near $f.y 0) }
  $s = FlyStateWhen $b.id $inFlight
  Check 'film view free: a playing film carries the camera along' ($r.code -eq 0 -and $r.json.cinematic -eq $true -and
    $r.json.playhead -eq 0 -and (& $inFlight $s))
  $null = Tool cmd --pid $b.id film speed 1
  $deadline = (Get-Date).AddSeconds(5)
  do {
    Start-Sleep -Milliseconds 50
    $p = (Tool cmd --pid $b.id film state).json
  } while ($p.playing -and (Get-Date) -lt $deadline)
  $s = FlyStateWhen $b.id { param($f) (Near $f.x 3) -and (Near $f.y 2) }
  Check 'film view free: when it stops the camera is back where it was' ($p.playing -eq $false -and (Near $s.x 3) -and
    (Near $s.y 2) -and (Near $s.z 1))
  # The playback speed: the film's clock runs at it.
  $r = Tool cmd --pid $b.id film speed 0.25
  Check 'film speed: takes a speed' ($r.code -eq 0 -and [math]::Abs($r.json.speed - 0.25) -lt 0.001)
  $null = Tool cmd --pid $b.id film playhead 0
  $null = Tool cmd --pid $b.id film play
  $began = Get-Date
  Start-Sleep -Milliseconds 400
  $p = (Tool cmd --pid $b.id film state).json
  $seconds = ((Get-Date) - $began).TotalSeconds
  $null = Tool cmd --pid $b.id film stop
  if (-not ($p.time -gt 2 -and $p.time -lt 60 * 0.25 * $seconds + 3)) { Write-Host "  speed: time $($p.time) after $seconds s" }
  Check 'film speed: a quarter of the speed moves a quarter as far' ($p.time -gt 2 -and $p.time -lt 60 * 0.25 * $seconds + 3)
  $r = Tool cmd --pid $b.id film speed 0
  Check 'film speed: 0 is not a speed (freezing is the World page''s)' ($r.code -ne 0 -and $r.json.ok -eq $false)
  $r = Tool cmd --pid $b.id film speed 1
  $r = Tool cmd --pid $b.id film view camera
  $r = Tool cmd --pid $b.id film unkey 15
  Check 'film: a key can be taken away by its frame' ($r.code -eq 0 -and "$($r.json.keys)" -eq '0 30')
  $r = Tool cmd --pid $b.id film unkey
  $r = Tool cmd --pid $b.id film unkey
  Check 'film: and the last one without' ($r.code -eq 0 -and "$($r.json.keys)" -eq '')
  $r = Tool cmd --pid $b.id film unkey
  Check 'film: no key to take away is an error' ($r.code -ne 0 -and $r.json.ok -eq $false)
  $r = Tool cmd --pid $b.id film playhead 40
  Check 'film: a playhead past the end is an error' ($r.code -ne 0 -and $r.json.ok -eq $false)
  $r = Tool cmd --pid $b.id film sideways
  Check 'film: an unknown word is an error' ($r.code -ne 0 -and $r.json.ok -eq $false)

  # Cameras that work with an actor (core/camera_rig.h), from the film's own plan of him. The stand-in
  # has no soldiers: `film actor` gives the film one on a mark, whom the game would never make.
  $null = Tool cmd --pid $b.id film clear
  $r = Tool cmd --pid $b.id film actor 0 0 -10 0
  $actor = [int]$r.json.item
  Check 'film actor: an actor on a mark, without a soldier' ($r.code -eq 0 -and $actor -gt 0)
  # A vehicle's drives (core/drive_plan.h): the stand-in has no vehicle kinds, so the keeper never runs,
  # but the film's commands answer, and refuse what is no vehicle's drive, as they do in the game.
  $r = Tool cmd --pid $b.id film drive list 999
  Check 'film drive list: no vehicle 999 in the film' ($r.code -ne 0 -and "$($r.json.error)" -match 'no vehicle 999')
  $r = Tool cmd --pid $b.id film drive add $actor 0 0 0 0 1 0 1
  Check 'film drive add: an actor is not a vehicle' ($r.code -ne 0 -and "$($r.json.error)" -match 'not a vehicle')
  $r = Tool cmd --pid $b.id film drive speed 999 0 5
  Check 'film drive speed: no drive of a vehicle the film does not have' ($r.code -ne 0 -and "$($r.json.error)" -match 'no vehicle 999')
  $r = Tool cmd --pid $b.id film drive at $actor 10
  Check 'film drive at: an actor has no track' ($r.code -ne 0 -and "$($r.json.error)" -match 'not a vehicle')
  $r = Tool cmd --pid $b.id film drive clashes
  Check 'film drive clashes: none in a film without vehicles' ($r.code -eq 0 -and @($r.json.clashes).Count -eq 0 -and
    @($r.json.warnings).Count -eq 0)
  $r = Tool cmd --pid $b.id film drive sideways 1
  Check 'film drive: an unknown word is a usage error' ($r.code -ne 0 -and "$($r.json.error)" -match 'usage: film drive')
  $r = Tool cmd --pid $b.id vehicle drive state
  Check 'vehicle drive state: not supported in another program, gliding and tilting by default' ($r.code -eq 0 -and
    $r.json.supported -eq $false -and $r.json.glide -eq $true -and $r.json.tilt -eq $true -and @($r.json.movers).Count -eq 0)
  $r = Tool cmd --pid $b.id vehicle drive tilt off
  Check 'vehicle drive tilt off: upright from now on' ($r.code -eq 0 -and $r.json.tilt -eq $false)
  $r = Tool cmd --pid $b.id vehicle drive tilt on
  Check 'vehicle drive tilt on: leaning again' ($r.code -eq 0 -and $r.json.tilt -eq $true)
  $r = Tool cmd --pid $b.id vehicle drive glide off
  Check 'vehicle drive glide off: the keeper''s passes only' ($r.code -eq 0 -and $r.json.glide -eq $false)
  $r = Tool cmd --pid $b.id vehicle drive glide on
  Check 'vehicle drive glide on: gliding again' ($r.code -eq 0 -and $r.json.glide -eq $true)
  $r = Tool cmd --pid $b.id vehicle drive tilt sideways
  Check 'vehicle drive: an unknown word is a usage error' ($r.code -ne 0 -and "$($r.json.error)" -match 'usage: vehicle drive')
  $r = Tool cmd --pid $b.id film rig
  Check 'film rig: a camera is its own at first, and sees nothing without keys' ($r.code -eq 0 -and $r.json.rig -eq 'own' -and
    $r.json.subject -eq 0 -and $r.json.seen -eq $false)
  $r = Tool cmd --pid $b.id film rig watch
  Check 'film rig: watching needs an actor' ($r.code -ne 0 -and "$($r.json.error)" -match 'actor')
  $r = Tool cmd --pid $b.id film rig watch 999
  Check 'film rig: an actor the film does not have is an error' ($r.code -ne 0 -and "$($r.json.error)" -match 'no actor')
  $r = Tool cmd --pid $b.id film rig orbit $actor
  Check 'film rig: a way it does not know is an error' ($r.code -ne 0 -and "$($r.json.error)" -match 'usage')
  # Two keys looking straight at his chest (1.2 m over his mark at 0 0 -10): from 4 1.2 0 and from
  # -4 1.2 -4. Halfway the camera's own path looks 0.1 rad off him; watching him it looks right at him.
  $null = Tool cmd --pid $b.id film view camera
  $null = Tool cmd --pid $b.id film playhead 0
  $null = Tool cmd --pid $b.id fly to 4 1.2 0 0.380506 0 0
  $s = FlyStateWhen $b.id { param($f) Near $f.x 4 }
  $null = Tool cmd --pid $b.id film key
  $null = Tool cmd --pid $b.id film playhead 60
  Start-Sleep -Milliseconds 150
  $null = Tool cmd --pid $b.id fly to -4 1.2 -4 -0.588003 0 0
  $s = FlyStateWhen $b.id { param($f) Near $f.x -4 }
  $r = Tool cmd --pid $b.id film key
  Check 'film rig: two keys looking at him' ($r.code -eq 0 -and "$($r.json.keys)" -eq '0 60')
  $null = Tool cmd --pid $b.id film playhead 30
  $own = FlyStateWhen $b.id { param($f) [math]::Abs($f.x) -lt 0.01 -and [math]::Abs($f.z + 2) -lt 0.01 }
  $r = Tool cmd --pid $b.id film rig watch $actor
  Check 'film rig watch: watches him, its keys marked where he stands' ($r.code -eq 0 -and $r.json.rig -eq 'watch' -and
    $r.json.subject -eq $actor -and $r.json.anchored -eq 2 -and $r.json.known -eq $true -and $r.json.planned -eq $true)
  $s = FlyStateWhen $b.id { param($f) [math]::Abs($f.yaw) -lt 0.002 }
  if (-not ([math]::Abs($s.yaw) -lt 0.002)) { Write-Host "  watch: own path yaw $($own.yaw), watching $($s.yaw) at x $($s.x) z $($s.z)" }
  Check 'film rig watch: halfway it flies its own path and turns to him' ([math]::Abs($own.yaw + 0.1037) -lt 0.01 -and
    [math]::Abs($s.yaw) -lt 0.002 -and [math]::Abs($s.x) -lt 0.01 -and [math]::Abs($s.z + 2) -lt 0.01 -and [math]::Abs($s.pitch) -lt 0.002)
  $v = (Tool cmd --pid $b.id film rig at 30 video).json
  Check 'film rig at: a video sees what the editor sees' ($v.plan -eq 'video' -and $v.planned -eq $true -and $v.seen -eq $true -and
    [math]::Abs($v.yaw - $s.yaw) -lt 0.002 -and [math]::Abs($v.position[0] - $s.x) -lt 0.01)
  # His mark moved after the keys were set: on its first key it still has him in the middle.
  $null = Tool cmd --pid $b.id actor mark $actor 3 0 -10
  $null = Tool cmd --pid $b.id film playhead 0
  $s = FlyStateWhen $b.id { param($f) [math]::Abs($f.yaw - 0.0997) -lt 0.002 }
  Check 'film rig watch: his mark moved, the key keeps him framed' ((Near $s.x 4) -and [math]::Abs($s.yaw - 0.0997) -lt 0.002)
  # Riding with him: the key's place and look kept to his, where he stood when it was set.
  $r = Tool cmd --pid $b.id film rig follow
  $s = FlyStateWhen $b.id { param($f) [math]::Abs($f.x - 7) -lt 0.01 }
  Check 'film rig follow: rides with him, the key kept to his new mark' ($r.code -eq 0 -and $r.json.rig -eq 'follow' -and
    $r.json.subject -eq $actor -and [math]::Abs($s.x - 7) -lt 0.01 -and [math]::Abs($s.z) -lt 0.01 -and [math]::Abs($s.yaw - 0.3805) -lt 0.002)
  $null = Tool cmd --pid $b.id actor face $actor 90
  $s = FlyStateWhen $b.id { param($f) [math]::Abs($f.x - 13) -lt 0.01 }
  Check 'film rig follow: he turns a quarter, the camera goes round with him' ([math]::Abs($s.x - 13) -lt 0.01 -and
    [math]::Abs($s.z + 14) -lt 0.01 -and [math]::Abs($s.yaw - 1.9513) -lt 0.002)
  # Through his eyes: head height over his mark, a little ahead of it, the key's look turned with him.
  $r = Tool cmd --pid $b.id film rig eyes
  $s = FlyStateWhen $b.id { param($f) [math]::Abs($f.y - 1.62) -lt 0.01 }
  Check 'film rig eyes: sees from his head' ($r.code -eq 0 -and $r.json.rig -eq 'eyes' -and [math]::Abs($s.x - 2.85) -lt 0.01 -and
    [math]::Abs($s.y - 1.62) -lt 0.01 -and [math]::Abs($s.z + 10) -lt 0.01 -and [math]::Abs($s.yaw - 1.9513) -lt 0.002)
  # Its own again: back on its path, the actor kept for later.
  $r = Tool cmd --pid $b.id film rig own
  $s = FlyStateWhen $b.id { param($f) Near $f.x 4 }
  Check 'film rig own: back on its own path' ($r.code -eq 0 -and $r.json.rig -eq 'own' -and $r.json.subject -eq $actor -and
    (Near $s.x 4) -and (Near $s.z 0) -and [math]::Abs($s.yaw - 0.3805) -lt 0.002)
  $null = Tool cmd --pid $b.id film clear
  $null = Tool cmd --pid $b.id film view camera

  # Drives on a film of vehicles (core/drive_plan.h). The stand-in cannot make a vehicle, so the film is
  # put where a swap leaves one for the next plugin (core/film_carry.h): a tank with a drive 40 m ahead,
  # a helicopter and a gun without one, and far off a second tank whose way a still Marauder blocks, past
  # an actor. Nothing of the ground is read here: heights are the points' own (profiled false).
  $kitRoot = 'Game/GlacierSP/Gameplay/Hardware/Vehicles/CustomazationAssets/'
  $plantedFilm = '{"format":"bf6-director-film","version":1,"fps":60,"shots":[{"id":1,"name":"Shot 1","length":120,"items":[' +
    '{"id":1,"kind":"camera","name":"Camera 1"},' +
    '{"id":2,"kind":"vehicle","name":"Tank 1","kit":"' + $kitRoot + 'CombatGround/Vehicle_Abrams_SP","position":[0,0,0],"heading":0,' +
    '"drives":[{"start":30,"points":[[0,0,-40]],"curve":0.6,"speed":0,"rolling_start":false,"rolling_end":false}]},' +
    '{"id":3,"kind":"vehicle","name":"Heli 1","kit":"' + $kitRoot + 'TransportAir/Vehicle_UH60_SP","position":[200,30,0],"heading":0},' +
    '{"id":4,"kind":"vehicle","name":"Gun 1","kit":"' + $kitRoot + 'Stationary/Vehicle_M2MG_SP","position":[-200,0,0],"heading":0},' +
    '{"id":6,"kind":"vehicle","name":"Tank 2","kit":"' + $kitRoot + 'CombatGround/Vehicle_Abrams_SP","position":[100,0,0],"heading":0,' +
    '"drives":[{"start":0,"points":[[100,0,-40]],"curve":0.6,"speed":0,"rolling_start":false,"rolling_end":false}]},' +
    '{"id":7,"kind":"vehicle","name":"Marauder 1","kit":"' + $kitRoot + 'CombatGround/Vehicle_Marauder_SP","position":[100,0,-25],"heading":0},' +
    '{"id":8,"kind":"actor","name":"Actor 1","position":[100,0,-10],"marked":true,"heading":0}]}]}'
  $carriedB = Join-Path ([Environment]::GetFolderPath('MyDocuments')) ("BF6 Director\carried-film-{0}.json" -f $b.id)
  New-Item -ItemType Directory -Force -Path (Split-Path $carriedB) | Out-Null
  $written = [DateTimeOffset]::UtcNow.ToUnixTimeSeconds() - 1
  [IO.File]::WriteAllText($carriedB, "written $written`n$plantedFilm", (New-Object Text.UTF8Encoding $false))
  $r = ReadWhen { Tool cmd --pid $b.id film drive list 2 } { param($x) $x.code -eq 0 } 4
  $d = @($r.json.drives)
  Check 'film drive list: a carried film brings its vehicles'' drives' ($r.code -eq 0 -and $r.json.mover -eq 'ground' -and $d.Count -eq 1 -and
    -not (Test-Path -LiteralPath $carriedB))
  # 40 m from a stand to a stand at a tank's 8 m/s, gathering 1.5 and losing 3 m/s a second: 8/3 + 40/8 + 8/6 = 9 s.
  Check 'film drive list: a tank''s 40 m take 9 s, 540 frames from frame 30' ($d.Count -eq 1 -and $d[0].start -eq 30 -and
    $d[0].frames -eq 540 -and [math]::Abs($d[0].metres - 40) -lt 0.05 -and [math]::Abs($d[0].seconds - 9) -lt 0.01 -and
    [math]::Abs($d[0].speed - 8) -lt 0.001 -and $d[0].asked -eq 0 -and $r.json.profiled -eq $false)
  if ($d.Count -ge 1 -and -not ($d[0].frames -eq 540)) { Write-Host "  drive: $($r.raw)" }
  $a0 = (Tool cmd --pid $b.id film drive at 2 0).json
  $a1 = (Tool cmd --pid $b.id film drive at 2 150).json
  $a2 = (Tool cmd --pid $b.id film drive at 2 300).json
  $a3 = (Tool cmd --pid $b.id film drive at 2 570).json
  Check 'film drive at: on its mark before the drive, its rest over the ground' ($a0.track -eq $true -and $a0.drive -eq -1 -and
    [math]::Abs($a0.x) -lt 0.001 -and [math]::Abs($a0.y - 0.08) -lt 0.001 -and [math]::Abs($a0.z) -lt 0.001)
  Check 'film drive at: along the drive, ahead and never back' ($a1.drive -eq 0 -and $a2.drive -eq 0 -and $a1.z -lt -0.01 -and
    $a2.z -lt $a1.z -and $a2.z -gt -40 -and [math]::Abs($a2.x) -lt 0.01 -and [math]::Abs($a2.heading) -lt 0.1)
  Check 'film drive at: at the end where its point is' ($a3.drive -eq -1 -and [math]::Abs($a3.z + 40) -lt 0.01 -and [math]::Abs($a3.x) -lt 0.01)
  # An Explode cue (core/vehicle_cue.h): kept in order, one to a frame, refused for what is no vehicle. The stand-in
  # makes no vehicle, so nothing is wrecked here; the keeper's side is checked in the game (tools/live/t_cues.py).
  $r = Tool cmd --pid $b.id film vehicle cue 3 explode 90
  $h = @($r.json.vehicles | Where-Object { $_.item -eq 3 })[0]
  Check 'film vehicle cue: an explosion on the helicopter at frame 90' ($r.code -eq 0 -and @($h.cues).Count -eq 1 -and $h.cues[0].frame -eq 90 -and
    $h.cues[0].kind -eq 'explode' -and $h.wrecked -eq $false)
  $r = Tool cmd --pid $b.id film vehicle cue 3 explode 40
  $r = Tool cmd --pid $b.id film vehicle cue 3 explode 90
  $h = @($r.json.vehicles | Where-Object { $_.item -eq 3 })[0]
  Check 'film vehicle cue: in order of frame, one to a frame' ($r.code -eq 0 -and @($h.cues).Count -eq 2 -and $h.cues[0].frame -eq 40 -and $h.cues[1].frame -eq 90)
  $r = Tool cmd --pid $b.id film vehicle cue 8 explode 10
  Check 'film vehicle cue: an actor is no vehicle' ($r.code -ne 0 -and "$($r.json.error)" -match 'no vehicle 8')
  $r = Tool cmd --pid $b.id film vehicle cue 3 explode -5
  Check 'film vehicle cue: before frame 0 is refused' ($r.code -ne 0)
  $r = Tool cmd --pid $b.id film vehicle cue 3 sink 10
  Check 'film vehicle cue: another kind is a usage error' ($r.code -ne 0 -and "$($r.json.error)" -match 'usage: film vehicle')
  $r = Tool cmd --pid $b.id film vehicle uncue 3 77
  Check 'film vehicle uncue: a frame with none is refused' ($r.code -ne 0 -and "$($r.json.error)" -match 'no cue at frame 77')
  $r = Tool cmd --pid $b.id film vehicle uncue 3 40
  $h = @($r.json.vehicles | Where-Object { $_.item -eq 3 })[0]
  Check 'film vehicle uncue: takes one away' ($r.code -eq 0 -and @($h.cues).Count -eq 1 -and $h.cues[0].frame -eq 90)
  $r = Tool cmd --pid $b.id film vehicle uncue 3 90
  Check 'film vehicle uncue: and the last' ($r.code -eq 0 -and @((@($r.json.vehicles | Where-Object { $_.item -eq 3 })[0]).cues).Count -eq 0)
  $r = Tool cmd --pid $b.id film drive at 3 50
  Check 'film drive at: a vehicle without drives stands on its mark' ($r.code -eq 0 -and $r.json.track -eq $false -and
    [math]::Abs($r.json.x - 200) -lt 0.001 -and [math]::Abs($r.json.y - 30.08) -lt 0.001)
  $r = Tool cmd --pid $b.id film drive add 4 0 -200 0 -10
  Check 'film drive add: a gun stays where it is put' ($r.code -ne 0 -and "$($r.json.error)" -match 'gun stays')
  $r = Tool cmd --pid $b.id film drive speed 2 1 5
  Check 'film drive speed: no such drive' ($r.code -ne 0 -and "$($r.json.error)" -match 'no such drive')
  $r = Tool cmd --pid $b.id film drive speed 2 0 30
  Check 'film drive speed: past a tank''s fastest is refused' ($r.code -ne 0 -and "$($r.json.error)" -match '19')
  $r = Tool cmd --pid $b.id film drive seconds 2 0 18
  $d = @($r.json.drives)
  $len = (Tool cmd --pid $b.id film state).json.length
  Check 'film drive seconds: the speed that makes it last 18 s, the film made long enough' ($r.code -eq 0 -and $d.Count -eq 1 -and
    [math]::Abs($d[0].seconds - 18) -lt 0.05 -and $d[0].speed -lt 8 -and $d[0].speed -ge 1 -and $len -ge ($d[0].start + $d[0].frames))
  $r = Tool cmd --pid $b.id film drive speed 2 0 0
  Check 'film drive speed 0: its kind''s own again' ($r.code -eq 0 -and [math]::Abs(@($r.json.drives)[0].seconds - 9) -lt 0.01)
  $r = Tool cmd --pid $b.id film drive add 2 600 0 0 -80
  $d = @($r.json.drives)
  Check 'film drive add: a second drive sets off where the first left it' ($r.code -eq 0 -and $d.Count -eq 2 -and $d[1].start -eq 600 -and
    $d[1].frames -eq 540 -and [math]::Abs($d[1].metres - 40) -lt 0.05)
  $r = Tool cmd --pid $b.id film drive start 2 1 100
  Check 'film drive start: drives never overlap' ($r.code -eq 0 -and @($r.json.drives)[1].start -eq 570)
  $r = Tool cmd --pid $b.id film drive curve 2 1 2
  Check 'film drive curve: past 1 is refused' ($r.code -ne 0)
  $r = Tool cmd --pid $b.id film drive curve 2 1 0.3
  Check 'film drive curve: rounder or sharper corners' ($r.code -eq 0 -and [math]::Abs(@($r.json.drives)[1].curve - 0.3) -lt 0.001)
  $r = Tool cmd --pid $b.id film drive rolling 2 1 end on
  Check 'film drive rolling: still at speed as it ends, so sooner over' ($r.code -eq 0 -and @($r.json.drives)[1].rolling_end -eq $true -and
    @($r.json.drives)[1].seconds -lt 9)
  $r = Tool cmd --pid $b.id film drive lift 2 0 5
  Check 'film drive lift: only a flight is lifted' ($r.code -ne 0 -and "$($r.json.error)" -match 'flight')
  $r = Tool cmd --pid $b.id film drive remove 2 1
  Check 'film drive remove: the vehicle keeps its other drives' ($r.code -eq 0 -and @($r.json.drives).Count -eq 1)
  $r = Tool cmd --pid $b.id film drive remove 2 5
  Check 'film drive remove: no such drive' ($r.code -ne 0 -and "$($r.json.error)" -match 'no such drive')
  $r = Tool cmd --pid $b.id film drive points 2 0 0 0 -60
  Check 'film drive points: a new way, its length with it' ($r.code -eq 0 -and [math]::Abs(@($r.json.drives)[0].metres - 60) -lt 0.05)
  # A drive taken by hand (Drive::take): samples [seconds, x, y, z, heading] as `record` takes them.
  $takeFile = Join-Path $scratch 'drive take.json'
  $samples = @(0..40 | ForEach-Object { '[{0},0,0,{1},0]' -f ($_ * 0.1), (-60 - 2 * $_ * 0.1) })
  [IO.File]::WriteAllText($takeFile, '[' + ($samples -join ',') + ']', (New-Object Text.UTF8Encoding $false))
  $r = Tool cmd --pid $b.id film drive take 2 1500 $takeFile
  $taken = @(@($r.json.drives) | Where-Object { $_.take -ne '' })
  Check 'film drive take: a drive taken by hand, after the drawn one' ($r.code -eq 0 -and @($r.json.drives).Count -eq 2 -and
    $taken.Count -eq 1 -and $taken[0].take -match 'Drive take' -and $taken[0].take_keys -ge 2 -and $taken[0].start -eq 1500)
  Remove-Item -LiteralPath $takeFile -ErrorAction SilentlyContinue
  # A flight: lifted, and banked into its corner unless vehicles are kept upright.
  $r = Tool cmd --pid $b.id film drive add 3 0 200 30 -60 260 30 -60
  $r = Tool cmd --pid $b.id film drive lift 3 0 5
  $h = @($r.json.drives)
  Check 'film drive lift: a flight''s points 5 m higher' ($r.code -eq 0 -and $r.json.mover -eq 'air' -and $h.Count -eq 1 -and
    [math]::Abs($h[0].points[0][1] - 35) -lt 0.001 -and [math]::Abs($h[0].points[1][1] - 35) -lt 0.001)
  $frames = if ($h.Count -eq 1) { @(1..11 | ForEach-Object { [int]($h[0].start + $h[0].frames * $_ / 12) }) } else { @() }
  $bankOn = @($frames | ForEach-Object { [math]::Abs((Tool cmd --pid $b.id film drive at 3 $_).json.bank) }) | Measure-Object -Maximum
  $null = Tool cmd --pid $b.id vehicle drive tilt off
  $upright = @($frames | ForEach-Object { (Tool cmd --pid $b.id film drive at 3 $_).json })
  $null = Tool cmd --pid $b.id vehicle drive tilt on
  Check 'film drive at: a flight banks into its corner' ($bankOn.Maximum -gt 3)
  Check 'vehicle drive tilt off: every pose upright' ($upright.Count -eq 11 -and
    @($upright | Where-Object { [math]::Abs($_.bank) -gt 0.0001 -or [math]::Abs($_.pitch) -gt 0.0001 -or
      [math]::Abs($_.rotation[0]) -gt 0.0001 -or [math]::Abs($_.rotation[2]) -gt 0.0001 }).Count -eq 0)
  # The second tank holds where it was last clear of the Marauder, and the actor it passes is told of.
  $r = Tool cmd --pid $b.id film drive clashes
  $clash = @(@($r.json.clashes) | Where-Object { $_.item -eq 6 })
  $warned = @(@($r.json.warnings) | Where-Object { $_.item -eq 6 -and $_.actor -eq 8 })
  Check 'film drive clashes: the tank holds short of the Marauder' ($r.code -eq 0 -and $clash.Count -eq 1 -and $clash[0].blocker -eq 7 -and
    $clash[0].still -eq $false -and $clash[0].frame -gt 0)
  Check 'film drive clashes: the actor in its way is told of, not held' ($warned.Count -ge 1)
  $r = Tool cmd --pid $b.id film drive at 6 2000
  Check 'film drive at: held where it was clear' ($r.code -eq 0 -and $r.json.held -eq $true -and $r.json.z -gt -22 -and $r.json.z -lt -5)
  $r = Tool cmd --pid $b.id vehicle drive state
  Check 'vehicle drive state: no ground read and no mover held in another program' ($r.code -eq 0 -and $r.json.reading -eq $false -and
    $r.json.profiles -eq 0 -and @($r.json.movers).Count -eq 0)
  $null = Tool cmd --pid $b.id film clear
  Remove-Item -LiteralPath $carriedB -ErrorAction SilentlyContinue

  # What the editor's pages change, by name. Outside the game only the camera's own reach.
  $r = Tool cmd --pid $b.id look state
  $fov = @($r.json.knobs | Where-Object { $_.name -eq 'fov' })[0]
  $brightness = @($r.json.knobs | Where-Object { $_.name -eq 'brightness' })[0]
  Check 'look: lists what the pages change' ($r.code -eq 0 -and @($r.json.knobs).Count -ge 15 -and $fov.reached -eq $true -and
    $brightness.reached -eq $false)
  $r = Tool cmd --pid $b.id look set fov 50
  $null = FlyStateWhen $b.id { param($f) [math]::Abs($f.fov - 50) -lt 0.01 }
  Check 'look: sets the lens' ($r.code -eq 0 -and [math]::Abs((Tool cmd --pid $b.id fly state).json.fov - 50) -lt 0.01)
  $r = Tool cmd --pid $b.id look set brightness 1.2
  Check 'look: a setting the host does not have is an error' ($r.code -ne 0 -and "$($r.json.error)" -match 'reached')
  $r = Tool cmd --pid $b.id look set sparkle 1
  Check 'look: an unknown name is an error' ($r.code -ne 0 -and "$($r.json.error)" -match 'no such')
  $r = Tool cmd --pid $b.id look set canvas 1
  Check 'look: the blank canvas is out of reach outside the game' ($r.code -ne 0 -and "$($r.json.error)" -match 'reached')
  # The tone curve, the lens, the sky, the other soldiers and the person's own soldier are the
  # game's own: out of reach here, and listed as such.
  $r = Tool cmd --pid $b.id look state
  $new = @($r.json.knobs | Where-Object { $_.name -in @('tone', 'lens', 'sky', 'soldiers', 'own-soldier') })
  Check 'look: lists the tone, lens, sky, soldiers and own soldier, out of reach here' ($r.code -eq 0 -and $new.Count -eq 5 -and
    @($new | Where-Object { $_.reached -ne $false }).Count -eq 0)
  $unreached = 0
  foreach ($pair in @(@('tone', '3'), @('lens', '0'), @('sky', '0'), @('soldiers', '0'), @('own-soldier', '1'))) {
    $r = Tool cmd --pid $b.id look set $pair[0] $pair[1]
    if ($r.code -ne 0 -and "$($r.json.error)" -match 'reached') { $unreached++ }
  }
  Check 'look: the tone, lens, sky, soldiers and own soldier cannot be set outside the game' ($unreached -eq 5)

  # The soldiers and the game's settings are only reached in the supported build. The film's
  # actors are the ones the director added (+), none to begin with.
  $r = Tool cmd --pid $b.id actor list
  Check 'actor: the film has no actors to begin with' ($r.code -eq 0 -and $r.json.ok -eq $true -and @($r.json.actors).Count -eq 0)
  $r = Tool cmd --pid $b.id actor soldiers
  Check 'actor: no soldiers outside the game, none hidden' ($r.code -eq 0 -and $r.json.ok -eq $true -and
    @($r.json.soldiers).Count -eq 0 -and $r.json.hidden -eq 0)
  $r = Tool cmd --pid $b.id actor frame 0x1234
  Check 'actor: framing a soldier that is not there is an error' ($r.code -ne 0 -and $r.json.ok -eq $false)
  $r = Tool cmd --pid $b.id actor hide 4660
  Check 'actor: hiding an actor the film does not have is an error' ($r.code -ne 0 -and "$($r.json.error)" -match 'no actor 4660')
  $r = Tool cmd --pid $b.id actor show 4660
  Check 'actor: showing one is an error too' ($r.code -ne 0 -and "$($r.json.error)" -match 'no actor 4660')
  $r = Tool cmd --pid $b.id actor mark 4660 1 2 3
  Check 'actor: marking an actor the film does not have is an error' ($r.code -ne 0 -and "$($r.json.error)" -match 'no actor 4660')
  $r = Tool cmd --pid $b.id actor free 4660
  Check 'actor: letting go of one is an error too' ($r.code -ne 0 -and "$($r.json.error)" -match 'no actor 4660')
  $r = Tool cmd --pid $b.id actor mark 4660 1 2
  Check 'actor: a mark needs three numbers' ($r.code -ne 0 -and "$($r.json.error)" -match 'usage')
  $r = Tool cmd --pid $b.id actor lead 0
  Check 'actor: there is no lead actor any more' ($r.code -ne 0 -and "$($r.json.error)" -match 'usage')
  $r = Tool cmd --pid $b.id actor hide
  Check 'actor: hide without an actor is a usage error' ($r.code -ne 0 -and "$($r.json.error)" -match 'usage')
  # His menu's duplicate, move in time and recast (2026-12-09): refused for an actor the film does not have.
  $r = Tool cmd --pid $b.id actor duplicate 4660
  Check 'actor duplicate: no copy of an actor the film does not have' ($r.code -ne 0 -and "$($r.json.error)" -match 'no actor 4660')
  $r = Tool cmd --pid $b.id actor shift 4660 30
  Check 'actor shift: no actor, nothing moved' ($r.code -ne 0 -and "$($r.json.error)" -match 'no actor 4660')
  $r = Tool cmd --pid $b.id actor shift 4660 1.5
  Check 'actor shift: frames are whole' ($r.code -ne 0 -and "$($r.json.error)" -match 'usage')
  $r = Tool cmd --pid $b.id actor shift 1 x
  Check 'actor shift: frames are a number' ($r.code -ne 0 -and "$($r.json.error)" -match 'usage')
  $r = Tool cmd --pid $b.id actor recast 4660 0
  Check 'actor recast: no actor, no new kind' ($r.code -ne 0 -and "$($r.json.error)" -match 'no actor 4660')
  # The vehicles' pins (2026-12-14): outside the game nothing is pinned and the game's calls are not
# taken; the switch answers both ways. And a playhead moved as a drag of the ruler is taken.
$r = Tool cmd --pid $b.id vehicle pin state
Check 'vehicle pin: answers outside the game with nothing pinned and no call taken' ($r.code -eq 0 -and $r.json.ok -eq $true -and
  $r.json.pins -eq 0 -and $r.json.holding -eq $false -and $r.json.given -eq 0 -and $r.json.refused -eq 0)
$r = Tool cmd --pid $b.id vehicle pin off
Check 'vehicle pin off: switched off' ($r.code -eq 0 -and $r.json.enabled -eq $false -and $r.json.pins -eq 0)
$r = Tool cmd --pid $b.id vehicle pin on
Check 'vehicle pin on: asked for again, and still nothing held outside the game' ($r.code -eq 0 -and $r.json.holding -eq $false)
$r = Tool cmd --pid $b.id vehicle pin sideways
Check 'vehicle pin: an unknown word is a usage error' ($r.code -ne 0 -and "$($r.json.error)" -match 'vehicle pin on\|off\|state')
$playheadWas = (Tool cmd --pid $b.id film state).json.playhead
$r = Tool cmd --pid $b.id film playhead 7 drag
$after = (Tool cmd --pid $b.id film state).json.playhead
Check 'film playhead <frame> drag: moves the playhead as a drag of the ruler does' ($r.code -eq 0 -and $after -eq 7)
$r = Tool cmd --pid $b.id film playhead 7 shove
Check 'film playhead: a word that is not drag is a usage error' ($r.code -ne 0)
$null = Tool cmd --pid $b.id film playhead $playheadWas

# An actor's weapon (2026-12-14): the film's choice is refused for an actor it does not have, and
  # outside the game the weapons answer without touching anything.
  $r = Tool cmd --pid $b.id actor weapon 4660
  Check 'actor weapon: no reading of an actor the film does not have' ($r.code -ne 0 -and "$($r.json.error)" -match 'no actor 4660')
  $r = Tool cmd --pid $b.id actor weapon 4660 none
  Check 'actor weapon: no actor, nobody disarmed' ($r.code -ne 0 -and "$($r.json.error)" -match 'no actor 4660')
  $r = Tool cmd --pid $b.id weapon state
  Check 'weapon: its keeper answers outside the game, with nothing handed over' ($r.code -eq 0 -and $r.json.ok -eq $true -and
    $r.json.supported -eq $false -and $r.json.wishes -eq 0 -and $r.json.given -eq 0 -and $r.json.taken -eq 0)
  $r = Tool cmd --pid $b.id weapon list
  Check 'weapon list: nothing to list outside the game' ($r.code -ne 0 -and "$($r.json.error)" -match 'not this build')
  $r = Tool cmd --pid $b.id weapon give 0x1000 m250
  Check 'weapon give: refused outside the game' ($r.code -ne 0)
  $r = Tool cmd --pid $b.id weapon
  Check 'weapon: alone is a usage error' ($r.code -ne 0 -and "$($r.json.error)" -match 'usage')

  # The system's cursor is taken over only in the game's own window (plugin/native_cursor.h).
  $r = Tool cmd --pid $b.id cursor state
  Check 'cursor: answers outside the game, with nothing taken over' ($r.code -eq 0 -and $r.json.ok -eq $true -and
    $r.json.installed -eq $false -and $r.json.active -eq $false -and $r.json.hooks -eq $false -and
    $null -eq $r.json.window -and $null -eq $r.json.game_shape_mode)

  # The person's keys (Settings > Keys): answered, and refused when unknown.
  $r = Tool cmd --pid $b.id keys state
  Check 'keys: lists the bindings with their keys' ($r.code -eq 0 -and $r.json.ok -eq $true -and
    @($r.json.bindings | Where-Object { $_.id -eq 'freeze' }).Count -eq 1 -and
    @($r.json.bindings | Where-Object { $_.id -eq 'pause' }).Count -eq 1)
  Check 'keys: state gives the camera label and the animations' ($r.json.camera_label -is [bool] -and $r.json.animations -is [bool])
  $r = Tool cmd --pid $b.id keys label maybe
  Check 'keys: the camera label is on or off, nothing else' ($r.code -ne 0 -and "$($r.json.error)" -match 'usage')
  $r = Tool cmd --pid $b.id keys animations 1
  Check 'keys: the animations are on or off, nothing else' ($r.code -ne 0 -and "$($r.json.error)" -match 'usage')
  $r = Tool cmd --pid $b.id keys set sideways 1 P
  Check 'keys: an unknown binding is an error' ($r.code -ne 0 -and $r.json.ok -eq $false)

  # The person's shelf (poses, starred and recent clips), kept with the settings: only read here, and
  # refused where it would be written, so the person's own shelf is never changed by a test.
  $r = Tool cmd --pid $b.id shelf list
  Check 'shelf: lists its poses, starred and recent clips' ($r.code -eq 0 -and $r.json.ok -eq $true -and
    $r.json.PSObject.Properties.Name -contains 'poses' -and $r.json.PSObject.Properties.Name -contains 'favourites' -and
    $r.json.PSObject.Properties.Name -contains 'recent')
  $r = Tool cmd --pid $b.id shelf put 4660 Kneel
  Check 'shelf put: no pose on an actor the film does not have' ($r.code -ne 0 -and "$($r.json.error)" -match 'no actor 4660')
  $r = Tool cmd --pid $b.id shelf keep 4660 0
  Check 'shelf keep: no pose from a performance the film does not have' ($r.code -ne 0 -and "$($r.json.error)" -match 'no such performance')
  $r = Tool cmd --pid $b.id shelf star NotAPath
  Check 'shelf star: a clip is starred by its path' ($r.code -ne 0 -and "$($r.json.error)" -match 'by its path')
  $r = Tool cmd --pid $b.id shelf polish
  Check 'shelf: an unknown word is a usage error' ($r.code -ne 0 -and "$($r.json.error)" -match 'usage')

  # The level's animation clips: read only in the supported build; the list is empty here.
  $r = Tool cmd --pid $b.id anim state
  Check 'anim: state says the clips cannot be read here' ($r.code -eq 0 -and $r.json.supported -eq $false -and
    $r.json.scanning -eq $false -and $r.json.clips -eq 0)
  $r = Tool cmd --pid $b.id anim scan
  Check 'anim: reading the clips only in the supported build' ($r.code -ne 0 -and "$($r.json.error)" -match 'supported build')
  $r = Tool cmd --pid $b.id anim list 5 reload
  Check 'anim: an empty list outside the game' ($r.code -eq 0 -and $r.json.matching -eq 0 -and @($r.json.clips).Count -eq 0)
  $r = Tool cmd --pid $b.id anim list 0
  Check 'anim: a list of none is an error' ($r.code -ne 0 -and "$($r.json.error)" -match '1\.\.5000')
  $r = Tool cmd --pid $b.id anim sideways
  Check 'anim: an unknown word is an error' ($r.code -ne 0 -and "$($r.json.error)" -match 'usage')
  # The engine's table of assets is read only in the supported build: here nothing was read.
  $r = Tool cmd --pid $b.id anim table
  Check 'anim: the table outside the game was not read' ($r.code -eq 0 -and $r.json.done -eq $false -and $r.json.entries -eq 0 -and
    $r.json.clips -eq 0 -and $null -ne $r.json.codecs)
  $r = Tool cmd --pid $b.id anim info Animations/3P/Stand_Idle_01
  Check 'anim: info on a clip not read is an error' ($r.code -ne 0 -and "$($r.json.error)" -match 'no clip')
  $r = Tool cmd --pid $b.id stage clip 1 Animations/3P/Stand_Idle_01 10
  Check 'stage: a clip not read is not played' ($r.code -ne 0 -and "$($r.json.error)" -match 'no clip' -and -not $b.proc.HasExited)
  $r = Tool cmd --pid $b.id stage clip 1 Stand_Idle_01 10
  Check 'stage: a clip is named by its path' ($r.code -ne 0 -and "$($r.json.error)" -match 'usage')
  $r = Tool cmd --pid $b.id stage state
  Check 'stage: no clip is swapped in outside the game' ($r.code -eq 0 -and @($r.json.swaps).Count -eq 0)
  # The browser's Play by command: a clip path where a cue number was (not a usage error).
  $r = Tool cmd --pid $b.id actor perform 1 Animations/3P/Stand_Idle_01
  Check 'actor: perform takes a clip path, as the browser''s Play does' ($r.code -ne 0 -and "$($r.json.error)" -match 'no actor' -and -not $b.proc.HasExited)
  $r = Tool cmd --pid $b.id setting get Render 0x1D7 bool
  Check 'setting: only in the supported build' ($r.code -ne 0 -and "$($r.json.error)" -match 'supported build')
  $r = Tool cmd --pid $b.id setting set Render 0x1D7 bool 0
  Check 'setting: nothing is written outside it' ($r.code -ne 0 -and $r.json.ok -eq $false)
  $r = Tool cmd --pid $b.id setting list
  Check 'setting: nothing changed to list' ($r.code -eq 0 -and @($r.json.changed).Count -eq 0)
  $r = Tool cmd --pid $b.id setting set Render 0x1D7 sparkle 0
  Check 'setting: an unknown type is an error' ($r.code -ne 0 -and "$($r.json.error)" -match 'usage')

  # Held, the hands on the mouse and keys do not steer (the editor has them); a move by
  # command still lands. A new flight starts with the hands on.
  $r = Tool cmd --pid $b.id fly hold on
  Check 'fly hold: holds the camera' ($r.code -eq 0 -and $r.json.held -eq $true)
  $r = Tool cmd --pid $b.id fly to 7 8 9
  $s = (Tool cmd --pid $b.id fly state).json
  Check 'fly hold: a move by command still lands' ($r.code -eq 0 -and $s.held -eq $true -and (Near $s.x 7) -and (Near $s.y 8) -and (Near $s.z 9))
  $r = Tool cmd --pid $b.id fly hold off
  Check 'fly hold: lets go' ($r.code -eq 0 -and $r.json.held -eq $false)
  $null = Tool cmd --pid $b.id fly hold on
  $r = Tool cmd --pid $b.id fly off
  Check 'fly: stops' ($r.code -eq 0 -and $r.json.ok -eq $true -and (Tool cmd --pid $b.id fly state).json.flying -eq $false)
  $null = Tool cmd --pid $b.id fly on $b.camera $b.fov
  Check 'fly hold: a new flight is not held' ((Tool cmd --pid $b.id fly state).json.held -eq $false)
  $null = Tool cmd --pid $b.id fly off
  $r = Tool cmd --pid $b.id path add
  Check 'path: no key without a view being flown' ($r.code -ne 0 -and $r.json.ok -eq $false)
  $r = Tool cmd --pid $b.id film key
  Check 'film: no key without a view being flown' ($r.code -ne 0 -and $r.json.ok -eq $false)
  $r = Tool cmd --pid $b.id fly to 1 2 3
  Check 'fly to: refused when nothing is being flown' ($r.code -ne 0 -and $r.json.ok -eq $false)
  $r = Tool cmd --pid $b.id fly on 0x10
  Check 'fly: a transform that cannot be read is an error, not a crash' ($r.code -ne 0 -and $r.json.ok -eq $false -and -not $b.proc.HasExited)
  $r = Tool cmd --pid $b.id freecam on
  Check 'freecam: refused outside the supported game build' ($r.code -ne 0 -and "$($r.json.error)" -match 'build')

  # The editor's interface in a host that presents nothing: it can be switched on, and it
  # has no picture to draw on. (A host that does present comes further down.)
  $r = Tool cmd --pid $b.id ui on
  Check 'ui: switches on in a host without a picture' ($r.code -eq 0 -and $r.json.hooked -eq $true -and $r.json.visible -eq $true)
  Start-Sleep -Milliseconds 300
  $r = Tool cmd --pid $b.id ui state
  Check 'ui: without a picture nothing is drawn' ($r.code -eq 0 -and $r.json.bound -eq $false -and $r.json.frames -eq 0)
  $r = Tool cmd --pid $b.id ui off
  Check 'ui: switches off in a host without a picture' ($r.code -eq 0 -and $r.json.visible -eq $false)

  # Time: the plugin holds the host's time scale, a float. In the game it finds it by itself;
  # anywhere else it has to be told where it is.
  $r = Tool cmd --pid $b.id time state
  Check 'time: nothing to hold until it is told where' ($r.code -eq 0 -and $r.json.found -eq $false)
  $r = Tool cmd --pid $b.id time freeze
  Check 'time: refused while there is no time scale' ($r.code -ne 0 -and $r.json.ok -eq $false)
  $r = Tool cmd --pid $b.id time use 0x10
  Check 'time: an address that cannot be read is an error' ($r.code -ne 0 -and $r.json.ok -eq $false)
  $r = Tool cmd --pid $b.id time use $b.timeScale
  Check 'time: takes the address of a time scale' ($r.code -eq 0 -and $r.json.found -eq $true -and (Near $r.json.scale 1))
  $r = Tool cmd --pid $b.id time freeze
  # A world that freezes breathes first (core/time_control.h kFreezeSettleMs: 0.005, 0x3BA3D70A),
  # then stands still.
  Check 'time: freezes with a breath' ($r.code -eq 0 -and $r.json.frozen -eq $true -and (Bytes $b.id $b.timeScale 4) -eq '0AD7A33B')
  $still = $false
  $until = (Get-Date).AddSeconds(3)
  while (-not $still -and (Get-Date) -lt $until) {
    Start-Sleep -Milliseconds 100
    $still = (Bytes $b.id $b.timeScale 4) -eq '00000000'
  }
  Check 'time: a frozen world stands still after its breath' $still
  $r = Tool cmd --pid $b.id time resume
  Check 'time: resumes' ($r.code -eq 0 -and $r.json.frozen -eq $false -and (Bytes $b.id $b.timeScale 4) -eq '0000803F')
  $r = Tool cmd --pid $b.id time scale 0.25
  Check 'time: slow motion' ($r.code -eq 0 -and (Bytes $b.id $b.timeScale 4) -eq '0000803E')
  $null = Tool cmd --pid $b.id time toggle
  $r = Tool cmd --pid $b.id time toggle
  Check 'time: a pause and an unpause come back to the slow motion' ($r.json.frozen -eq $false -and (Bytes $b.id $b.timeScale 4) -eq '0000803E')
  $r = Tool cmd --pid $b.id time faster
  Check 'time: one step faster' ((Near $r.json.scale 0.5) -and (Bytes $b.id $b.timeScale 4) -eq '0000003F')
  $r = Tool cmd --pid $b.id time slower
  Check 'time: one step slower' ((Near $r.json.scale 0.25) -and (Bytes $b.id $b.timeScale 4) -eq '0000803E')
  $null = Tool cmd --pid $b.id time scale 99
  Check 'time: no faster than four times' ((Bytes $b.id $b.timeScale 4) -eq '00008040')
  $r = Tool cmd --pid $b.id time scale fast
  Check 'time: something that is not a number is an error' ($r.code -ne 0 -and $r.json.ok -eq $false)
  $r = Tool cmd --pid $b.id time restore
  Check 'time: gives the host its own speed back' ($r.code -eq 0 -and $r.json.held -eq $false -and (Bytes $b.id $b.timeScale 4) -eq '0000803F')
  # Left slowed down for the eject below: leaving has to put the host's own speed back.
  $r = Tool cmd --pid $b.id time scale 0.5
  Check 'time: is held again' ($r.code -eq 0 -and $r.json.held -eq $true -and (Bytes $b.id $b.timeScale 4) -eq '0000003F')

  $r = Tool cmd --pid $b.id fly on $b.camera
  Check 'fly: starts again' ($r.code -eq 0 -and $r.json.ok -eq $true)

  # The film is kept across a swap (core/film_carry.h; regression, 2026-12-08: every swap of a new
  # build into the game emptied the person's film). A key on it, so there is something to keep.
  $null = Tool cmd --pid $b.id film key
  $filmBefore = (Tool cmd --pid $b.id film state).json
  $carried = Join-Path ([Environment]::GetFolderPath('MyDocuments')) ("BF6 Director\carried-film-{0}.json" -f $b.id)

  # 3. Eject leaves the process running and the plugin gone; a new inject works (hot reload).
  # A probe and a table probe are still installed and the fly camera is flying at this point:
  # leaving must take them out and give the input back first.
  $r = Tool eject --pid $b.id
  Check 'eject: the film is kept for the next plugin' (Test-Path -LiteralPath $carried)
  $leftover = if (Test-Path -LiteralPath $carried) { [IO.File]::ReadAllText($carried) } else { '' }
  Check 'eject succeeds' ($r.code -eq 0 -and $r.json.ok -eq $true)
  $s = Tool status --pid $b.id
  Check 'after eject: process alive, plugin gone' ($s.json.running -eq $true -and $s.json.loaded -eq $false -and -not $b.proc.HasExited)
  $r = Tool cmd --pid $b.id ping
  Check 'after eject: pipe is closed' ($r.code -ne 0)
  Start-Sleep -Milliseconds 300
  Check 'after eject: the probed code is back and the host still ticks' (-not $b.proc.HasExited)

  # The kept film held open by someone else (a scanner, a sync client) as the new plugin comes: it
  # cannot be read yet, and must be left for the next look, not deleted unread (regression,
  # 2026-12-09, the audit of the rm24 -> rm25 swap that left no actors).
  $hold = $null
  if (Test-Path -LiteralPath $carried) { $hold = [IO.File]::Open($carried, 'Open', 'ReadWrite', 'ReadWrite, Delete') }
  $r = Tool reload --pid $b.id --dll $dll
  Check 'reload injects when nothing is loaded' ($r.code -eq 0 -and $r.json.ok -eq $true)
  $first = $r.json.module
  Start-Sleep -Milliseconds 300
  if ($hold) { $hold.Dispose() }
  Check 'reload: a kept film that could not be read yet is left for the next look' (Test-Path -LiteralPath $carried)
  Start-Sleep -Milliseconds 600
  $r = Tool cmd --pid $b.id film state
  Check 'reload: it is opened at the next look' ($r.code -eq 0 -and "$($r.json.keys)" -ne '' -and "$($r.json.keys)" -eq "$($filmBefore.keys)")
  $r = Tool reload --pid $b.id --dll $dll
  Check 'reload swaps a loaded plugin' ($r.code -eq 0 -and $r.json.ok -eq $true -and $r.json.module -ne $first)
  $r0module = $r.json.module
  $r = Tool cmd --pid $b.id ping
  Check 'ping answers after reload' ($r.code -eq 0 -and $r.json.ok -eq $true)
  $r = Tool cmd --pid $b.id film state
  if ("$($r.json.keys)" -ne "$($filmBefore.keys)") { Write-Host "  carried film: keys $($r.json.keys), before $($filmBefore.keys)" }
  Check 'reload: the film the plugin before held is the film' ($r.code -eq 0 -and "$($r.json.keys)" -ne '' -and
    "$($r.json.keys)" -eq "$($filmBefore.keys)" -and $r.json.length -eq $filmBefore.length)
  Check 'reload: the kept film is taken, not left lying' (-not (Test-Path -LiteralPath $carried))
  Check 'the code under the removed probe is what it was' ((Tool cmd --pid $b.id r $b.tick 16).json.hex -eq $before)
  Check 'the object the table probe was on has its own table back' ((Tool cmd --pid $b.id r $b.object 8).json.hex -eq $table)
  Check 'the host has its own time scale back' ((Bytes $b.id $b.timeScale 4) -eq '0000803F')
  $totalA = U64Of (Tool cmd --pid $b.id r $b.objectTotal 8)
  $totalB = ReadWhen { U64Of (Tool cmd --pid $b.id r $b.objectTotal 8) } { param($t) $t -gt $totalA }
  Check 'the host goes on calling its object after the plugin left' ($totalB -gt $totalA -and ($totalB % 3) -eq 0)

  # A loaded plugin can bring in its own replacement, so swapping needs no access to the
  # process from outside (which, for a game started as administrator, would need a prompt).
  $second = Join-Path (Split-Path -Parent $r0module) ("bf6director-swap-{0}.dll" -f $b.id)
  Copy-Item -LiteralPath $dll -Destination $second -Force
  # The film goes along this way too, though the new copy makes its own film before the old one
  # leaves (regression, 2026-12-08: the first live swap with the carry left the film empty).
  $null = Tool cmd --pid $b.id film key
  $filmSwapped = (Tool cmd --pid $b.id film state).json
  # A file the swap before left lying (its film one key short) is found first by the new copy; the
  # one the old copy writes as it leaves must still win (regression, 2026-12-08: two swaps close
  # together lost an actor's soldier).
  if ($leftover) { [IO.File]::WriteAllText($carried, $leftover, (New-Object Text.UTF8Encoding $false)) }
  $r = Tool cmd --pid $b.id load $second
  Check 'load: brings in a second copy from the plugin''s own folder' ($r.code -eq 0 -and $r.json.ok -eq $true)
  $r = Tool cmd --pid $b.id load (Join-Path $env:WINDIR 'System32\version.dll')
  Check 'load: refuses a file from anywhere else' ($r.code -ne 0 -and $r.json.ok -eq $false)
  $r = Tool cmd --pid $b.id unload
  # The old copy leaves on a thread of its own; once it has, the new one answers for the pair.
  $r = ReadWhen { Tool cmd --pid $b.id mods } {
    param($m) $n = @($m.json.modules | Where-Object { $_.name -like 'bf6director*' } | ForEach-Object { $_.name })
    $m.code -eq 0 -and $n.Count -eq 1 -and $n[0] -eq (Split-Path -Leaf $second) } 6
  $names = @($r.json.modules | Where-Object { $_.name -like 'bf6director*' } | ForEach-Object { $_.name })
  Check 'load: after the old copy leaves, the new one answers alone' ($r.code -eq 0 -and $names.Count -eq 1 -and $names[0] -eq (Split-Path -Leaf $second))
  # The old copy's film is written as it leaves, and the new one looks for it twice a second: taken, the
  # file is gone. (The film may match before then: the file the swap before left can hold the same keys.)
  $deadline = (Get-Date).AddSeconds(3)
  do {
    $r = Tool cmd --pid $b.id film state
    if ("$($r.json.keys)" -eq "$($filmSwapped.keys)" -and -not (Test-Path -LiteralPath $carried)) { break }
    Start-Sleep -Milliseconds 50
  } while ((Get-Date) -lt $deadline)
  if ("$($r.json.keys)" -ne "$($filmSwapped.keys)") { Write-Host "  swapped film: keys $($r.json.keys), before $($filmSwapped.keys)" }
  Check 'load: the film goes to the new copy' ($r.code -eq 0 -and "$($r.json.keys)" -ne '' -and "$($r.json.keys)" -eq "$($filmSwapped.keys)")
  Check 'load: the kept film is taken, not left lying' (-not (Test-Path -LiteralPath $carried))

  # 4. A write lands in the target: the stand-in exits with 42 once its value becomes 0.5f.
  $r = Tool cmd --pid $b.id w $b.value 0000003f
  Check 'write reports four bytes' ($r.json.ok -eq $true -and $r.json.written -eq 4)
  $exited = $b.proc.WaitForExit(5000)
  Check 'write reached the stand-in (exit code 42)' ($exited -and $b.proc.ExitCode -eq 42)

  $s = Tool status --pid $b.id
  Check 'status reports a process that is gone' ($s.json -and $s.json.running -eq $false)

  # 5. The editor's frame. A stand-in that presents through Direct3D 12, the way the game
  # does. The plugin finds the present call by itself, draws its interface into each frame
  # on the way out, and leaves the frames alone again when it is switched off or leaves.
  # The stand-in counts, in the frames it has presented, the pixels that are not its own
  # flat colour, and the errors Direct3D's debug layer reports.
  $g = Start-Stub $true '--d3d12'
  Check 'picture: the stand-in presents frames' ($g.presenting -eq '1')
  if ($g.presenting -eq '1') {
    $r = Tool inject --pid $g.id --dll $dll
    Check 'picture: inject succeeds' ($r.code -eq 0 -and $r.json.ok -eq $true)
    Start-Sleep -Milliseconds 700
    Check 'picture: the host''s own frame is one flat colour' ((U64Of (Tool cmd --pid $g.id r $g.framesLooked 8)) -gt 0 -and
      (U64Of (Tool cmd --pid $g.id r $g.drawnPixels 8)) -eq 0)
    $r = Tool cmd --pid $g.id ui state
    Check 'ui: off to begin with, with nothing hooked' ($r.code -eq 0 -and $r.json.visible -eq $false -and $r.json.hooked -eq $false)
    $r = Tool cmd --pid $g.id ui on
    Check 'ui: switches on' ($r.code -eq 0 -and $r.json.ok -eq $true -and $r.json.hooked -eq $true -and $r.json.visible -eq $true)
    # Bound to the swap chain, a few frames drawn (the editor's windows take their size in their first
    # frames), and a frame with them in it looked at by the stand-in.
    $null = ReadWhen { [pscustomobject]@{ ui = (Tool cmd --pid $g.id ui state).json; drawn = U64Of (Tool cmd --pid $g.id r $g.drawnPixels 8) } } {
      param($x) $x.ui.bound -eq $true -and $x.ui.frames -ge 5 -and $x.drawn -gt 500 } 5
    $s = (Tool cmd --pid $g.id ui state).json
    Check 'ui: found the swap chain the host presents with' ($s.bound -eq $true -and $s.swap_chain -eq $g.swap)
    Check 'ui: found the command queue that swap chain was made with' ($s.queue -eq $g.queue)
    Check 'ui: knows the picture''s size and buffers' ("$($s.width)" -eq $g.pictureWidth -and "$($s.height)" -eq $g.pictureHeight -and $s.buffers -eq 2)
    Check 'ui: draws frames' ($s.frames -gt 0 -and $s.presents -ge $s.frames)
    Check 'ui: what it draws is in the frame the host presents' ((U64Of (Tool cmd --pid $g.id r $g.drawnPixels 8)) -gt 500)
    # The ring under an actor is drawn from the camera the game drew the frame with (2026-12-08: it
    # trailed the picture by 0.3 m while the camera moved). Without Streamline there is none.
    Check 'ui: says which camera it saw the picture with, and none from a game that drew none' ($s.views -and
      $s.views.drawn -eq 0 -and $s.views.apart_m -eq 0)

    # The editor shows the host's own picture in its monitor: a copy of the frame as the host
    # made it, whatever the host left in its alpha (the stand-in leaves 0 there).
    $m = @($s.monitor)
    Check 'editor: says where it shows the host''s picture' ($m.Count -eq 4 -and $m[2] -gt 300 -and $m[3] -gt 150 -and
      $m[0] -ge 0 -and $m[1] -ge 0 -and ($m[0] + $m[2]) -le 1280.5 -and ($m[1] + $m[3]) -le 720.5)
    if ($m.Count -eq 4) {
      # A little inside the edges, away from its frame line.
      $null = Tool cmd --pid $g.id w $g.rect (FloatsHex @(($m[0] + 4), ($m[1] + 4), ($m[2] - 8), ($m[3] - 8)))
      $got = ReadWhen { [pscustomobject]@{ flat = U64Of (Tool cmd --pid $g.id r $g.rectFlat 8); total = U64Of (Tool cmd --pid $g.id r $g.rectTotal 8) } } {
        param($x) $x.total -gt 10000 -and $x.flat -gt 0.9 * $x.total }
      $flat = $got.flat
      $total = $got.total
      Check 'editor: its monitor shows the host''s picture' ($total -gt 10000 -and $flat -gt 0.9 * $total)
      if (-not ($total -gt 10000 -and $flat -gt 0.9 * $total)) { Write-Host "  monitor: $flat of $total pixels are the host's own" }
    }
    $r = Tool cmd --pid $g.id frame stats
    Check 'frame stats: measures the host''s frame, not the editor over it' ($r.code -eq 0 -and $r.json.width -eq 1280 -and
      [math]::Abs($r.json.r - 0.2) -lt 0.01 -and [math]::Abs($r.json.g - 0.4) -lt 0.01 -and [math]::Abs($r.json.b - 0.6) -lt 0.01)
    Check 'frame stats: a flat picture has no detail' ($r.json.detail -lt 0.0001)
    $r = Tool cmd --pid $g.id frame stats
    Check 'frame stats: an unchanged picture has not changed since the last' ($r.code -eq 0 -and $r.json.change -ge 0 -and $r.json.change -lt 0.0001)

    # frame save: the host's frame as a PNG in a folder next to the plugin; with "editor",
    # the frame with the editor drawn over it. Only the host's frame is read.
    $r = Tool cmd --pid $g.id frame save loop-frame
    $png = "$($r.json.path)"
    Check 'frame save: writes the host''s frame' ($r.code -eq 0 -and $r.json.width -eq 1280 -and $r.json.height -eq 720 -and
      $png -ne '' -and (Test-Path -LiteralPath $png) -and [math]::Abs($r.json.g - 0.4) -lt 0.01)
    if ($png -ne '' -and (Test-Path -LiteralPath $png)) {
      $bytes = [IO.File]::ReadAllBytes($png)
      Check 'frame save: the file is a PNG as large as the frame' ($bytes.Length -gt 1280 * 720 * 3 -and $bytes[0] -eq 0x89 -and
        $bytes[1] -eq 0x50 -and $bytes[2] -eq 0x4E -and $bytes[3] -eq 0x47)
      Remove-Item -LiteralPath $png
    }
    $r = Tool cmd --pid $g.id frame save loop-editor editor
    $png = "$($r.json.path)"
    Check 'frame save: with the editor drawn over the frame' ($r.code -eq 0 -and $png -ne '' -and (Test-Path -LiteralPath $png) -and
      [math]::Abs($r.json.g - 0.4) -gt 0.02)
    if ($png -ne '' -and (Test-Path -LiteralPath $png)) { Remove-Item -LiteralPath $png }

    # ui page: the editor's Properties panel turns to a page in its next frame.
    $r = Tool cmd --pid $g.id ui state
    Check 'ui page: the editor starts on the Camera page' ($r.code -eq 0 -and $r.json.page -eq 'camera')
    Check 'ui state: no drive is being drawn or picked' ($r.code -eq 0 -and $r.json.drive_tool -eq 0 -and
      $null -ne $r.json.drive_picked -and $r.json.drive_picked.item -eq 0 -and $r.json.drive_picked.index -eq -1)
    $r = Tool cmd --pid $g.id ui page actor
    Check 'ui page: asks for the Actor page' ($r.code -eq 0 -and $r.json.ok -eq $true -and $r.json.page -eq 'actor')
    $null = ReadWhen { (Tool cmd --pid $g.id ui state).json } { param($u) $u.page -eq 'actor' }
    $r = Tool cmd --pid $g.id ui state
    Check 'ui page: the editor shows it' ($r.code -eq 0 -and $r.json.page -eq 'actor')
    $r = Tool cmd --pid $g.id ui page sideways
    Check 'ui page: an unknown page is an error' ($r.code -ne 0 -and "$($r.json.error)" -match 'camera, look, world, actor or light')
    $r = Tool cmd --pid $g.id ui page light
    $null = ReadWhen { (Tool cmd --pid $g.id ui state).json } { param($u) $u.page -eq 'light' }
    Check 'ui page: the Light page, though the stand-in has no lights' ($r.code -eq 0 -and (Tool cmd --pid $g.id ui state).json.page -eq 'light')
    $r = Tool cmd --pid $g.id ui page camera
    $null = ReadWhen { (Tool cmd --pid $g.id ui state).json } { param($u) $u.page -eq 'camera' }
    Check 'ui page: back to the Camera page' ($r.code -eq 0 -and (Tool cmd --pid $g.id ui state).json.page -eq 'camera')

    # ui run: an action of the editor's, as its button or the palette would run it, in the
    # editor's next frame. The animation browser opens over the editor and closes again.
    $r = Tool cmd --pid $g.id ui state
    Check 'ui run: the animation browser starts closed' ($r.code -eq 0 -and $r.json.browser -eq $false)
    $r = Tool cmd --pid $g.id ui run animations
    Check 'ui run: runs an action' ($r.code -eq 0 -and $r.json.ok -eq $true -and $r.json.action -eq 'animations')
    $null = ReadWhen { (Tool cmd --pid $g.id ui state).json } { param($u) $u.browser -eq $true }
    $r = Tool cmd --pid $g.id ui state
    Check 'ui run: the animation browser is open' ($r.code -eq 0 -and $r.json.browser -eq $true)
    Check 'ui state: the browser is listed among the windows of their own' ((@($r.json.popouts) -join ',') -eq 'animations')
    # Effects' settings windows: the stand-in has no game settings, so depth of field has no
    # settings to show and its window stays shut.
    $r = Tool cmd --pid $g.id ui run dof-settings
    Check 'ui run: the depth of field settings action exists' ($r.code -eq 0 -and $r.json.action -eq 'dof-settings')
    Start-Sleep -Milliseconds 300
    $r = Tool cmd --pid $g.id ui state
    Check 'ui run: no settings window for an effect the host cannot reach' ((@($r.json.popouts) -join ',') -eq 'animations')
    $r = Tool cmd --pid $g.id frame save loop-browser editor
    $png = "$($r.json.path)"
    Check 'ui run: the browser is drawn with the editor' ($r.code -eq 0 -and $png -ne '' -and (Test-Path -LiteralPath $png))
    if ($png -ne '' -and (Test-Path -LiteralPath $png)) { Remove-Item -LiteralPath $png }
    $null = Tool cmd --pid $g.id ui run animations
    $null = ReadWhen { (Tool cmd --pid $g.id ui state).json } { param($u) $u.browser -eq $false -and @($u.popouts).Count -eq 0 }
    $r = Tool cmd --pid $g.id ui state
    Check 'ui run: the same action closes it' ($r.code -eq 0 -and $r.json.browser -eq $false)
    Check 'ui state: no window of its own is left open' (@($r.json.popouts).Count -eq 0)
    # The export window keeps every row inside its own edges (regression, 2026-12-08: the rows
    # under the first started at the window's edge, their labels cut off on the left).
    $r = Tool cmd --pid $g.id ui run export-video
    $null = ReadWhen { (Tool cmd --pid $g.id ui state).json } { param($u) $sp = $u.popout_spill.export
      (@($u.popouts) -contains 'export') -and $null -ne $sp -and [double]$sp.left -le 1.5 -and [double]$sp.right -le 5.0 -and [double]$sp.bottom -le 5.0 }
    $r = Tool cmd --pid $g.id ui state
    $spill = $r.json.popout_spill.export
    Write-Host "  export window: past its content left $($spill.left), right $($spill.right), bottom $($spill.bottom) px"
    # Edges are smoothed (under a pixel) and the Export button glows a few pixels past the right
    # and bottom; a row that starts at the window's edge reaches 8 px or more past the left.
    Check 'export window: its rows stay inside it' ($r.code -eq 0 -and (@($r.json.popouts) -contains 'export') -and
      $null -ne $spill -and [double]$spill.left -le 1.5 -and [double]$spill.right -le 5.0 -and [double]$spill.bottom -le 5.0)
    $null = Tool cmd --pid $g.id ui run export-video
    $null = ReadWhen { (Tool cmd --pid $g.id ui state).json } { param($u) -not (@($u.popouts) -contains 'export') }
    $r = Tool cmd --pid $g.id ui state
    Check 'export window: the same action closes it' ($r.code -eq 0 -and -not (@($r.json.popouts) -contains 'export'))
    # File > Export still: a small window of its own too, its rows inside it.
    $null = Tool cmd --pid $g.id ui run export-still
    $null = ReadWhen { (Tool cmd --pid $g.id ui state).json } { param($u) $sp = $u.popout_spill.still
      (@($u.popouts) -contains 'still') -and $null -ne $sp -and [double]$sp.left -le 1.5 -and [double]$sp.right -le 5.0 -and [double]$sp.bottom -le 5.0 }
    $r = Tool cmd --pid $g.id ui state
    $spill = $r.json.popout_spill.still
    Write-Host "  still window: past its content left $($spill.left), right $($spill.right), bottom $($spill.bottom) px"
    Check 'still window: it opens, its rows inside it' ($r.code -eq 0 -and (@($r.json.popouts) -contains 'still') -and
      $null -ne $spill -and [double]$spill.left -le 1.5 -and [double]$spill.right -le 5.0 -and [double]$spill.bottom -le 5.0)
    $null = Tool cmd --pid $g.id ui run export-still
    $null = ReadWhen { (Tool cmd --pid $g.id ui state).json } { param($u) -not (@($u.popouts) -contains 'still') }
    $r = Tool cmd --pid $g.id ui state
    Check 'still window: the same action closes it' ($r.code -eq 0 -and -not (@($r.json.popouts) -contains 'still'))

    # Stills (core/still_settings.h): a 16-bit PNG keeps the picture's shades, an 8-bit one made
    # smaller is the size asked for, and drawing larger is refused where the game's settings are not.
    $still = Join-Path $scratch 'loop still.png'
    Remove-Item -LiteralPath $still -ErrorAction SilentlyContinue
    $r = Tool cmd --pid $g.id still state
    Check 'still: the stand-in cannot draw larger' ($r.code -eq 0 -and $r.json.busy -eq $false -and $r.json.supersample -eq $false)
    $r = Tool cmd --pid $g.id still export supersample=1 format=png16 $still
    Check 'still: one starts' ($r.code -eq 0 -and $r.json.busy -eq $true)
    $r2 = Tool cmd --pid $g.id still export supersample=1 format=png16 $still
    # A still of the stand-in takes 0.2 to 0.3 s, and on a busy machine the second asking can come after
    # it: then the first is the one the reply calls saved, and there was nothing to refuse.
    Check 'still: one at a time' (($r2.code -ne 0 -and "$($r2.json.error)" -match 'being taken') -or
      ($r2.code -eq 0 -and $r2.json.busy -eq $true -and "$($r2.json.note)" -match 'Saved the still'))
    $r = StillWhenDone $g.id
    Check 'still: a 16-bit PNG of the picture' ($r.json.failed -eq $false -and (Test-Path -LiteralPath $still) -and
      (PngBitDepth $still) -eq 16 -and "$($r.json.note)" -match '1280 x 720, 16 bits' -and "$($r.json.path)" -eq $still)
    if ($r.json.failed) { Write-Host "  still: $($r.json.note)" }
    # Its note names the folder it went to (regression, 2026-12-08: always "Documents\BF6 Director\Stills").
    Check 'still: the note names the folder it went to' ("$($r.json.note)" -match [regex]::Escape("in $(Split-Path -Parent $still) ("))
    $null = Tool cmd --pid $g.id still export preset=quick height=360 $still
    $r = StillWhenDone $g.id
    Check 'still: an 8-bit PNG made smaller' ($r.json.failed -eq $false -and (PngBitDepth $still) -eq 8 -and
      "$($r.json.note)" -match '640 x 360, 8 bits')
    $null = Tool cmd --pid $g.id still export supersample=2 $still
    $r = StillWhenDone $g.id
    Check 'still: drawn larger only where the game''s settings are' ($r.json.failed -eq $true -and "$($r.json.note)" -match 'render scale')
    $r = Tool cmd --pid $g.id still export supersample=3 $still
    Check 'still: a supersample not offered is an error' ($r.code -ne 0 -and "$($r.json.error)" -match '1, 1.5 or 2')
    Remove-Item -LiteralPath $still -ErrorAction SilentlyContinue
    $r = Tool cmd --pid $g.id ui run sideways
    Check 'ui run: an unknown action is an error' ($r.code -ne 0 -and "$($r.json.error)" -match 'no such action')
    $r = Tool cmd --pid $g.id frame save ..\escape
    Check 'frame save: a name that would leave its folder is refused' ($r.code -ne 0 -and $r.json.ok -eq $false)

    # The soldiers' portraits. The pictures that came with the plugin (assets\portraits, packed by
    # the build) take the sheet's first cells from the start. A further cell is filled from the
    # host's frame and goes to the graphics card with a later frame of the editor's (Direct3D's
    # debug layer watches it).
    $cells = 30   # core/portrait.h kPortraitCells
    $pictures = Join-Path $root 'assets\portraits'
    $packed = 0
    if (Test-Path -LiteralPath $pictures) { $packed = [Math]::Min($cells, @(Get-ChildItem -LiteralPath $pictures -Filter *.png -File).Count) }
    $free = $cells - $packed
    $r = Tool cmd --pid $g.id booth state
    Check 'booth: closed, with the pictures that came with the plugin in the sheet' ($r.code -eq 0 -and $r.json.open -eq $false -and
      $r.json.portraits -eq $packed -and $r.json.portraits_kept -eq $packed -and $r.json.portraits_drawn -eq $packed)
    # Into cells the pack left free, while it left any; a sheet full of the pack's has a cell replaced.
    $first = if ($free -ge 1) { $packed } else { 0 }
    $second = if ($free -ge 2) { $packed + 1 } else { 7 }
    $r = Tool cmd --pid $g.id booth sheet $first
    Check 'booth sheet: takes a portrait from the frame' ($r.code -eq 0 -and $r.json.portraits_kept -eq ($packed + [Math]::Min(1, $free)))
    $null = Tool cmd --pid $g.id booth sheet $second
    $kept = $packed + [Math]::Min(2, $free)
    $null = ReadWhen { (Tool cmd --pid $g.id booth state).json } { param($o) $o.portraits_kept -eq $kept -and $o.portraits_drawn -eq $kept }
    $r = Tool cmd --pid $g.id booth state
    Check 'booth sheet: the portraits are in the sheet the editor draws from' ($r.code -eq 0 -and $r.json.portraits_kept -eq $kept -and
      $r.json.portraits_drawn -eq $kept)
    $r = Tool cmd --pid $g.id booth sheet 99
    Check 'booth sheet: a cell the sheet does not have is an error' ($r.code -ne 0 -and $r.json.ok -eq $false)

    # A video of the camera's path: every frame from its first key to its last, read from the
    # host's own frames and written as an MP4 that plays.
    $video = Join-Path $scratch 'loop video.mp4'
    Remove-Item -LiteralPath $video -ErrorAction SilentlyContinue
    $null = Tool cmd --pid $g.id video export $video
    $null = ReadWhen { (Tool cmd --pid $g.id video state).json } { param($v) $v.busy -eq $false -and $v.failed -eq $true }
    $r = Tool cmd --pid $g.id video state
    Check 'video: no video without a flight' ($r.code -eq 0 -and $r.json.busy -eq $false -and $r.json.failed -eq $true -and
      -not (Test-Path -LiteralPath $video))
    $r = Tool cmd --pid $g.id fly on $g.camera $g.fov
    Check 'video: the stand-in''s camera is flown' ($r.code -eq 0)
    $null = Tool cmd --pid $g.id film clear
    $null = Tool cmd --pid $g.id film view camera
    $null = Tool cmd --pid $g.id fly to 0 0 0 0 0 0
    $null = Tool cmd --pid $g.id film key
    $null = Tool cmd --pid $g.id film playhead 9
    $null = Tool cmd --pid $g.id fly to 9 0 0
    $r = Tool cmd --pid $g.id film key
    Check 'video: a path of two keys' ($r.code -eq 0 -and "$($r.json.keys)" -eq '0 9')
    $null = Tool cmd --pid $g.id film playhead 3
    $before = FlyStateWhen $g.id { param($f) $f.x -gt 0.5 -and $f.x -lt 8.5 }
    $r = Tool cmd --pid $g.id video export $video
    Check 'video: an export starts' ($r.code -eq 0 -and $r.json.busy -eq $true)
    $r2 = Tool cmd --pid $g.id video export $video
    Check 'video: one at a time' ($r2.code -ne 0 -and $r2.json.ok -eq $false)
    $deadline = (Get-Date).AddSeconds(30)
    do {
      Start-Sleep -Milliseconds 50
      $r = Tool cmd --pid $g.id video state
    } while ($r.json.busy -and (Get-Date) -lt $deadline)
    Check 'video: it finishes and says so' ($r.json.busy -eq $false -and $r.json.failed -eq $false -and $r.json.frame -eq 10 -and
      "$($r.json.note)" -match 'Saved the video')
    if ($r.json.failed) { Write-Host "  video: $($r.json.note)" }
    $s = FlyStateWhen $g.id { param($f) Near $f.x $before.x }
    $p = (Tool cmd --pid $g.id film state).json
    Check 'video: the playhead and the camera are back where they were' ($p.playhead -eq 3 -and $before.x -gt 0.5 -and
      $before.x -lt 8.5 -and (Near $s.x $before.x))
    if (-not ($p.playhead -eq 3 -and $before.x -gt 0.5 -and $before.x -lt 8.5 -and (Near $s.x $before.x))) {
      Write-Host "  playhead $($p.playhead), x $($s.x), before $($before.x)"
    }
    $r = Tool cmd --pid $g.id video info $video
    Check 'video: the file plays: every frame of the path, at the film''s rate and the picture''s size' ($r.code -eq 0 -and
      $r.json.frames -eq 10 -and $r.json.width -eq 1280 -and $r.json.height -eq 720 -and [math]::Abs($r.json.fps - 60) -lt 0.5)
    $r = Tool cmd --pid $g.id video frame 4 $video
    $png = "$($r.json.path)"
    Check 'video: a frame of it is the host''s picture, without the editor' ($r.code -eq 0 -and [math]::Abs($r.json.r - 0.2) -lt 0.03 -and
      [math]::Abs($r.json.g - 0.4) -lt 0.03 -and [math]::Abs($r.json.b - 0.6) -lt 0.03)
    if ($png -ne '' -and (Test-Path -LiteralPath $png)) { Remove-Item -LiteralPath $png }
    Remove-Item -LiteralPath $video -ErrorAction SilentlyContinue
    # The path again as 16-bit PNG frames (For editing, 2026-12-08): every frame, each a 16-bit PNG,
    # and timing.json says so.
    $frames = Join-Path $scratch 'loop frames16'
    Remove-Item -LiteralPath $frames -Recurse -ErrorAction SilentlyContinue
    $r = Tool cmd --pid $g.id video export format=png16 $frames
    Check 'video png16: an export starts' ($r.code -eq 0 -and $r.json.busy -eq $true)
    $deadline = (Get-Date).AddSeconds(30)
    do {
      Start-Sleep -Milliseconds 50
      $r = Tool cmd --pid $g.id video state
    } while ($r.json.busy -and (Get-Date) -lt $deadline)
    $pngs = @(Get-ChildItem -LiteralPath $frames -Filter *.png -File -ErrorAction SilentlyContinue)
    $timing = $null
    if (Test-Path -LiteralPath (Join-Path $frames 'timing.json')) { $timing = Get-Content -Raw (Join-Path $frames 'timing.json') | ConvertFrom-Json }
    Check 'video png16: every frame of the path, each a 16-bit PNG' ($r.json.failed -eq $false -and $pngs.Count -eq 10 -and
      (PngBitDepth $pngs[0].FullName) -eq 16 -and $null -ne $timing -and $timing.bits -eq 16 -and "$($r.json.note)" -match '16 bits')
    if ($r.json.failed) { Write-Host "  video png16: $($r.json.note)" }
    Remove-Item -LiteralPath $frames -Recurse -ErrorAction SilentlyContinue
    # Silent passive BC1 scrub cache: plays live at 0.25x (no timeline freeze conflict) while
    # async GPU downscale + readback + BC1 compression fills RAM silently (watched by the D3D12
    # debug layer), then scrubs seamlessly across cached frames via DXGI_FORMAT_BC1_UNORM SRV.
    $r = Tool cmd --pid $g.id preview clear
    Check 'preview: clear starts empty and reports BC1 cache available' ($r.code -eq 0 -and $r.json.ok -eq $true -and
      $r.json.can -eq $true -and $r.json.cached_frames -eq 0 -and $r.json.bytes_used -eq 0)
    $null = Tool cmd --pid $g.id film view camera
    $null = Tool cmd --pid $g.id film speed 0.25
    $null = Tool cmd --pid $g.id film playhead 0
    $null = Tool cmd --pid $g.id film play
    $st = ReadWhen { (Tool cmd --pid $g.id preview state).json } { param($p) $p.cached_frames -ge 6 } 10
    $expectedBc1 = [int64]$st.cached_frames * 259200
    Check 'preview: passive 0.25x playback caches BC1 frames silently while staying in live 3D' ($st.cached_frames -ge 6 -and
      $st.showing -eq $false -and $st.width -eq 960 -and $st.height -eq 540 -and $st.bytes_used -eq $expectedBc1 -and
      @($st.ranges).Count -ge 1)
    $null = Tool cmd --pid $g.id film stop
    $st = (Tool cmd --pid $g.id preview state).json
    $span = @($st.ranges)[0]
    $f1 = [int]$span[0]
    $f2 = [int]$span[1]
    $cur = [int](Tool cmd --pid $g.id film state).json.playhead
    if ($f1 -eq $cur -and $f2 -gt $f1) { $f1 = $f1 + 1 }
    $null = Tool cmd --pid $g.id film playhead $f1
    $st = ReadWhen { (Tool cmd --pid $g.id preview state).json } { param($p) $p.showing -eq $true -and [math]::Abs($p.shown_frame - $f1) -le 2 }
    Check 'preview: scrubbing into cached range presents BC1 frame via D3D12 SRV' ($st.showing -eq $true -and [math]::Abs($st.shown_frame - $f1) -le 2)
    $null = Tool cmd --pid $g.id film playhead $f2
    $st = ReadWhen { (Tool cmd --pid $g.id preview state).json } { param($p) $p.showing -eq $true -and [math]::Abs($p.shown_frame - $f2) -le 2 }
    Check 'preview: scrubbing to another cached frame updates immediately' ($st.showing -eq $true -and [math]::Abs($st.shown_frame - $f2) -le 2)
    $r = Tool cmd --pid $g.id preview show off
    $st = ReadWhen { (Tool cmd --pid $g.id preview state).json } { param($p) $p.showing -eq $false }
    Check 'preview: disabling scrub cache returns to live view' ($r.code -eq 0 -and $st.enabled -eq $false -and $st.showing -eq $false)
    $r = Tool cmd --pid $g.id preview show on
    $st = ReadWhen { (Tool cmd --pid $g.id preview state).json } { param($p) $p.showing -eq $true }
    Check 'preview: re-enabling scrub cache resumes immediately' ($r.code -eq 0 -and $st.enabled -eq $true -and $st.showing -eq $true)
    $r = Tool cmd --pid $g.id preview clear
    Check 'preview: clear frees all cached frames and bytes' ($r.code -eq 0 -and $r.json.cached_frames -eq 0 -and $r.json.bytes_used -eq 0 -and $r.json.showing -eq $false)
    $null = Tool cmd --pid $g.id film speed 1
    $r = Tool cmd --pid $g.id film clip list
    Check 'film clip: no performances in a film without actors' ($r.code -eq 0 -and @($r.json.clips).Count -eq 0)
    $r = Tool cmd --pid $g.id film clip add 99 0 0 Some_Cue
    Check 'film clip: no performance for an actor the film does not have' ($r.code -ne 0 -and "$($r.json.error)" -match 'no actor')
    $r = Tool cmd --pid $g.id film clip copy 99 0
    Check 'film clip copy: nothing to copy from an actor the film does not have' ($r.code -ne 0 -and "$($r.json.error)" -match 'no actor')
    $r = Tool cmd --pid $g.id film clip paste 99
    Check 'film clip paste: nowhere to paste without the actor' ($r.code -ne 0 -and "$($r.json.error)" -match 'no actor')
    $r = Tool cmd --pid $g.id film walk list
    Check 'film walk: no walks in a film without actors' ($r.code -eq 0 -and @($r.json.walks).Count -eq 0)
    $r = Tool cmd --pid $g.id film walk add 99 0 walk 1 0 2
    Check 'film walk: no walk for an actor the film does not have' ($r.code -ne 0 -and "$($r.json.error)" -match 'no actor')
    $r = Tool cmd --pid $g.id film walk add 99 0 stroll 1 0 2
    Check 'film walk: a gait it does not know is an error' ($r.code -ne 0 -and "$($r.json.error)" -match 'usage')
    $r = Tool cmd --pid $g.id film walk at 99 10
    Check 'film walk at: no actor, no place' ($r.code -ne 0 -and "$($r.json.error)" -match 'no actor')
    # light: the level's lights are found in the supported build only. In the stand-in there are none,
    # the keeper does not run, and the film refuses a light the level does not have.
    $r = Tool cmd --pid $g.id light state
    Check 'light state: not supported in another program, the keeper not running' ($r.code -eq 0 -and
      $r.json.supported -eq $false -and $r.json.running -eq $false -and $r.json.switches -eq 0 -and @($r.json.held).Count -eq 0)
    $r = Tool cmd --pid $g.id light list
    Check 'light list: no lights in another program' ($r.code -eq 0 -and $r.json.count -eq 0 -and @($r.json.lights).Count -eq 0)
    $r = Tool cmd --pid $g.id light set 0x1000 off
    Check 'light set: what is no light of the level is refused' ($r.code -ne 0 -and "$($r.json.error)" -match 'no light')
    $r = Tool cmd --pid $g.id film light list
    Check 'film light: no lights in a new film' ($r.code -eq 0 -and @($r.json.lights).Count -eq 0)
    $r = Tool cmd --pid $g.id film light add 0x1000
    Check 'film light add: refused where the level has no such light' ($r.code -ne 0 -and "$($r.json.error)" -match 'no light')
    $r = Tool cmd --pid $g.id film light key 99 on
    Check 'film light key: no key for a light the film does not have' ($r.code -ne 0 -and "$($r.json.error)" -match 'no light 99')
    $null = Tool cmd --pid $g.id fly off
    $null = Tool cmd --pid $g.id film clear

    # sltap: the tap on the game's calls into Streamline knows the supported build only. The
    # stand-in is not it, so the tap stays off, and with no depth tagged there is none to save.
    $r = Tool cmd --pid $g.id sltap state
    Check 'sltap state: off and not supported in another program' ($r.code -eq 0 -and $r.json.supported -eq $false -and
      $r.json.on -eq $false -and $r.json.tag_calls -eq 0 -and $null -eq $r.json.depth)
    $r = Tool cmd --pid $g.id sltap on
    Check 'sltap on: refused outside the supported build' ($r.code -ne 0 -and "$($r.json.error)" -match '1\.0\.387\.51411')
    $r = Tool cmd --pid $g.id sltap sideways
    Check 'sltap: an unknown word is a usage error' ($r.code -ne 0 -and "$($r.json.error)" -match 'usage: sltap')
    $r = Tool cmd --pid $g.id frame save loop-depth depth
    Check 'frame save depth: an error while nothing tags a depth' ($r.code -ne 0 -and "$($r.json.error)" -match 'no depth was tagged')
    $shots = if ($png -ne '') { Split-Path $png } else { '' }
    Check 'frame save depth: no file is left behind' ($shots -ne '' -and -not (Test-Path -LiteralPath (Join-Path $shots 'loop-depth.png')))
    $r = Tool cmd --pid $g.id sltap off
    Check 'sltap off: off while it was never on is fine' ($r.code -eq 0 -and $r.json.on -eq $false)

    # replay tap: the tap on the game's replay recorder knows the supported build only too, so in
    # the stand-in it stays off and its take stays empty.
    $r = Tool cmd --pid $g.id replay tap state
    Check 'replay tap state: off, not supported and empty in another program' ($r.code -eq 0 -and
      $r.json.supported -eq $false -and $r.json.on -eq $false -and $r.json.recorder -eq $false -and
      $r.json.ticks -eq 0 -and $r.json.seen -eq 0)
    $r = Tool cmd --pid $g.id replay tap on
    Check 'replay tap on: refused outside the supported build' ($r.code -ne 0 -and "$($r.json.error)" -match '1\.0\.387\.51411')
    $r = Tool cmd --pid $g.id replay tap sideways
    Check 'replay tap: an unknown word is a usage error' ($r.code -ne 0 -and "$($r.json.error)" -match 'usage: replay tap')
    $r = Tool cmd --pid $g.id replay tap budget 64
    Check 'replay tap budget: the take gets its budget' ($r.code -eq 0 -and $r.json.budget -eq 64MB)
    $r = Tool cmd --pid $g.id replay tap budget 0
    Check 'replay tap budget: none is refused' ($r.code -ne 0 -and "$($r.json.error)" -match 'megabytes')
    $r = Tool cmd --pid $g.id replay tap repeat
    Check 'replay tap repeat: an error with nothing to compare' ($r.code -ne 0 -and "$($r.json.error)" -match 'fewer than two')
    $r = Tool cmd --pid $g.id replay tap ids
    Check 'replay tap ids: none in an empty take' ($r.code -eq 0 -and $r.json.ids -eq 0)
    $r = Tool cmd --pid $g.id replay tap save loop-take
    Check 'replay tap save: an empty take is not written' ($r.code -ne 0 -and "$($r.json.error)" -match 'empty')
    Check 'replay tap save: no file is left behind' ($shots -ne '' -and
      -not (Test-Path -LiteralPath (Join-Path (Split-Path $shots) 'replays\loop-take.bf6take')))
    $r = Tool cmd --pid $g.id replay tap save ..\\up
    Check 'replay tap save: a name cannot leave the folder' ($r.code -ne 0 -and "$($r.json.error)" -match 'usage: replay tap')
    $r = Tool cmd --pid $g.id replay tap off
    Check 'replay tap off: off while it was never on is fine' ($r.code -eq 0 -and $r.json.on -eq $false)

    # replay player: a take put back onto the world needs the supported build's state streams, so
    # in the stand-in nothing is loaded, nothing is installed and nothing is touched.
    $r = Tool cmd --pid $g.id replay player
    Check 'replay player: nothing loaded or installed in another program' ($r.code -eq 0 -and
      $r.json.supported -eq $false -and $r.json.loaded -eq $false -and $r.json.installed -eq $false -and
      $r.json.playing -eq $false -and $r.json.set -eq 0 -and $r.json.swapped -eq 0)
    # Regression (2026-12-14, the game died twice): a take's objects were handed to the game's replay
    # reader. The player writes through the game's own setter only; the reader cannot be asked for.
    $r = Tool cmd --pid $g.id replay reader on
    Check 'replay reader: the game''s reader cannot be switched on' ($r.code -ne 0 -and "$($r.json.error)" -match 'usage: replay load')
    $r = Tool cmd --pid $g.id replay inplace on
    Check 'replay inplace: nor writing states where they lie' ($r.code -ne 0 -and "$($r.json.error)" -match 'usage: replay load')
    $r = Tool cmd --pid $g.id replay swap off
    Check 'replay swap off: the game''s own writes keep the game''s transform' ($r.code -eq 0 -and $r.json.swap -eq $false)
    $r = Tool cmd --pid $g.id replay swap on
    Check 'replay swap on: and carry the take''s again' ($r.code -eq 0 -and $r.json.swap -eq $true)
# replay census: the game's own writes, counted. Another program has no transform stream.
$r = Tool cmd --pid $g.id replay census state
Check 'replay census: off and nothing counted in another program' ($r.code -eq 0 -and $r.json.on -eq $false -and
  $r.json.counted -eq $false -and $r.json.calls.set -eq 0 -and $r.json.objects.world -eq 0)
$r = Tool cmd --pid $g.id replay census on
Check 'replay census on: refused where the transform stream is not the game''s' ($r.code -ne 0 -and "$($r.json.error)" -match 'transform stream|supported build')
$r = Tool cmd --pid $g.id replay census near 0 0 0
Check 'replay census near: says that nothing was counted' ($r.code -ne 0 -and "$($r.json.error)" -match 'nothing was counted')
$r = Tool cmd --pid $g.id replay census top nothing
Check 'replay census: a call it does not know is a usage error' ($r.code -ne 0 -and "$($r.json.error)" -match 'nothing was counted|usage: replay census')
$r = Tool cmd --pid $g.id replay census shift 5 0 1 0
Check 'replay census shift: only while the census is on' ($r.code -ne 0 -and "$($r.json.error)" -match 'census is not on')
# area: the mission's fence, made wide in the campaign. Another program has no fence, and nothing of
# it is written.
$r = Tool cmd --pid $g.id area
Check 'area: no fence in another program' ($r.code -eq 0 -and $r.json.supported -eq $false -and $r.json.areas -eq 0 -and $r.json.wide -eq 0)
$r = Tool cmd --pid $g.id area hold
Check 'area hold: nothing is made wide in another program' ($r.code -eq 0 -and $r.json.wide -eq 0 -and "$($r.json.note)" -eq '')
$r = Tool cmd --pid $g.id area release
Check 'area release: with nothing held nothing is put back' ($r.code -eq 0 -and $r.json.put_back -eq 0 -and $r.json.left -eq 0)
Check 'area release: and nothing is kept wide or found wide' ($r.code -eq 0 -and $r.json.kept -eq 0 -and $r.json.found -eq 0)
$r = Tool cmd --pid $g.id area wider
Check 'area: an unknown verb is a usage error' ($r.code -ne 0 -and "$($r.json.error)" -match 'usage: area')
# sandbox: the level read for its fences and the person's soldier kept from dying. In another
# program nothing is read, asked of the stage or written.
$r = Tool cmd --pid $g.id sandbox
Check 'sandbox: nothing of it in another program' ($r.code -eq 0 -and $r.json.supported -eq $false -and $r.json.health_net -eq $true -and $r.json.scans -eq 0 -and $r.json.given -eq 0)
$r = Tool cmd --pid $g.id sandbox tick
Check 'sandbox tick: no reading is asked for and no health is given in another program' ($r.code -eq 0 -and $r.json.scans -eq 0 -and $r.json.given -eq 0 -and $r.json.hits -eq 0 -and "$($r.json.soldier)" -eq '0x0')
$r = Tool cmd --pid $g.id sandbox health off
Check 'sandbox health off: the net is off' ($r.code -eq 0 -and $r.json.health_net -eq $false)
$r = Tool cmd --pid $g.id sandbox health on
Check 'sandbox health on: and on again' ($r.code -eq 0 -and $r.json.health_net -eq $true)
$r = Tool cmd --pid $g.id sandbox health maybe
Check 'sandbox: a bad word is a usage error' ($r.code -ne 0 -and "$($r.json.error)" -match 'usage: sandbox')

# flow: the mission's script held. In another program nothing looks at it and nothing is written.
$r = Tool cmd --pid $g.id flow
Check 'flow: nothing of it in another program' ($r.code -eq 0 -and $r.json.supported -eq $false -and $r.json.held -eq $false -and $r.json.looks -eq 0 -and $r.json.holds -eq 0 -and "$($r.json.director)" -eq '0x0')
$r = Tool cmd --pid $g.id flow hold
Check 'flow hold: the wish is taken and nothing is held in another program' ($r.code -eq 0 -and $r.json.wish -eq $true -and $r.json.held -eq $false -and $r.json.holds -eq 0)
$r = Tool cmd --pid $g.id flow release
Check 'flow release: and taken back' ($r.code -eq 0 -and $r.json.wish -eq $false -and $r.json.lets -eq 0)
$r = Tool cmd --pid $g.id flow maybe
Check 'flow: a bad word is a usage error' ($r.code -ne 0 -and "$($r.json.error)" -match 'usage: flow')
# scene: a take of what the game sets of its soldiers and vehicles. Another program has none of it.
$r = Tool cmd --pid $g.id scene state
Check 'scene: no take, nothing recorded or shown in another program' ($r.code -eq 0 -and $r.json.recording -eq $false -and
  $r.json.showing -eq $false -and $r.json.have -eq $false -and $r.json.ticks -eq 0 -and $r.json.given_sets -eq 0)
$r = Tool cmd --pid $g.id scene record
Check 'scene record: refused where the transform stream is not the game''s' ($r.code -ne 0 -and "$($r.json.error)" -match 'supported build')
$r = Tool cmd --pid $g.id scene play
Check 'scene play: says that there is no take' ($r.code -ne 0 -and "$($r.json.error)" -match 'no take to show')
$r = Tool cmd --pid $g.id scene end
Check 'scene end: says that nothing is being recorded' ($r.code -ne 0 -and "$($r.json.error)" -match 'no take is being recorded')
$r = Tool cmd --pid $g.id scene stop
Check 'scene stop: with nothing shown is no error' ($r.code -eq 0 -and $r.json.showing -eq $false)
$r = Tool cmd --pid $g.id scene play 0
Check 'scene play 0: a rate of nothing is refused' ($r.code -ne 0 -and "$($r.json.error)" -match 'rate')
$r = Tool cmd --pid $g.id scene at 1.5
Check 'scene at: says that there is no take' ($r.code -ne 0 -and "$($r.json.error)" -match 'no take to show')
$r = Tool cmd --pid $g.id scene at -1
Check 'scene at: a moment before the recording is refused' ($r.code -ne 0 -and "$($r.json.error)" -match 'seconds into the recording')
$r = Tool cmd --pid $g.id scene rest
Check 'scene rest: with nothing shown is no error and shows nothing' ($r.code -eq 0 -and $r.json.showing -eq $false -and $r.json.resting -eq $false)
$r = Tool cmd --pid $g.id scene state
Check 'scene: the view is the game''s own unless asked' ($r.code -eq 0 -and $r.json.view -eq 'own' -and $r.json.view_left -eq 0)
$r = Tool cmd --pid $g.id scene view take
Check 'scene view take: the take''s view is asked for' ($r.code -eq 0 -and $r.json.view -eq 'take')
$r = Tool cmd --pid $g.id scene view own
Check 'scene view own: and given back' ($r.code -eq 0 -and $r.json.view -eq 'own')
$r = Tool cmd --pid $g.id scene view sideways
Check 'scene view: another word is a usage error' ($r.code -ne 0 -and "$($r.json.error)" -match 'usage: scene record')
$r = Tool cmd --pid $g.id scene film
Check 'scene film: a film without a recorded scene says so' ($r.code -eq 0 -and $r.json.item -eq 0 -and $r.json.shown -eq $false -and
  $r.json.on -eq $true -and $r.json.end -eq 0)
$r = Tool cmd --pid $g.id scene film off
Check 'scene film off: kept, with nothing to hide' ($r.code -eq 0 -and $r.json.on -eq $false -and $r.json.shown -eq $false)
$r = Tool cmd --pid $g.id scene film on
Check 'scene film on: and on again' ($r.code -eq 0 -and $r.json.on -eq $true)
$r = Tool cmd --pid $g.id scene
Check 'scene: no verb is a usage error' ($r.code -ne 0 -and "$($r.json.error)" -match 'usage: scene record')
$r = Tool cmd --pid $g.id replay census
Check 'replay census: no verb is a usage error' ($r.code -ne 0 -and "$($r.json.error)" -match 'usage: replay census')
    $r = Tool cmd --pid $g.id replay play
    Check 'replay play: refused outside the supported build' ($r.code -ne 0 -and "$($r.json.error)" -match '1\.0\.387\.51411')
    $r = Tool cmd --pid $g.id replay seek 3
    Check 'replay seek: refused outside the supported build' ($r.code -ne 0 -and "$($r.json.error)" -match '1\.0\.387\.51411')
    $r = Tool cmd --pid $g.id replay load
    Check 'replay load: refused outside the supported build' ($r.code -ne 0 -and "$($r.json.error)" -match '1\.0\.387\.51411')
    $r = Tool cmd --pid $g.id replay play 0
    Check 'replay play: a rate of 0 is refused' ($r.code -ne 0 -and "$($r.json.error)" -match 'rate')
    $r = Tool cmd --pid $g.id replay sideways
    Check 'replay: an unknown word is a usage error' ($r.code -ne 0 -and "$($r.json.error)" -match 'usage: replay load')
    $r = Tool cmd --pid $g.id replay dry on
    Check 'replay dry on: the player only looks' ($r.code -eq 0 -and $r.json.dry -eq $true)
    $r = Tool cmd --pid $g.id replay dry off
    Check 'replay dry off: and writes again' ($r.code -eq 0 -and $r.json.dry -eq $false)
    $r = Tool cmd --pid $g.id replay stop
    Check 'replay stop: stopping while nothing is shown is fine' ($r.code -eq 0 -and $r.json.installed -eq $false -and
      $r.json.restored -eq $true)
    $r = Tool cmd --pid $g.id replay unload
    Check 'replay unload: nothing to let go is fine' ($r.code -eq 0 -and $r.json.loaded -eq $false)
    $r = Tool cmd --pid $g.id ui on
    Check 'ui: on twice is still on' ($r.code -eq 0 -and $r.json.visible -eq $true)
    $r = Tool cmd --pid $g.id ui off
    Check 'ui: switches off' ($r.code -eq 0 -and $r.json.visible -eq $false)
    $null = ReadWhen { U64Of (Tool cmd --pid $g.id r $g.drawnPixels 8) } { param($d) $d -eq 0 }
    Check 'ui off: the host''s frame is its own again' ((U64Of (Tool cmd --pid $g.id r $g.drawnPixels 8)) -eq 0)
    $s1 = (Tool cmd --pid $g.id ui state).json
    Start-Sleep -Milliseconds 300
    $s2 = (Tool cmd --pid $g.id ui state).json
    Check 'ui off: frames go by and none is drawn on' ($s2.frames -eq $s1.frames -and $s2.presents -gt $s1.presents)
    $r = Tool cmd --pid $g.id ui sideways
    Check 'ui: an unknown word is an error' ($r.code -ne 0 -and $r.json.ok -eq $false)
    $r = Tool cmd --pid $g.id frame stats
    Check 'frame stats: also with the editor down' ($r.code -eq 0 -and [math]::Abs($r.json.g - 0.4) -lt 0.01)
    $s3 = (Tool cmd --pid $g.id ui state).json
    Check 'frame stats: draws nothing into the frame' ($s3.frames -eq $s2.frames -and (U64Of (Tool cmd --pid $g.id r $g.drawnPixels 8)) -eq 0)

    # A fault inside the editor, as the walk tool's on Ctrl+Z was (2026-12-08): the director's lock
    # is let go, the host's frame is not held, and a new editor is drawn.
    $null = Tool cmd --pid $g.id ui on
    $null = ReadWhen { U64Of (Tool cmd --pid $g.id r $g.drawnPixels 8) } { param($d) $d -gt 500 }
    $before = (Tool cmd --pid $g.id ui state).json
    $r = Tool cmd --pid $g.id ui fault
    Check 'ui fault: asked for' ($r.code -eq 0 -and $r.json.ok -eq $true)
    Start-Sleep -Milliseconds 700
    $r = Tool cmd --pid $g.id film state --timeout 3000
    Check 'ui fault: the director''s lock is let go (film state answers)' ($r.code -eq 0 -and $null -ne $r.json)
    # Waited for, not slept on: the new editor's first frames come later on a busy machine, or with a
    # debugger on the stand-in (the fault goes to it first).
    $after = ReadWhen { (Tool cmd --pid $g.id ui state).json } { param($u) $u.frames -gt ($before.frames + 3) }
    Check 'ui fault: counted once, and the drawing is not switched off' ($after.editor_faults -eq ($before.editor_faults + 1) -and
      $after.editor_fault -eq '0xC0000005' -and "$($after.problem)" -eq '')
    $drawn = ReadWhen { U64Of (Tool cmd --pid $g.id r $g.drawnPixels 8) } { param($d) $d -gt 500 }
    Check 'ui fault: a new editor is drawn after it' ($after.frames -gt ($before.frames + 3) -and $drawn -gt 500)

    # Leaving with the interface up: the present call is the host's own again, and the host
    # goes on presenting.
    $null = Tool cmd --pid $g.id ui on
    $null = ReadWhen { U64Of (Tool cmd --pid $g.id r $g.drawnPixels 8) } { param($d) $d -gt 500 }
    Check 'ui: on again' ((U64Of (Tool cmd --pid $g.id r $g.drawnPixels 8)) -gt 500)
    # A film of vehicles alone, one with a drive, goes along to the next plugin too (core/film_carry.h
    # FilmWorthCarrying; regression, 2026-12-09: a film without keys, clips or actors was not carried).
    $carriedG = Join-Path ([Environment]::GetFolderPath('MyDocuments')) ("BF6 Director\carried-film-{0}.json" -f $g.id)
    $vehiclesOnly = '{"format":"bf6-director-film","version":1,"fps":60,"shots":[{"id":1,"name":"Shot 1","length":600,"items":[' +
      '{"id":1,"kind":"camera","name":"Camera 1"},' +
      '{"id":2,"kind":"vehicle","name":"Tank 1","kit":"Game/GlacierSP/Gameplay/Hardware/Vehicles/CustomazationAssets/CombatGround/' +
      'Vehicle_Abrams_SP","position":[0,0,0],"heading":0,"drives":[{"start":30,"points":[[0,0,-40],[20,0,-60]],"curve":0.6,' +
      '"speed":5,"rolling_start":false,"rolling_end":false}]}]}]}'
    $null = Tool cmd --pid $g.id film clear
    New-Item -ItemType Directory -Force -Path (Split-Path $carriedG) | Out-Null
    $written = [DateTimeOffset]::UtcNow.ToUnixTimeSeconds() - 1
    [IO.File]::WriteAllText($carriedG, "written $written`n$vehiclesOnly", (New-Object Text.UTF8Encoding $false))
    $before = ReadWhen { Tool cmd --pid $g.id film drive list 2 } { param($x) $x.code -eq 0 } 4
    Check 'film drive: a film of vehicles alone is opened from where a swap leaves it' ($before.code -eq 0 -and
      @($before.json.drives).Count -eq 1)
    $r = Tool eject --pid $g.id
    Check 'ui: eject with the interface up succeeds' ($r.code -eq 0 -and $r.json.ok -eq $true)
    Check 'film drive: a film of vehicles alone is kept for the next plugin' (Test-Path -LiteralPath $carriedG)
    Start-Sleep -Milliseconds 500
    Check 'ui: the host survives the plugin leaving' (-not $g.proc.HasExited)
    $r = Tool inject --pid $g.id --dll $dll
    Check 'ui: inject after leaving succeeds' ($r.code -eq 0 -and $r.json.ok -eq $true)
    $after = ReadWhen { Tool cmd --pid $g.id film drive list 2 } { param($x) $x.code -eq 0 } 4
    $was = @($before.json.drives)
    $now = @($after.json.drives)
    Check 'film drive: the next plugin has the vehicle and its drive as they were' ($after.code -eq 0 -and $now.Count -eq 1 -and
      $was.Count -eq 1 -and $now[0].start -eq $was[0].start -and $now[0].frames -eq $was[0].frames -and
      [math]::Abs($now[0].speed - 5) -lt 0.001 -and @($now[0].points).Count -eq 2)
    $f1 = U64Of (Tool cmd --pid $g.id r $g.frames 8)
    Start-Sleep -Milliseconds 700
    $f2 = U64Of (Tool cmd --pid $g.id r $g.frames 8)
    Check 'after leaving: the host goes on presenting' ($f2 -gt $f1)
    Check 'after leaving: the host''s frame is its own' ((U64Of (Tool cmd --pid $g.id r $g.drawnPixels 8)) -eq 0)
    $errors = U64Of (Tool cmd --pid $g.id r $g.gpuErrors 8)
    if ($errors -ne 0) { Write-Host "Direct3D: $((Tool cmd --pid $g.id str $g.gpuError 250).raw)" }
    Check 'Direct3D reported no error while the interface was drawn' ($errors -eq 0)
    if ($g.debugLayer -ne '1') { Write-Host 'NOTE the Direct3D debug layer is not installed: drawing errors were not looked for' }
  }
  Stop-Stub $g

  # 6. Launch: starts a process, passes arguments through, and can decline elevation.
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

  # A screenshot is the window's own picture. Where a window cannot give one, the picture
  # would have to be copied off the screen, and the screen shows whatever is in front of the
  # window: that copy is refused unless the window is the one in front. The stand-in never
  # takes the foreground, so here it is always refused.
  $shotPid = $r.json.pid
  $png = Join-Path $scratch 'shot.png'
  Remove-Item $png -ErrorAction SilentlyContinue
  $r = Tool shot --pid $shotPid --out $png
  $shotOk = $r.code -eq 0 -and $r.json.source -eq 'window' -and (Test-Path $png)
  Check 'shot: a window gives its own picture' $shotOk
  if (-not $shotOk) { Write-Host "  bf6d shot said: $($r.raw)" }
  Remove-Item $png -ErrorAction SilentlyContinue
  $r = Tool shot --pid $shotPid --out $png --screen
  Check 'shot: the screen is not copied for a window that is not in front' ($r.code -ne 0 -and
    "$($r.json.error)" -match 'front' -and -not (Test-Path $png))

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
  Stop-Stub $g
  Stop-Stub $busy
  Stop-Stub $dying
  foreach ($id in $launched) { Stop-Pid $id }
  # A film a stand-in's plugin kept for the next one (core/film_carry.h) is not left in Documents.
  foreach ($one in @($a, $b, $g, $busy)) {
    if ($one -and $one.id) {
      $kept = Join-Path ([Environment]::GetFolderPath('MyDocuments')) ("BF6 Director\carried-film-{0}.json" -f $one.id)
      Remove-Item -LiteralPath $kept -ErrorAction SilentlyContinue
    }
  }
}
# The game's own plugin may write it meanwhile (a game running beside the gate), so the file names the
# game that wrote it: never a stand-in.
$keptBy = 0
if ((KeptFilmStamp) -ne $keptBefore) {
  $line = @(Get-Content -LiteralPath $keptFilm -TotalCount 2 -ErrorAction SilentlyContinue)
  if ($line.Count -ge 2 -and $line[1] -match '^game (\d+)') { $keptBy = [int]$Matches[1] }
}
$standIns = @(@($a, $b, $g, $busy, $dying) | Where-Object { $_ -and $_.id } | ForEach-Object { [int]$_.id })
Check 'the film kept for after a crash is not a stand-in''s to write' (-not ($standIns -contains $keptBy))

if ($script:failures -eq 0) {
  Write-Host "PASS live_loop_tests ($($script:checks) checks)"
  exit 0
}
Write-Host "FAIL live_loop_tests ($($script:failures) of $($script:checks) checks failed)"
exit 1
