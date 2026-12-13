# Record process health separately from the Director DLL, including an abrupt exit.
# A monitor started before the campaign may wait for it while the loader starts.
param([int]$ProcessId = 0, [int]$WaitSeconds = 120)
$ErrorActionPreference = 'Stop'
$until = [DateTime]::UtcNow.AddSeconds($WaitSeconds)
do {
  $found = @(Get-Process -Name bf6 -ErrorAction SilentlyContinue |
    Where-Object { !$ProcessId -or $_.Id -eq $ProcessId })
  if ($found.Count -gt 1) { throw 'Specify one campaign with -ProcessId.' }
  if ($found.Count -eq 1) { break }
  Start-Sleep -Milliseconds 500
} while ([DateTime]::UtcNow -lt $until)
if (!$found.Count) { throw 'No running campaign found.' }
$game = $found[0]
$null = $game.Handle
$folder = Join-Path $PSScriptRoot '..\build\live'
New-Item -ItemType Directory -Force -Path $folder | Out-Null
$path = Join-Path $folder ("host-{0}-{1}.csv" -f $game.Id, [DateTime]::UtcNow.ToString('yyyyMMdd-HHmmss-fff'))
$log = [IO.StreamWriter]::new($path, $false)
try {
  $log.AutoFlush = $true
  $log.WriteLine('utc,pid,working_bytes,private_bytes,threads,handles,cpu_ticks,exit')
  Write-Output $path
  while (!$game.WaitForExit(1000)) {
    $game.Refresh()
    try {
      $log.WriteLine((@([DateTime]::UtcNow.ToString('o'), $game.Id, $game.WorkingSet64,
        $game.PrivateMemorySize64, $game.Threads.Count, $game.HandleCount,
        $game.TotalProcessorTime.Ticks, '') -join ','))
    } catch {
      if (!$game.HasExited) { throw }
      break
    }
  }
  $log.WriteLine(('{0:o},{1},,,,,,{2}' -f [DateTime]::UtcNow, $game.Id, $game.ExitCode))
} finally {
  $log.Dispose()
  $game.Dispose()
}
