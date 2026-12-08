# Packs the catalog's pictures into one file for the plugin and the lab.
#
#   scripts/pack-portraits.ps1 -Source assets\portraits -Out build\gen\portraits.bin
#
# Every *.png in -Source is one kind of soldier's picture, named after the kit it shows
# (PDAISC_Squad_Assault_M01.png). src/core/portrait_pack.h says how the pack is laid out; the
# pictures go into it in the order of their names. A folder that is not there, or has no
# pictures, gives a pack of none. A picture of another size than a card's fails, and no pack is
# left behind.

param(
  [Parameter(Mandatory = $true)][string]$Source,
  [Parameter(Mandatory = $true)][string]$Out,
  [int]$Width = 160,
  [int]$Height = 200
)

$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Drawing

if (Test-Path -LiteralPath $Out) { Remove-Item -LiteralPath $Out -Force }

$names = [string[]]@()
if (Test-Path -LiteralPath $Source -PathType Container) {
  $names = [string[]]@(Get-ChildItem -LiteralPath $Source -Filter *.png -File | ForEach-Object { $_.BaseName })
}
# By the bytes of the names, so that the order is the same on every machine.
[Array]::Sort($names, [StringComparer]::Ordinal)

$stream = New-Object System.IO.MemoryStream
$writer = New-Object System.IO.BinaryWriter($stream)
$writer.Write([Text.Encoding]::ASCII.GetBytes('BF6DPORT'))
$writer.Write([uint32]1)
$writer.Write([uint32]$names.Length)
$writer.Write([uint32]$Width)
$writer.Write([uint32]$Height)

foreach ($name in $names) {
  if ($name.Length -gt 255 -or $name -notmatch '^[A-Za-z0-9_.-]+$') {
    throw "pack-portraits: '$name.png' is not a kit's name (letters, digits, '_', '-' and '.' only)."
  }
  $bitmap = New-Object System.Drawing.Bitmap((Join-Path $Source "$name.png"))
  try {
    if ($bitmap.Width -ne $Width -or $bitmap.Height -ne $Height) {
      throw "pack-portraits: $name.png is $($bitmap.Width)x$($bitmap.Height); a picture is ${Width}x$Height."
    }
    $writer.Write([uint32]$name.Length)
    $writer.Write([Text.Encoding]::ASCII.GetBytes($name))
    # Three bytes a pixel as Windows keeps them: blue, green, red, rows from the top.
    $whole = New-Object System.Drawing.Rectangle(0, 0, $Width, $Height)
    $bits = $bitmap.LockBits($whole, [System.Drawing.Imaging.ImageLockMode]::ReadOnly,
                             [System.Drawing.Imaging.PixelFormat]::Format24bppRgb)
    try {
      $row = New-Object byte[] ($Width * 3)
      for ($y = 0; $y -lt $Height; $y++) {
        [Runtime.InteropServices.Marshal]::Copy([IntPtr]::Add($bits.Scan0, $y * $bits.Stride), $row, 0, $row.Length)
        $writer.Write($row)
      }
    } finally {
      $bitmap.UnlockBits($bits)
    }
  } finally {
    $bitmap.Dispose()
  }
}

$writer.Flush()
$folder = Split-Path -Parent $Out
if ($folder -and -not (Test-Path -LiteralPath $folder)) { New-Item -ItemType Directory -Force -Path $folder | Out-Null }
[System.IO.File]::WriteAllBytes($Out, $stream.ToArray())
Write-Host "Packed $($names.Length) portraits into $Out"
