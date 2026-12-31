[CmdletBinding()]
param(
    [string]$Version = '1.0.0',
    [switch]$SkipBuild
)

$ErrorActionPreference = 'Stop'
$root = $PSScriptRoot
$dist = Join-Path $root 'dist'
$name = "ByteHound-Setup-$Version.exe"

if (-not $SkipBuild) {
    & (Join-Path $root 'build.ps1')
    if ($LASTEXITCODE -ne 0 -and $null -ne $LASTEXITCODE) { throw 'Build failed.' }
}

$setupExe = Join-Path $root 'build\ByteHoundSetup.exe'
if (-not (Test-Path -LiteralPath $setupExe -PathType Leaf)) { throw "Native setup executable not found: $setupExe" }

New-Item -ItemType Directory -Force -Path $dist | Out-Null
$target = Join-Path $dist $name
Copy-Item -LiteralPath $setupExe -Destination $target -Force
$hash = (Get-FileHash -LiteralPath $target -Algorithm SHA256).Hash.ToLowerInvariant()
Set-Content -LiteralPath "$target.sha256" -Value "$hash  $name" -Encoding ASCII
Write-Host "Packaged: $target"
Write-Host "SHA256:   $hash"
