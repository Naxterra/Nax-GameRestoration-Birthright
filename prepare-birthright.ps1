<#
.SYNOPSIS
Prepares a private Birthright working copy from a CD image and the Preservation Patch installer.
.EXAMPLE
.\prepare-birthright.ps1 -Disc C:\Games\Birthright.cue -Patch C:\Games\Birthrt-Preservation-Patch.exe
#>
param(
    [Parameter(Mandatory)][string]$Disc,
    [Parameter(Mandatory)][string]$Patch,
    [string]$GameFolder = (Join-Path $PSScriptRoot 'gamedata\birthright'),
    [string]$Unpacker = ''
)
$ErrorActionPreference = 'Stop'
$Disc = (Resolve-Path -LiteralPath $Disc).Path
$Patch = (Resolve-Path -LiteralPath $Patch).Path
if ((Test-Path -LiteralPath $GameFolder) -and (Get-ChildItem -LiteralPath $GameFolder -Force | Select-Object -First 1)) {
    throw 'Choose an empty game folder. Existing saves and settings will not be overwritten.'
}
if (-not $Unpacker) {
    $toolRoot = Join-Path $PSScriptRoot 'build\tools\innounp'
    New-Item -ItemType Directory -Force $toolRoot | Out-Null
    $archive = Join-Path $toolRoot 'innounp-2.zip'
    $expectedHash = 'F8E45C9676BEBC7D7570108AB572673B541FCF7A7D3D24A04319AC6B5315B4E8'
    if (-not (Test-Path -LiteralPath $archive)) {
        Invoke-WebRequest -Uri 'https://github.com/jrathlev/InnoUnpacker-Windows-GUI/releases/download/ui_2_2_13/innounp-2.zip' -OutFile $archive
    }
    if ((Get-FileHash -LiteralPath $archive -Algorithm SHA256).Hash -ne $expectedHash) {
        throw 'The innounp archive does not match the expected SHA-256 checksum.'
    }
    Expand-Archive -LiteralPath $archive -DestinationPath $toolRoot -Force
    $Unpacker = Join-Path $toolRoot 'innounp.exe'
}
$Unpacker = (Resolve-Path -LiteralPath $Unpacker).Path
$patchRoot = Join-Path $PSScriptRoot ('build\birthright\patch-' + [guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Force $patchRoot | Out-Null
try {
    & $Unpacker -x -y "-d$patchRoot" $Patch *> (Join-Path $patchRoot 'extraction.log')
    if ($LASTEXITCODE -ne 0) { throw "Unpacking the patch failed. See $patchRoot\extraction.log" }
    & python (Join-Path $PSScriptRoot 'tools\prepare_birthright.py') --disc $Disc --patch $patchRoot --output $GameFolder
    if ($LASTEXITCODE -ne 0) { throw 'Preparing Birthright failed.' }
} finally {
    if ($LASTEXITCODE -eq 0) {
        Remove-Item -LiteralPath $patchRoot -Recurse -Force -ErrorAction SilentlyContinue
    }
}
Write-Host "Prepared Birthright in $GameFolder. Build it with: .\build.ps1 -Game birthright -GameFolder `"$GameFolder`""
