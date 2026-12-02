<#
.SYNOPSIS
Builds the native Windows Direct3D 12 bridge and launcher for Birthright: The Gorgon's Alliance.

.DESCRIPTION
Birthright retains its native 32-bit Windows engine from Preservation Patch 1.4.2.45810 and links it
to the local Direct3D 12 bridge (NXGDI.dll). Compiled executables stay local under build\birthright
because BirthrightEngine.exe is derived from the user's own prepared WINBR.EXE.

.EXAMPLE
.\build.ps1 -Tests

.EXAMPLE
.\build.ps1 -GameFolder gamedata\birthright
#>
param(
    [string]$GameFolder = "",
    [ValidateSet("Release", "Debug")]
    [string]$Configuration = "Release",
    [switch]$Tests
)

$ErrorActionPreference = "Stop"
$root = $PSScriptRoot

# Load the Visual Studio build environment.
$vswhere = Join-Path ${env:ProgramFiles(x86)} "Microsoft Visual Studio\Installer\vswhere.exe"
if (-not (Test-Path $vswhere)) { throw "Visual Studio Build Tools are missing. Install them with: winget install Microsoft.VisualStudio.BuildTools" }
$vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $vs) { throw "The C++ build tools are missing from Visual Studio Build Tools." }

# The C++ unit tests need no game files.
if ($Tests) {
    $vcvars64 = Join-Path $vs "VC\Auxiliary\Build\vcvars64.bat"
    cmd /c "`"$vcvars64`" >nul && set" | ForEach-Object {
        if ($_ -match "^([^=]+)=(.*)$") { Set-Item -Path "env:$($matches[1])" -Value $matches[2] }
    }
    $testBuild = Join-Path $root "build\tests"
    $testObjects = Join-Path $testBuild "obj"
    New-Item -ItemType Directory -Force $testObjects | Out-Null
    $testExe = Join-Path $testBuild "test_birthright.exe"
    $testFlags = @(
        "/nologo", "/std:c++20", "/EHsc", "/MT", "/W3", "/utf-8",
        "/DNOMINMAX", "/D_CRT_SECURE_NO_WARNINGS", "/DWIN32_LEAN_AND_MEAN",
        "/DUNICODE", "/D_UNICODE", "/I$root",
        "/Fo$($testObjects -replace '\\', '/')/", "/Fe$testExe", "/Od"
    )
    & cl.exe @testFlags (Join-Path $root "tests\cpp\test_birthright.cpp")
    if ($LASTEXITCODE -ne 0) { throw "Compiling the C++ unit tests failed." }
    & $testExe
    if ($LASTEXITCODE -ne 0) { throw "Some C++ unit tests failed." }
}

# The game build needs the user's own prepared Birthright folder.
if (-not $GameFolder) { $GameFolder = Join-Path $root "gamedata\birthright" }
if (-not (Test-Path $GameFolder)) {
    if ($Tests) { Write-Host "No game folder at $GameFolder, so only the tests ran."; exit 0 }
    throw "The game folder $GameFolder does not exist. Run .\prepare-birthright.ps1 first or pass -GameFolder."
}
$GameFolder = (Resolve-Path $GameFolder).Path

# Birthright's patched Windows engine is native x86; only its GDI presentation import is redirected.
$vcvars32 = Join-Path $vs "VC\Auxiliary\Build\vcvars32.bat"
cmd /c "`"$vcvars32`" >nul && set" | ForEach-Object {
    if ($_ -match "^([^=]+)=(.*)$") { Set-Item -Path "env:$($matches[1])" -Value $matches[2] }
}

$build = Join-Path $root "build\birthright"
$objects = Join-Path $build "obj"
New-Item -ItemType Directory -Force $objects | Out-Null
$optimize = if ($Configuration -eq "Release") { @("/O2") } else { @("/Od", "/Zi") }
$flags = @(
    "/nologo", "/std:c++20", "/EHsc", "/MT", "/W3", "/utf-8",
    "/DNOMINMAX", "/D_CRT_SECURE_NO_WARNINGS", "/DWIN32_LEAN_AND_MEAN",
    "/DUNICODE", "/D_UNICODE", "/I$root",
    "/Fo$($objects -replace '\\', '/')/"
) + $optimize

& cl.exe @flags /LD (Join-Path $root "games\birthright\bridge.cpp") (Join-Path $root "runtime\presenter.cpp") "/Fe$(Join-Path $build 'NXGDI.dll')" /link "/DEF:$(Join-Path $root 'games\birthright\naxgdi.def')" d3d12.lib dxgi.lib d3dcompiler.lib user32.lib gdi32.lib bcrypt.lib
if ($LASTEXITCODE -ne 0) { throw "Compiling the Birthright Direct3D 12 bridge failed." }

& cl.exe @flags (Join-Path $root "games\birthright\launcher.cpp") "/Fe$(Join-Path $build 'Birthright.exe')" /link /SUBSYSTEM:WINDOWS user32.lib shell32.lib
if ($LASTEXITCODE -ne 0) { throw "Compiling the Birthright launcher failed." }

& python (Join-Path $root "tools\link_birthright.py") (Join-Path $GameFolder "WINBR.EXE") (Join-Path $build "BirthrightEngine.exe")
if ($LASTEXITCODE -ne 0) { throw "Linking the private Birthright engine failed." }

"[Game]`r`nData=$GameFolder`r`n" | Set-Content -LiteralPath (Join-Path $build 'Birthright.ini') -Encoding unicode

foreach ($notice in @("LICENSE", "THIRD-PARTY-NOTICES.txt")) {
    $srcNotice = Join-Path $root $notice
    if (Test-Path $srcNotice) { Copy-Item $srcNotice (Join-Path $build $notice) -Force }
}

Write-Host "Built $(Join-Path $build 'Birthright.exe'). Game files: $GameFolder"
