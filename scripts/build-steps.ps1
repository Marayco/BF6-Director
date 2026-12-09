# What a build has to do again, and what a finished step leaves behind so that the next build can
# tell. Dot-sourced by scripts/build.ps1; tests/build_plan_tests.py tries every rule here on files
# of its own.
#
# A compiled object is up to date when all of this holds, and is compiled again otherwise:
#   - its folder's record (built.txt) says its folder was compiled with the flags asked for now
#     (the flags carry the compiler's version, the Windows SDK and the CL and _CL_ variables);
#   - the object is there with the write time and size the record gave it when its compile
#     finished: an object cut short by a build that was killed, or written by anything else, is not;
#   - its source and every header cl said it read (/sourceDependencies, deps\<source>.json) are
#     there, none was written after the compile that made the object started, and each has the
#     write time the record saw after that compile (a file put back with an older time is a change
#     too).
# A file made from others (a linked program, the resource file, the portraits' pack) is up to date
# when its record (<file>.built) holds the same command, the file has the write time and size the
# record gave it, and every input is the one the record lists, with the same write time and size,
# none of them written after that step started.

$script:Stamps = @{}

# Write time (UTC ticks) and size of a file, or $null when it is not there. Kept for the rest of
# the build's planning: Reset-Stamps forgets them once files have been written. A source reads a
# hundred headers and more, and a call of a PowerShell function costs some 100 us where a look in
# the table costs 5, so the loops over headers look in $script:Stamps first and call this only for
# a file not seen yet.
function Get-Stamp([string]$Path) {
  $key = $Path.ToLowerInvariant()
  if ($script:Stamps.ContainsKey($key)) { return $script:Stamps[$key] }
  $info = [IO.FileInfo]::new($Path)
  $stamp = $null
  if ($info.Exists) { $stamp = @([long]$info.LastWriteTimeUtc.Ticks, [long]$info.Length) }
  $script:Stamps[$key] = $stamp
  return $stamp
}
function Reset-Stamps { $script:Stamps = @{} }

# The headers a source read when it was last compiled, from cl's /sourceDependencies file (JSON:
# Data.Includes, every path in lower case), or $null when there is no such file. The list is read
# string by string (a path may hold a ']'), and unescaped in one go: a path holds no '"'.
function Read-Includes([string]$DepsFile) {
  if (-not [IO.File]::Exists($DepsFile)) { return $null }
  $text = [IO.File]::ReadAllText($DepsFile)
  $list = [regex]::Match($text, '"Includes"\s*:\s*\[((?:\s*"[^"\\]*(?:\\.[^"\\]*)*"\s*,?)*)\s*\]')
  if (-not $list.Success) { return $null }
  $parts = [regex]::Unescape($list.Groups[1].Value).Split('"')
  $paths = [Collections.Generic.List[string]]::new()
  for ($i = 1; $i -lt $parts.Length; $i += 2) { $paths.Add($parts[$i]) }
  return , $paths.ToArray()
}

function Get-ObjectPath([string]$ObjDir, [string]$Source) { [IO.Path]::Combine($ObjDir, [IO.Path]::GetFileNameWithoutExtension($Source) + '.obj') }
function Get-DepsPath([string]$ObjDir, [string]$Source) { [IO.Path]::Combine($ObjDir, 'deps', [IO.Path]::GetFileName($Source) + '.json') }

# A folder's record: the flags it was compiled with; for each source, when the compile that made its
# object started and the object's stamp after it; and the stamp of every file its objects were made
# from, as seen after the last compile in the folder. Lines of tab-separated fields:
#   flags  <flags>
#   object <source>  <started ticks>  <object ticks>  <object size>
#   input  <path>  <ticks>
function Read-UnitRecord([string]$ObjDir) {
  $record = @{ flags = $null; objects = @{}; inputs = @{} }
  $path = [IO.Path]::Combine($ObjDir, 'built.txt')
  if (-not [IO.File]::Exists($path)) { return $record }
  $objects = $record.objects
  $inputs = $record.inputs
  foreach ($line in [IO.File]::ReadAllLines($path)) {
    $f = $line.Split("`t")
    if ($f[0] -ceq 'input') { if ($f.Count -eq 3) { $inputs[$f[1].ToLowerInvariant()] = [long]$f[2] } }
    elseif ($f[0] -ceq 'object') { if ($f.Count -eq 5) { $objects[$f[1].ToLowerInvariant()] = @([long]$f[2], [long]$f[3], [long]$f[4]) } }
    elseif ($f[0] -ceq 'flags') { $record.flags = $line.Substring(6) }
  }
  return $record
}

# Why the object of a source is out of date, or $null when it is up to date.
function Get-ObjectProblem([string]$Source, [string]$ObjDir, $Record) {
  $entry = $Record.objects[$Source.ToLowerInvariant()]
  if ($null -eq $entry) { return 'not compiled here before' }
  $stamp = Get-Stamp (Get-ObjectPath $ObjDir $Source)
  if ($null -eq $stamp) { return 'no object' }
  if ($stamp[0] -ne $entry[1] -or $stamp[1] -ne $entry[2]) { return 'the object is not the one its compile left' }
  $includes = Read-Includes (Get-DepsPath $ObjDir $Source)
  if ($null -eq $includes) { return 'no list of the headers it read' }
  $stamps = $script:Stamps
  $inputs = $Record.inputs
  $started = $entry[0]
  foreach ($file in @($Source) + $includes) {
    $key = $file.ToLowerInvariant()
    $s = $stamps[$key]
    if ($null -eq $s) { $s = Get-Stamp $file }
    if ($null -eq $s) { return "$file is gone" }
    $seen = $inputs[$key]
    if ($s[0] -gt $started -or $null -eq $seen -or $seen -ne $s[0]) { return "$file changed" }
  }
  return $null
}

# The sources of one folder whose objects have to be compiled again, in the order given, each with
# the reason: an array of @(source, reason).
function Get-StaleSources([string[]]$Sources, [string]$ObjDir, [string]$Flags, [switch]$All) {
  $record = Read-UnitRecord $ObjDir
  $stale = New-Object Collections.Generic.List[object]
  foreach ($source in $Sources) {
    $why = if ($All) { 'everything is compiled again' }
           elseif ($null -eq $record.flags) { 'no record of a compile here' }
           elseif ($record.flags -cne $Flags) { 'other flags or another compiler' }
           else { Get-ObjectProblem $source $ObjDir $record }
    if ($null -ne $why) { $stale.Add(@($source, $why)) }
  }
  return , $stale.ToArray()
}

# After a compile in the folder finished: the objects it made get their stamps, and every file the
# folder's objects were made from its stamp as it is now. Sources compiled before and not now keep
# what the record said of them (a build of the plugin alone keeps the lab's Dear ImGui objects), but
# only while the old record still finds them up to date: the stamps written now would hide from the
# next build a header of theirs that changed to an older time (Dear ImGui unpacked from an archive).
function Write-UnitRecord([string[]]$Compiled, [string]$ObjDir, [string]$Flags, [long]$Started) {
  Reset-Stamps
  $old = Read-UnitRecord $ObjDir
  $entries = @{}
  $now = @{}
  foreach ($source in $Compiled) { $now[$source.ToLowerInvariant()] = $true }
  if ($old.flags -ceq $Flags) {
    foreach ($k in $old.objects.Keys) {
      if ($now.ContainsKey($k) -or $null -eq (Get-Stamp $k)) { continue }
      if ($null -eq (Get-ObjectProblem $k $ObjDir $old)) { $entries[$k] = $old.objects[$k] }
    }
  }
  foreach ($source in $Compiled) {
    $stamp = Get-Stamp (Get-ObjectPath $ObjDir $source)
    $key = $source.ToLowerInvariant()
    if ($null -eq $stamp) { $entries.Remove($key) } else { $entries[$key] = @($Started, $stamp[0], $stamp[1]) }
  }
  $lines = New-Object Collections.Generic.List[string]
  $lines.Add("flags`t$Flags")
  $inputs = [ordered]@{}
  $stamps = $script:Stamps
  foreach ($source in ($entries.Keys | Sort-Object)) {
    $entry = $entries[$source]
    $lines.Add("object`t$source`t$($entry[0])`t$($entry[1])`t$($entry[2])")
    $includes = Read-Includes (Get-DepsPath $ObjDir $source)
    if ($null -eq $includes) { continue }
    foreach ($file in @($source) + $includes) {
      $key = $file.ToLowerInvariant()
      if ($inputs.Contains($key)) { continue }
      $s = $stamps[$key]
      if ($null -eq $s) { $s = Get-Stamp $file }
      if ($null -ne $s) { $inputs[$key] = $s[0] }
    }
  }
  foreach ($k in $inputs.Keys) { $lines.Add("input`t$k`t$($inputs[$k])") }
  [IO.File]::WriteAllLines([IO.Path]::Combine($ObjDir, 'built.txt'), $lines, [Text.UTF8Encoding]::new($false))
}
# A short fingerprint of a step's command and the list of its inputs.
function Get-StepKey([string]$Command, [string[]]$Inputs) {
  $text = $Command + "`n" + (($Inputs | ForEach-Object { $_.ToLowerInvariant() }) -join "`n")
  $sha = [Security.Cryptography.SHA256]::Create()
  try { -join ($sha.ComputeHash([Text.Encoding]::UTF8.GetBytes($text)) | ForEach-Object { $_.ToString('x2') }) } finally { $sha.Dispose() }
}

# Why a file made from others has to be made again, or $null when it is up to date. $Watch names
# folders whose entries must all be older than the file (the UI lab: tests/editor_pointer_tests.py
# skips a lab older than any of them).
function Get-MadeProblem([string]$Out, [string]$Key, [string[]]$Inputs, [string[]]$Watch = @(), [switch]$All) {
  if ($All) { return 'everything is made again' }
  $stamp = Get-Stamp $Out
  if ($null -eq $stamp) { return 'not made yet' }
  $recordPath = "$Out.built"
  if (-not [IO.File]::Exists($recordPath)) { return 'no record of how it was made' }
  $started = $null; $outSeen = $null; $keySeen = $null
  $seen = @{}
  foreach ($line in [IO.File]::ReadAllLines($recordPath)) {
    $f = $line.Split("`t")
    switch ($f[0]) {
      'key'     { $keySeen = $f[1] }
      'started' { $started = [long]$f[1] }
      'out'     { $outSeen = @([long]$f[1], [long]$f[2]) }
      'input'   { if ($f.Count -eq 4) { $seen[$f[1].ToLowerInvariant()] = @([long]$f[2], [long]$f[3]) } }
    }
  }
  if ($keySeen -cne $Key) { return 'made another way, or from other files' }
  if ($null -eq $outSeen -or $outSeen[0] -ne $stamp[0] -or $outSeen[1] -ne $stamp[1]) { return 'not the file its step left' }
  $stamps = $script:Stamps
  foreach ($file in $Inputs) {
    $key = $file.ToLowerInvariant()
    $s = $stamps[$key]
    if ($null -eq $s) { $s = Get-Stamp $file }
    if ($null -eq $s) { return "$file is gone" }
    $was = $seen[$key]
    if ($null -eq $was -or $was[0] -ne $s[0] -or $was[1] -ne $s[1] -or $s[0] -gt $started) { return "$file changed" }
  }
  foreach ($folder in $Watch) {
    foreach ($entry in [IO.Directory]::GetFileSystemEntries($folder)) {
      if ([IO.File]::GetLastWriteTimeUtc($entry).Ticks -gt $stamp[0]) { return "$entry is newer" }
    }
  }
  return $null
}

# After a step that made a file finished: the file's stamp and its inputs' as they are now.
function Write-MadeRecord([string]$Out, [string]$Key, [string[]]$Inputs, [long]$Started) {
  Reset-Stamps
  $stamp = Get-Stamp $Out
  if ($null -eq $stamp) { return }
  $lines = New-Object Collections.Generic.List[string]
  $lines.Add("key`t$Key")
  $lines.Add("started`t$Started")
  $lines.Add("out`t$($stamp[0])`t$($stamp[1])")
  foreach ($file in $Inputs) {
    $s = Get-Stamp $file
    if ($null -ne $s) { $lines.Add("input`t$file`t$($s[0])`t$($s[1])") }
  }
  [IO.File]::WriteAllLines("$Out.built", $lines, [Text.UTF8Encoding]::new($false))
}
