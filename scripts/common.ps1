# Shared helpers for the BF6 Director scripts. Dot-source this file.
#
# Machine-specific values (game folder, KinHook checkout, shared machine lock) live in
# local.json at the repository root, which git ignores. local.example.json documents the keys.

$script:Bf6Root = Split-Path -Parent $PSScriptRoot

function Get-Bf6Local {
  $path = Join-Path $script:Bf6Root 'local.json'
  if (Test-Path $path) { return Get-Content -Raw -Path $path | ConvertFrom-Json }
  return $null
}

# Value of a local setting: the environment variable wins, then local.json, then $Default.
function Get-Bf6Setting([string]$Key, [string]$EnvName, $Default = $null) {
  if ($EnvName) {
    $fromEnv = [Environment]::GetEnvironmentVariable($EnvName)
    if ($fromEnv) { return $fromEnv }
  }
  $local = Get-Bf6Local
  if ($local -and ($local.PSObject.Properties.Name -contains $Key) -and $local.$Key) { return $local.$Key }
  return $Default
}

function Get-Bf6Tool {
  $exe = Join-Path $script:Bf6Root 'build\tool\bf6d.exe'
  if (-not (Test-Path $exe)) { throw "bf6d.exe is not built. Run scripts/build.ps1 first." }
  return $exe
}
