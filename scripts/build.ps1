# Builds BF6 Director with MSVC `cl` directly (no CMake), then runs the offline gate.
#
#   scripts/build.ps1                       build everything, run all offline tests
#   scripts/build.ps1 -Target tests         unit tests only
#   scripts/build.ps1 -Target plugin        plugin DLL only
#   scripts/build.ps1 -Target ui            the editor interface and its stand-alone lab
#   scripts/build.ps1 -NoTests              build without running tests
#
# xHook is found through -XHookRoot, the XHOOK_ROOT environment variable, or "xhookRoot" in
# local.json at the repository root (see local.example.json).

param(
  [ValidateSet('all', 'tests', 'plugin', 'tool', 'ui')]
  [string]$Target = 'all',
  [ValidateSet('Release', 'Debug')]
  [string]$Config = 'Release',
  [string]$XHookRoot,
  [switch]$NoTests
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
. (Join-Path $PSScriptRoot 'common.ps1')

$wantTests = $Target -in 'all', 'tests'
$wantPlugin = $Target -in 'all', 'plugin'
$wantTool = $Target -in 'all', 'tool'
$wantUi = $Target -in 'all', 'ui'

$xhookLib = $null
if ($wantPlugin) {
  if (-not $XHookRoot) { $XHookRoot = Get-Bf6Setting 'xhookRoot' 'XHOOK_ROOT' }
  if (-not $XHookRoot -or -not (Test-Path (Join-Path $XHookRoot 'include\xhook\xhook.hpp'))) {
    throw "xHook not found. Pass -XHookRoot, set XHOOK_ROOT, or set xhookRoot in local.json."
  }
  $xhookLib = Join-Path $XHookRoot "build\x64-$Config\xhook.lib"
  if (-not (Test-Path $xhookLib)) {
    Write-Host "Building xHook (x64, $Config) first..." -ForegroundColor Cyan
    & powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $XHookRoot 'scripts\build.ps1') -Arch x64 -Config $Config
    if ($LASTEXITCODE -ne 0 -or -not (Test-Path $xhookLib)) { throw "xHook build failed." }
  }
}

$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
if (-not (Test-Path $vswhere)) { throw "vswhere.exe not found; install the Visual Studio C++ build tools." }
$vsPath = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $vsPath) { throw "Visual Studio C++ x64 tools not found." }
$vcvars = Join-Path $vsPath 'VC\Auxiliary\Build\vcvarsall.bat'

$build = Join-Path $root 'build'
$objRoot = Join-Path $build "obj\$Config"
$dirs = @{
  core   = Join-Path $objRoot 'core'
  plugin = Join-Path $objRoot 'plugin'
  tool   = Join-Path $objRoot 'tool'
  tests  = Join-Path $objRoot 'tests'
  imgui  = Join-Path $objRoot 'imgui'
  ui     = Join-Path $objRoot 'ui'
  lab    = Join-Path $objRoot 'ui-lab'
  outUi  = Join-Path $build 'ui'
  outPlugin = Join-Path $build 'plugin'
  outTool   = Join-Path $build 'tool'
  outTests  = Join-Path $build 'tests'
}
foreach ($d in $dirs.Values) { New-Item -ItemType Directory -Force -Path $d | Out-Null }

$opt = if ($Config -eq 'Release') { '/O2 /DNDEBUG /MT' } else { '/Od /Zi /MTd' }
$common = "/nologo /c /MP /std:c++17 /EHsc /W4 /WX /wd4100 /DNOMINMAX /DWIN32_LEAN_AND_MEAN /DUNICODE /D_UNICODE $opt"
$inc = "/I`"$root\src`""

function Sources([string]$dir) {
  Get-ChildItem -Path (Join-Path $root $dir) -Filter *.cpp | Sort-Object Name | ForEach-Object { $_.FullName }
}
function Objects([string]$objDir, $sources) {
  $sources | ForEach-Object { Join-Path $objDir ([IO.Path]::GetFileNameWithoutExtension($_) + '.obj') }
}
# cmd.exe takes no line longer than 8,191 characters and does not say so: the linker is handed
# what is left of the line and answers "cannot open file '||.obj'". A list of the tree's files
# grows with the tree and with the length of the path it sits under, so every such list goes to
# the compiler or the linker in a response file, and a line keeps a handful of paths
# (tests\build_plan_tests.py).
function FileList([string]$name, $files) {
  $path = Join-Path $objRoot "$name.rsp"
  Set-Content -Path $path -Value @($files | ForEach-Object { '"' + $_ + '"' }) -Encoding ASCII
  '@"' + $path + '"'
}

$coreSrc = Sources 'src\core'
$coreObj = Objects $dirs.core $coreSrc
$coreObjList = FileList 'core-obj' $coreObj

$cmds = @(
  '@echo off',
  # vcvarsall looks for vswhere on PATH.
  "set `"PATH=%PATH%;$(Split-Path -Parent $vswhere)`"",
  "call `"$vcvars`" amd64 >nul || exit /b 1",
  "cl $common $inc $(FileList 'core-src' $coreSrc) /Fo`"$($dirs.core)\\`" || exit /b 1"
)

# The catalog's pictures (assets\portraits, one PNG a kind of soldier) are packed into one file
# and go into the plugin and the lab as a resource (src\core\portrait_pack.h).
$assetsRes = $null
if ($wantPlugin -or $wantUi) {
  $gen = Join-Path $build 'gen'
  New-Item -ItemType Directory -Force -Path $gen | Out-Null
  & (Join-Path $PSScriptRoot 'pack-portraits.ps1') -Source (Join-Path $root 'assets\portraits') -Out (Join-Path $gen 'portraits.bin')
  $assetsRes = Join-Path $gen 'assets.res'
  $cmds += "rc /nologo /i `"$gen`" /fo `"$assetsRes`" `"$root\src\ui\assets.rc`" || exit /b 1"
}

# Dear ImGui is third-party code: built with its own warning level, and only when its
# objects are missing or older than its sources. The plugin draws with the Direct3D 12
# backend (the game's), the stand-alone lab with Direct3D 11 and the Win32 one.
$imguiRoot = Join-Path $root 'third_party\imgui'
$iinc = "/I`"$imguiRoot`""
$imguiCoreSrc = @(Get-ChildItem -Path $imguiRoot -Filter *.cpp | ForEach-Object { $_.FullName })
$imguiPluginSrc = $imguiCoreSrc + @(Join-Path $imguiRoot 'backends\imgui_impl_dx12.cpp')
$imguiLabSrc = $imguiCoreSrc + @((Join-Path $imguiRoot 'backends\imgui_impl_dx11.cpp'), (Join-Path $imguiRoot 'backends\imgui_impl_win32.cpp'))
if ($wantPlugin -or $wantUi) {
  $imguiSrc = @()
  if ($wantPlugin) { $imguiSrc += $imguiPluginSrc }
  if ($wantUi) { $imguiSrc += $imguiLabSrc }
  $imguiSrc = @($imguiSrc | Select-Object -Unique)
  $newestSource = (Get-ChildItem -Path $imguiRoot -Recurse -File | Sort-Object LastWriteTime | Select-Object -Last 1).LastWriteTime
  $stale = @($imguiSrc | Where-Object {
    $o = Join-Path $dirs.imgui ([IO.Path]::GetFileNameWithoutExtension($_) + '.obj')
    -not (Test-Path $o) -or (Get-Item $o).LastWriteTime -lt $newestSource
  })
  if ($stale) {
    $thirdParty = "/nologo /c /MP /std:c++17 /EHsc /W3 /DNOMINMAX /DWIN32_LEAN_AND_MEAN /DUNICODE /D_UNICODE $opt"
    $cmds += "cl $thirdParty $iinc $(FileList 'imgui-src' $stale) /Fo`"$($dirs.imgui)\\`" || exit /b 1"
  }
}

# The editor (src\ui) is drawn by both: in the game by the plugin, on its own by the lab.
$uiSrc = Sources 'src\ui'
$uiObj = Objects $dirs.ui $uiSrc
if ($wantPlugin -or $wantUi) {
  $cmds += "cl $common $inc $iinc $(FileList 'ui-src' $uiSrc) /Fo`"$($dirs.ui)\\`" || exit /b 1"
}

if ($wantPlugin) {
  $src = Sources 'src\plugin'
  $obj = Objects $dirs.plugin $src
  $imguiObj = Objects $dirs.imgui $imguiPluginSrc
  $xinc = "/I`"$XHookRoot\include`" /I`"$XHookRoot\third_party\zydis\amalgamated-dist`" /DZYDIS_STATIC_BUILD /DZYCORE_STATIC_BUILD"
  $cmds += "cl $common $inc $iinc $xinc $(FileList 'plugin-src' $src) /Fo`"$($dirs.plugin)\\`" || exit /b 1"
  $objList = FileList 'plugin-obj' (@($obj) + @($uiObj) + @($imguiObj) + @($coreObj))
  # /MAP: a crash dump's plugin offsets can be named from bf6director.map.
  $cmds += "link /nologo /DLL /MAP $objList `"$assetsRes`" `"$xhookLib`" kernel32.lib user32.lib psapi.lib advapi32.lib d3d12.lib dxgi.lib dxguid.lib d3dcompiler.lib imm32.lib shell32.lib ole32.lib uuid.lib /OUT:`"$($dirs.outPlugin)\bf6director.dll`" /IMPLIB:`"$($dirs.plugin)\bf6director.lib`" || exit /b 1"
}

if ($wantTool) {
  $src = Sources 'src\tool'
  $obj = Objects $dirs.tool $src
  $cmds += "cl $common $inc $(FileList 'tool-src' $src) /Fo`"$($dirs.tool)\\`" || exit /b 1"
  $objList = FileList 'tool-obj' (@($obj) + @($coreObj))
  $cmds += "link /nologo $objList kernel32.lib user32.lib gdi32.lib ole32.lib windowscodecs.lib psapi.lib /OUT:`"$($dirs.outTool)\bf6d.exe`" || exit /b 1"
}

if ($wantUi) {
  $imguiObj = Objects $dirs.imgui $imguiLabSrc
  $labSrc = Sources 'tools\ui-lab'
  $labObj = Objects $dirs.lab $labSrc
  $cmds += "cl $common $inc $iinc $(FileList 'lab-src' $labSrc) /Fo`"$($dirs.lab)\\`" || exit /b 1"
  $objList = FileList 'lab-obj' (@($labObj) + @($uiObj) + @($imguiObj) + @($coreObj))
  $cmds += "link /nologo $objList `"$assetsRes`" kernel32.lib user32.lib gdi32.lib ole32.lib windowscodecs.lib d3d11.lib dxgi.lib d3dcompiler.lib dwmapi.lib imm32.lib shell32.lib uuid.lib /OUT:`"$($dirs.outUi)\bf6-ui-lab.exe`" || exit /b 1"
}

$testExes = @()
if ($wantTests) {
  foreach ($s in (Sources 'tests')) {
    $name = [IO.Path]::GetFileNameWithoutExtension($s)
    $o = Join-Path $dirs.tests "$name.obj"
    $exe = Join-Path $dirs.outTests "$name.exe"
    $cmds += "cl $common $inc /I`"$root\tests`" `"$s`" /Fo`"$o`" || exit /b 1"
    $cmds += "link /nologo `"$o`" $coreObjList kernel32.lib user32.lib advapi32.lib /OUT:`"$exe`" || exit /b 1"
    if ($name -like '*_tests') { $testExes += $exe }
  }
}

$bat = Join-Path $objRoot 'build.cmd'
Set-Content -Path $bat -Value ($cmds -join "`r`n") -Encoding ASCII
Write-Host "=== Building BF6 Director ($Target, $Config) ===" -ForegroundColor Cyan
& cmd.exe /c "`"$bat`""
if ($LASTEXITCODE -ne 0) { throw "Build failed ($LASTEXITCODE)." }

if ($NoTests) { Write-Host 'Build finished (tests not run).' -ForegroundColor Green; return }

$failed = @()
if ($wantTests) {
  $exeCopy = Get-ChildItem -Path (Join-Path $root 're') -Filter 'bf6_sp_*.exe' -ErrorAction SilentlyContinue | Select-Object -First 1
  foreach ($exe in $testExes) {
    $testArgs = @()
    if ((Split-Path -Leaf $exe) -eq 'game_build_tests.exe' -and $exeCopy) { $testArgs += $exeCopy.FullName }
    & $exe @testArgs
    if ($LASTEXITCODE -ne 0) { $failed += (Split-Path -Leaf $exe) }
  }
  if (Get-Command py -ErrorAction SilentlyContinue) {
    foreach ($t in Get-ChildItem -Path (Join-Path $root 'tests') -Filter '*_tests.py') {
      & py -3.12 $t.FullName
      if ($LASTEXITCODE -ne 0) { $failed += $t.Name }
    }
  } else {
    Write-Host 'SKIP Python tests: py launcher not found'
  }
}
if ($Target -eq 'all') {
  & powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $root 'tests\live_loop_tests.ps1')
  if ($LASTEXITCODE -ne 0) { $failed += 'live_loop_tests.ps1' }
}
if ($failed.Count) { throw "Tests failed: $($failed -join ', ')" }
Write-Host '=== BF6 Director build and offline tests passed ===' -ForegroundColor Green
