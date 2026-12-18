# Builds BF6 Director with MSVC `cl` directly (no CMake), then runs the offline gate.
#
#   scripts/build.ps1                       build what is out of date, run all offline tests
#   scripts/build.ps1 -Target tests         unit tests only
#   scripts/build.ps1 -Target plugin        plugin DLL only (what `bf6 reload` builds)
#   scripts/build.ps1 -Target ui            the editor interface and its stand-alone lab
#   scripts/build.ps1 -NoTests              build without running tests
#   scripts/build.ps1 -Clean                compile and link everything again
#   scripts/build.ps1 -DryRun               say what is out of date and why, and build nothing
#   scripts/build.ps1 -TestJobs 1           run the tests one at a time (3 at a time by default)
#
# Only what is out of date is compiled and linked: scripts/build-steps.ps1 says when that is. The
# tests run side by side, each with its output kept and printed whole, in the usual order. At the
# end the build says how long each step took (also in build\obj\<config>\times.txt).
#
# KinHook is found through -KinHookRoot, the KINHOOK_ROOT environment variable, or "kinhookRoot" in
# local.json at the repository root (see local.example.json).

param(
  [ValidateSet('all', 'tests', 'plugin', 'tool', 'ui')]
  [string]$Target = 'all',
  [ValidateSet('Release', 'Debug')]
  [string]$Config = 'Release',
  [string]$KinHookRoot,
  [switch]$NoTests,
  [switch]$Clean,
  [switch]$DryRun,
  [ValidateRange(1, 16)]
  [int]$TestJobs = 3
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
. (Join-Path $PSScriptRoot 'common.ps1')
. (Join-Path $PSScriptRoot 'build-steps.ps1')

$wholeBuild = [Diagnostics.Stopwatch]::StartNew()
$buildStarted = [DateTime]::UtcNow.Ticks
$times = New-Object Collections.Generic.List[object]
function Add-Time([string]$what, [double]$seconds) { $times.Add([pscustomobject]@{ what = $what; seconds = $seconds }) }

$wantTests = $Target -in 'all', 'tests'
$wantPlugin = $Target -in 'all', 'plugin'
$wantTool = $Target -in 'all', 'tool'
$wantUi = $Target -in 'all', 'ui'

$kinhookLib = $null
if ($wantPlugin) {
  if (-not $KinHookRoot) { $KinHookRoot = Get-Bf6Setting 'kinhookRoot' 'KINHOOK_ROOT' }
  if (-not $KinHookRoot -or -not (Test-Path (Join-Path $KinHookRoot 'include\kinhook\kinhook.hpp'))) {
    throw "KinHook not found. Pass -KinHookRoot, set KINHOOK_ROOT, or set kinhookRoot in local.json."
  }
  $kinhookLib = Join-Path $KinHookRoot "build\x64-$Config\kinhook.lib"
  if (-not (Test-Path $kinhookLib)) {
    if ($DryRun) { throw "KinHook is not built yet ($kinhookLib); a build would build it first." }
    Write-Host "Building KinHook (x64, $Config) first..." -ForegroundColor Cyan
    & powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $KinHookRoot 'scripts\build.ps1') -Arch x64 -Config $Config
    if ($LASTEXITCODE -ne 0 -or -not (Test-Path $kinhookLib)) { throw "KinHook build failed." }
  }
}

$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
if (-not (Test-Path $vswhere)) { throw "vswhere.exe not found; install the Visual Studio C++ build tools." }
$vsPath = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $vsPath) { throw "Visual Studio C++ x64 tools not found." }
$vcvars = Join-Path $vsPath 'VC\Auxiliary\Build\vcvarsall.bat'

# What the compiler and the linker are, as far as their output goes: an object made by another
# compiler, against another Windows SDK, or with other CL / _CL_ options is compiled again. (/MP in
# _CL_ only says how many files cl compiles at once.)
$vcVersion = "$(Get-Content -ErrorAction SilentlyContinue (Join-Path $vsPath 'VC\Auxiliary\Build\Microsoft.VCToolsVersion.default.txt'))".Trim()
$sdkRoot = Join-Path ${env:ProgramFiles(x86)} 'Windows Kits\10\Include'
$sdkVersion = ''
if (Test-Path $sdkRoot) {
  $sdkVersion = "$(Get-ChildItem -Path $sdkRoot -Directory | Where-Object { $_.Name -match '^\d+(\.\d+)+$' } |
    Sort-Object { [version]$_.Name } | Select-Object -Last 1 -ExpandProperty Name)"
}
$toolchain = "msvc $vcVersion; sdk $sdkVersion; CL=$env:CL; _CL_=$(("$env:_CL_" -replace '(?i)[/-]MP\d*', '').Trim())"
# The linker takes options from LINK and _LINK_ as well: a program made with others is made again.
$linkchain = "$toolchain; LINK=$env:LINK; _LINK_=$env:_LINK_"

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
  $sources | ForEach-Object { Get-ObjectPath $objDir $_ }
}
# cmd.exe takes no line longer than 8,191 characters and does not say so: the linker is handed
# what is left of the line and answers "cannot open file '||.obj'". A list of the tree's files
# grows with the tree and with the length of the path it sits under, so every such list goes to
# the compiler or the linker in a response file, and a line keeps a handful of paths
# (tests\build_plan_tests.py).
function FileList([string]$name, $files) {
  $path = [IO.Path]::Combine($objRoot, "$name.rsp")
  if (-not $DryRun) { [IO.File]::WriteAllLines($path, [string[]]@($files | ForEach-Object { '"' + $_ + '"' }), [Text.Encoding]::ASCII) }
  '@"' + $path + '"'
}

# The steps of this build: the ones that run now, and the plan of a build of this target that made
# everything again (plan-<target>.cmd, which nothing runs: tests\build_plan_tests.py measures its lines).
$steps = New-Object Collections.Generic.List[object]
$plan = New-Object Collections.Generic.List[string]
# Every file a step that runs now writes: what is made from one of them is made again too.
$written = @{}

# One folder of sources, one cl command: only the sources whose objects are out of date.
function Add-Compile([string]$name, [string[]]$sources, [string]$objDir, [string]$flags) {
  $depsDir = Join-Path $objDir 'deps'
  New-Item -ItemType Directory -Force -Path $depsDir | Out-Null
  $key = "cl $flags | $toolchain"
  $tail = "/Fo`"$objDir\\`" /sourceDependencies `"$depsDir`""
  $plan.Add("cl $flags $(FileList "$name-src.plan-$Target" $sources) $tail")
  $stale = Get-StaleSources $sources $objDir $key -All:$Clean
  if ($stale.Count -eq 0) { return }
  $todo = @($stale | ForEach-Object { $_[0] })
  foreach ($s in $todo) { $written[(Get-ObjectPath $objDir $s).ToLowerInvariant()] = $true }
  $steps.Add([pscustomobject]@{
    what = "cl $name ($($todo.Count) of $($sources.Count))"
    why = "$([IO.Path]::GetFileName($stale[0][0])): $($stale[0][1])"
    command = "cl $flags $(FileList "$name-src" $todo) $tail"
    compile = $true
    # What its record needs once it has run (Write-UnitRecord, called where the build runs).
    sources = $todo
    objDir = $objDir
    key = $key
  })
}

# A file made from others (a program, a library's resources) by one command. Steps of one -Group
# take one line of the times between them.
function Add-Made([string]$what, [string]$out, [string]$command, [string[]]$inputs, [string[]]$watch = @(), [string]$Group = '') {
  $plan.Add($command)
  $key = Get-StepKey "$command | $linkchain" $inputs
  $why = Get-MadeProblem $out $key $inputs $watch -All:$Clean
  if ($null -eq $why) {
    $upstream = @($inputs | Where-Object { $written.ContainsKey($_.ToLowerInvariant()) } | Select-Object -First 1)
    if ($upstream.Count) { $why = "$([IO.Path]::GetFileName($upstream[0])) is made again" }
  }
  if ($null -eq $why) { return }
  $written[$out.ToLowerInvariant()] = $true
  $steps.Add([pscustomobject]@{
    what = $what
    why = $why
    command = $command
    compile = $false
    group = $Group
    # What its record needs once it has run (Write-MadeRecord).
    out = $out
    key = $key
    inputs = $inputs
  })
}

$coreSrc = Sources 'src\core'
$coreObj = Objects $dirs.core $coreSrc
$coreObjList = FileList 'core-obj' $coreObj
Add-Compile 'core' $coreSrc $dirs.core "$common $inc"

# The catalog's pictures (assets\portraits, one PNG a kind of soldier) are packed into one file
# and go into the plugin and the lab as a resource (src\core\portrait_pack.h). The pack is made
# again only when a picture or the packer changed, and kept as it was when its bytes come out the
# same, so that nothing is linked again for it.
$assetsRes = $null
if ($wantPlugin -or $wantUi) {
  $gen = Join-Path $build 'gen'
  New-Item -ItemType Directory -Force -Path $gen | Out-Null
  $portraits = Join-Path $root 'assets\portraits'
  $pack = Join-Path $gen 'portraits.bin'
  $packer = Join-Path $PSScriptRoot 'pack-portraits.ps1'
  $pictures = @()
  if (Test-Path $portraits) { $pictures = @(Get-ChildItem -LiteralPath $portraits -Filter *.png -File | Sort-Object Name | ForEach-Object { $_.FullName }) }
  $packInputs = @($packer) + $pictures
  $packKey = Get-StepKey "pack-portraits $portraits" $packInputs
  $packWhy = Get-MadeProblem $pack $packKey $packInputs -All:$Clean
  if ($null -ne $packWhy -and -not $DryRun) {
    $packWatch = [Diagnostics.Stopwatch]::StartNew()
    $packStarted = [DateTime]::UtcNow.Ticks
    $fresh = Join-Path $gen 'portraits.new.bin'
    & $packer -Source $portraits -Out $fresh
    $same = (Test-Path $pack) -and ((Get-FileHash $pack).Hash -eq (Get-FileHash $fresh).Hash)
    if ($same) { Remove-Item -LiteralPath $fresh } else { Move-Item -LiteralPath $fresh -Destination $pack -Force }
    Write-MadeRecord $pack $packKey $packInputs $packStarted
    Add-Time 'pack the portraits' $packWatch.Elapsed.TotalSeconds
  } elseif ($null -ne $packWhy) {
    # A dry run makes no pack, so it counts the pack as made again: what is made from it is listed.
    Write-Host "  would pack the portraits: $packWhy"
    $written[$pack.ToLowerInvariant()] = $true
  }
  $vehiclePreviews = Join-Path $root 'assets\vehicle_previews'
  $vehiclePack = Join-Path $gen 'vehicle_previews.bin'
  $vehiclePictures = @()
  if (Test-Path $vehiclePreviews) { $vehiclePictures = @(Get-ChildItem -LiteralPath $vehiclePreviews -Filter *.png -File | Sort-Object Name | ForEach-Object { $_.FullName }) }
  $vPackInputs = @($packer) + $vehiclePictures
  $vPackKey = Get-StepKey "pack-portraits $vehiclePreviews 240x135" $vPackInputs
  $vPackWhy = Get-MadeProblem $vehiclePack $vPackKey $vPackInputs -All:$Clean
  if ($null -ne $vPackWhy -and -not $DryRun) {
    $vPackWatch = [Diagnostics.Stopwatch]::StartNew()
    $vPackStarted = [DateTime]::UtcNow.Ticks
    $vFresh = Join-Path $gen 'vehicle_previews.new.bin'
    & $packer -Source $vehiclePreviews -Out $vFresh -Width 240 -Height 135
    $vSame = (Test-Path $vehiclePack) -and ((Get-FileHash $vehiclePack).Hash -eq (Get-FileHash $vFresh).Hash)
    if ($vSame) { Remove-Item -LiteralPath $vFresh } else { Move-Item -LiteralPath $vFresh -Destination $vehiclePack -Force }
    Write-MadeRecord $vehiclePack $vPackKey $vPackInputs $vPackStarted
    Add-Time 'pack the vehicle previews' $vPackWatch.Elapsed.TotalSeconds
  } elseif ($null -ne $vPackWhy) {
    Write-Host "  would pack the vehicle previews: $vPackWhy"
    $written[$vehiclePack.ToLowerInvariant()] = $true
  }
  Reset-Stamps
  $assetsRes = Join-Path $gen 'assets.res'
  $rc = Join-Path $root 'src\ui\assets.rc'
  Add-Made 'rc assets' $assetsRes "rc /nologo /i `"$gen`" /fo `"$assetsRes`" `"$rc`"" @($rc, $pack, $vehiclePack)
}

# Dear ImGui is third-party code, built with its own warning level. The plugin draws with the
# Direct3D 12 backend (the game's), the stand-alone lab with Direct3D 11 and the Win32 one.
$imguiRoot = Join-Path $root 'third_party\imgui'
$iinc = "/I`"$imguiRoot`""
$imguiCoreSrc = @(Get-ChildItem -Path $imguiRoot -Filter *.cpp | Sort-Object Name | ForEach-Object { $_.FullName })
$imguiPluginSrc = $imguiCoreSrc + @(Join-Path $imguiRoot 'backends\imgui_impl_dx12.cpp')
$imguiLabSrc = $imguiCoreSrc + @((Join-Path $imguiRoot 'backends\imgui_impl_dx11.cpp'), (Join-Path $imguiRoot 'backends\imgui_impl_win32.cpp'))
if ($wantPlugin -or $wantUi) {
  $imguiSrc = @()
  if ($wantPlugin) { $imguiSrc += $imguiPluginSrc }
  if ($wantUi) { $imguiSrc += $imguiLabSrc }
  $imguiSrc = @($imguiSrc | Select-Object -Unique)
  $thirdParty = "/nologo /c /MP /std:c++17 /EHsc /W3 /DNOMINMAX /DWIN32_LEAN_AND_MEAN /DUNICODE /D_UNICODE $opt"
  Add-Compile 'imgui' $imguiSrc $dirs.imgui "$thirdParty $iinc"
}

# The editor (src\ui) is drawn by both: in the game by the plugin, on its own by the lab.
$uiSrc = Sources 'src\ui'
$uiObj = Objects $dirs.ui $uiSrc
if ($wantPlugin -or $wantUi) {
  Add-Compile 'ui' $uiSrc $dirs.ui "$common $inc $iinc"
}

if ($wantPlugin) {
  $src = Sources 'src\plugin'
  $obj = Objects $dirs.plugin $src
  $imguiObj = Objects $dirs.imgui $imguiPluginSrc
  $xinc = "/I`"$KinHookRoot\include`" /I`"$KinHookRoot\third_party\zydis\amalgamated-dist`" /DZYDIS_STATIC_BUILD /DZYCORE_STATIC_BUILD"
  Add-Compile 'plugin' $src $dirs.plugin "$common $inc $iinc $xinc"
  $inputs = @($obj) + @($uiObj) + @($imguiObj) + @($coreObj)
  $objList = FileList 'plugin-obj' $inputs
  $dll = Join-Path $dirs.outPlugin 'bf6director.dll'
  # /MAP: a crash dump's plugin offsets can be named from bf6director.map.
  Add-Made 'link bf6director.dll' $dll "link /nologo /DLL /MAP $objList `"$assetsRes`" `"$kinhookLib`" kernel32.lib user32.lib psapi.lib advapi32.lib d3d12.lib dxgi.lib dxguid.lib d3dcompiler.lib imm32.lib shell32.lib ole32.lib uuid.lib /OUT:`"$dll`" /IMPLIB:`"$($dirs.plugin)\bf6director.lib`"" ($inputs + @($assetsRes, $kinhookLib))
}

if ($wantTool) {
  $src = Sources 'src\tool'
  $obj = Objects $dirs.tool $src
  Add-Compile 'tool' $src $dirs.tool "$common $inc"
  $inputs = @($obj) + @($coreObj)
  $objList = FileList 'tool-obj' $inputs
  $exe = Join-Path $dirs.outTool 'bf6d.exe'
  Add-Made 'link bf6d.exe' $exe "link /nologo $objList kernel32.lib user32.lib gdi32.lib ole32.lib windowscodecs.lib psapi.lib /OUT:`"$exe`"" $inputs
}

if ($wantUi) {
  $imguiObj = Objects $dirs.imgui $imguiLabSrc
  $labSrc = Sources 'tools\ui-lab'
  $labObj = Objects $dirs.lab $labSrc
  Add-Compile 'lab' $labSrc $dirs.lab "$common $inc $iinc"
  $inputs = @($labObj) + @($uiObj) + @($imguiObj) + @($coreObj)
  $objList = FileList 'lab-obj' $inputs
  $exe = Join-Path $dirs.outUi 'bf6-ui-lab.exe'
  # tests\editor_pointer_tests.py skips a lab older than any file of src\ui, src\core or
  # tools\ui-lab, so the lab is linked again whenever one of them is newer than it.
  Add-Made 'link bf6-ui-lab.exe' $exe "link /nologo $objList `"$assetsRes`" kernel32.lib user32.lib gdi32.lib ole32.lib windowscodecs.lib d3d11.lib dxgi.lib d3dcompiler.lib dwmapi.lib imm32.lib shell32.lib uuid.lib /OUT:`"$exe`"" ($inputs + @($assetsRes)) `
    @((Join-Path $root 'src\ui'), (Join-Path $root 'src\core'), (Join-Path $root 'tools\ui-lab'))
}

# The tests: every source of tests\ in one cl command (so /MP compiles them side by side), then
# one program each. Each takes from a library of core only the parts it uses, which halves its link
# (the fifty programs give the same output linked either way).
$testExes = @()
if ($wantTests) {
  $testSrc = Sources 'tests'
  Add-Compile 'tests' $testSrc $dirs.tests "$common $inc /I`"$root\tests`""
  $coreLib = Join-Path $objRoot 'core.lib'
  Add-Made 'lib core.lib' $coreLib "lib /nologo $coreObjList /OUT:`"$coreLib`"" $coreObj
  foreach ($s in $testSrc) {
    $name = [IO.Path]::GetFileNameWithoutExtension($s)
    $o = Get-ObjectPath $dirs.tests $s
    $exe = Join-Path $dirs.outTests "$name.exe"
    Add-Made "link $name.exe" $exe "link /nologo `"$o`" `"$coreLib`" kernel32.lib user32.lib advapi32.lib /OUT:`"$exe`"" @($o, $coreLib) -Group 'link the tests'
    if ($name -like '*_tests') { $testExes += $exe }
  }
}

$setup = @(
  '@echo off',
  # vcvarsall looks for vswhere on PATH.
  "set `"PATH=%PATH%;$(Split-Path -Parent $vswhere)`"",
  "call `"$vcvars`" amd64 >nul || exit /b 1"
)

if ($DryRun) {
  if ($steps.Count -eq 0) { Write-Host "Up to date: nothing to compile or link ($Target, $Config)." }
  foreach ($s in $steps) { Write-Host "  $($s.what): $($s.why)" }
  return
}

$planFile = Join-Path $objRoot "plan-$Target.cmd"
Set-Content -Path $planFile -Value (@($setup) + @($plan | ForEach-Object { "$_ || exit /b 1" })) -Encoding ASCII

Write-Host "=== Building BF6 Director ($Target, $Config) ===" -ForegroundColor Cyan
if ($steps.Count -eq 0) {
  Write-Host 'Nothing to compile or link: everything is up to date.'
} else {
  # The command file marks each step as it starts (@@step n), so that the build knows how long
  # each took and which finished: only a step that finished leaves its record behind.
  $cmds = New-Object Collections.Generic.List[string]
  $cmds.AddRange([string[]]$setup)
  for ($i = 0; $i -lt $steps.Count; $i++) {
    $cmds.Add("echo @@step $i")
    $cmds.Add("$($steps[$i].command) || exit /b 1")
  }
  $cmds.Add("echo @@step $($steps.Count)")
  $bat = Join-Path $objRoot 'build.cmd'
  Set-Content -Path $bat -Value $cmds -Encoding ASCII
  $marks = @{}
  $started = [DateTime]::UtcNow.Ticks
  & cmd.exe /c "`"$bat`"" | ForEach-Object {
    if ("$_" -match '^@@step (\d+)\s*$') { $marks[[int]$Matches[1]] = [DateTime]::UtcNow.Ticks } else { $_ }
  }
  $code = $LASTEXITCODE
  if ($marks.ContainsKey(0)) { Add-Time 'vcvarsall' (($marks[0] - $started) / 1e7) }
  $groups = [ordered]@{}
  for ($i = 0; $i -lt $steps.Count; $i++) {
    if (-not ($marks.ContainsKey($i) -and $marks.ContainsKey($i + 1))) { break }
    # A compile is judged against the time the build started: a file written while it ran is
    # read again next time. A link against the time its own step started.
    $step = $steps[$i]
    if ($step.compile) { Write-UnitRecord $step.sources $step.objDir $step.key $started }
    else { Write-MadeRecord $step.out $step.key $step.inputs $marks[$i] }
    $seconds = ($marks[$i + 1] - $marks[$i]) / 1e7
    if ($steps[$i].group) {
      if (-not $groups.Contains($steps[$i].group)) { $groups[$steps[$i].group] = @(0, 0.0) }
      $groups[$steps[$i].group] = @(($groups[$steps[$i].group][0] + 1), ($groups[$steps[$i].group][1] + $seconds))
    } else {
      Add-Time $steps[$i].what $seconds
    }
  }
  foreach ($g in $groups.Keys) { Add-Time "$g ($($groups[$g][0]))" $groups[$g][1] }
  if ($code -ne 0) { throw "Build failed ($code)." }
}
# What was built, and when the build started: tests\build_plan_tests.py checks that a dry run of
# the same target then finds nothing to do, unless a source was written after that.
# Keep the actual include and library root for both dry runs, even when -KinHookRoot
# overrides local.json. A separate line preserves spaces in a checkout path.
Set-Content -Path (Join-Path $objRoot 'last-build.txt') -Value @("$Target $Config $buildStarted", "$KinHookRoot") -Encoding UTF8

function Write-Times {
  Add-Time 'in all' $wholeBuild.Elapsed.TotalSeconds
  $lines = @($times | ForEach-Object { "{0,7:N1} s  {1}" -f $_.seconds, $_.what })
  Write-Host '=== Times ===' -ForegroundColor Cyan
  $lines | ForEach-Object { Write-Host $_ }
  Set-Content -Path (Join-Path $objRoot 'times.txt') -Value @($times | ForEach-Object { "{0:F2}`t{1}" -f $_.seconds, $_.what }) -Encoding ASCII
}

if ($NoTests) { Write-Times; Write-Host 'Build finished (tests not run).' -ForegroundColor Green; return }

# The offline gate. The tests do not share files, so they run side by side ($TestJobs at a time,
# the longest of the last run first); each one's output is kept and printed whole, in the usual
# order (the C++ tests, the Python tests, the loop test), as soon as it and those before it are done.
$jobs = New-Object Collections.Generic.List[object]
if ($wantTests) {
  $exeCopy = Get-ChildItem -Path (Join-Path $root 're') -Filter 'bf6_sp_*.exe' -ErrorAction SilentlyContinue | Select-Object -First 1
  foreach ($exe in $testExes) {
    $line = "`"$exe`""
    if ((Split-Path -Leaf $exe) -eq 'game_build_tests.exe' -and $exeCopy) { $line += " `"$($exeCopy.FullName)`"" }
    $jobs.Add([pscustomobject]@{ name = (Split-Path -Leaf $exe); line = $line })
  }
  if (Get-Command py -ErrorAction SilentlyContinue) {
    foreach ($t in Get-ChildItem -Path (Join-Path $root 'tests') -Filter '*_tests.py' | Sort-Object Name) {
      $jobs.Add([pscustomobject]@{ name = $t.Name; line = "py -3.12 `"$($t.FullName)`"" })
    }
  } else {
    Write-Host 'SKIP Python tests: py launcher not found'
  }
}
if ($Target -eq 'all') {
  $jobs.Add([pscustomobject]@{ name = 'live_loop_tests.ps1'; line = "powershell -NoProfile -ExecutionPolicy Bypass -File `"$(Join-Path $root 'tests\live_loop_tests.ps1')`"" })
}

$failed = @()
# The Python tests that run labs side by side run as many at a time as the build runs tests.
$env:BF6_TEST_JOBS = "$TestJobs"
if ($jobs.Count) {
  $outDir = Join-Path $objRoot 'test-output'
  New-Item -ItemType Directory -Force -Path $outDir | Out-Null
  $timesFile = Join-Path $objRoot 'test-times.txt'
  $last = @{}
  if (Test-Path $timesFile) { foreach ($l in Get-Content $timesFile) { $f = $l.Split("`t"); if ($f.Count -eq 2) { $last[$f[1]] = [double]$f[0] } } }
  # Longest first. A test not timed before counts as long, and the later in the list the longer (the
  # loop test, then the Python tests, then the C++ ones).
  $order = @(0..($jobs.Count - 1) | Sort-Object { if ($last.ContainsKey($jobs[$_].name)) { -$last[$jobs[$_].name] } else { -1e9 } }, { -$_ })
  $cmdExe = Join-Path $env:WINDIR 'System32\cmd.exe'
  $running = @{}
  $results = @{}
  $nextJob = 0
  $printed = 0
  $testsWatch = [Diagnostics.Stopwatch]::StartNew()
  while ($printed -lt $jobs.Count) {
    while ($running.Count -lt $TestJobs -and $nextJob -lt $order.Count) {
      $i = $order[$nextJob++]
      $out = Join-Path $outDir ($jobs[$i].name + '.txt')
      $psi = New-Object Diagnostics.ProcessStartInfo $cmdExe
      $psi.Arguments = "/d /s /c `"$($jobs[$i].line) > `"$out`" 2>&1`""
      $psi.UseShellExecute = $false
      $psi.WorkingDirectory = $root
      $running[$i] = [pscustomobject]@{ proc = [Diagnostics.Process]::Start($psi); watch = [Diagnostics.Stopwatch]::StartNew(); out = $out }
    }
    $moved = $false
    foreach ($i in @($running.Keys)) {
      $r = $running[$i]
      if ($r.proc.HasExited) {
        $r.proc.WaitForExit()
        $results[$i] = [pscustomobject]@{ code = $r.proc.ExitCode; seconds = $r.watch.Elapsed.TotalSeconds; out = $r.out }
        $r.proc.Dispose()
        $running.Remove($i)
        $moved = $true
      }
    }
    while ($printed -lt $jobs.Count -and $results.ContainsKey($printed)) {
      $r = $results[$printed]
      if (Test-Path -LiteralPath $r.out) { Get-Content -LiteralPath $r.out }
      if ($r.code -ne 0) { $failed += $jobs[$printed].name }
      $printed++
      $moved = $true
    }
    if (-not $moved) { Start-Sleep -Milliseconds 50 }
  }
  Add-Time "tests, $TestJobs at a time" $testsWatch.Elapsed.TotalSeconds
  $slowest = @(0..($jobs.Count - 1) | Sort-Object { -$results[$_].seconds } | Select-Object -First 4)
  foreach ($i in $slowest) { Add-Time "  $($jobs[$i].name)" $results[$i].seconds }
  Set-Content -Path $timesFile -Value @(0..($jobs.Count - 1) | ForEach-Object { "{0:F2}`t{1}" -f $results[$_].seconds, $jobs[$_].name }) -Encoding ASCII
}
Write-Times
if ($failed.Count) { throw "Tests failed: $($failed -join ', ')" }
Write-Host '=== BF6 Director build and offline tests passed ===' -ForegroundColor Green
