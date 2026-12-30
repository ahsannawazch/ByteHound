[CmdletBinding()]
param(
    [string]$Version = '1.0.0',
    [switch]$SkipBuild
)

$ErrorActionPreference = 'Stop'
$root = $PSScriptRoot
$dist = Join-Path $root 'dist'
$name = "ByteHound-$Version-win64"
$stage = Join-Path $dist $name
$zip = Join-Path $dist "$name.zip"

if (-not $SkipBuild) {
    & (Join-Path $root 'build.ps1')
    if ($LASTEXITCODE -ne 0 -and $null -ne $LASTEXITCODE) { throw 'Build failed.' }
}

$exe = Join-Path $root 'build\ByteHound.exe'
if (-not (Test-Path -LiteralPath $exe)) { throw "Built executable not found: $exe" }

New-Item -ItemType Directory -Force -Path $dist | Out-Null
if (Test-Path -LiteralPath $stage) {
    $resolved = (Resolve-Path -LiteralPath $stage).Path
    if (-not $resolved.StartsWith($dist, [System.StringComparison]::OrdinalIgnoreCase)) {
        throw "Refusing to remove unexpected path: $resolved"
    }
    Remove-Item -LiteralPath $resolved -Recurse -Force
}
New-Item -ItemType Directory -Force -Path $stage | Out-Null

Copy-Item -LiteralPath $exe -Destination (Join-Path $stage 'ByteHound.exe')
$setupExe = Join-Path $root 'build\ByteHoundSetup.exe'
if (-not (Test-Path -LiteralPath $setupExe -PathType Leaf)) { throw "Native setup executable not found: $setupExe" }
Copy-Item -LiteralPath $setupExe -Destination (Join-Path $stage "ByteHound-Setup-$Version.exe")
foreach ($file in 'Install.ps1', 'Install.cmd', 'Uninstall.ps1', 'Uninstall.cmd') {
    Copy-Item -LiteralPath (Join-Path $root "installer\$file") -Destination (Join-Path $stage $file)
}
Copy-Item -LiteralPath (Join-Path $root 'README.md') -Destination (Join-Path $stage 'README.md')
$docsSource = Join-Path $root 'docs\bytehound-dashboard.png'
if (Test-Path -LiteralPath $docsSource -PathType Leaf) {
    $docsStage = Join-Path $stage 'docs'
    New-Item -ItemType Directory -Force -Path $docsStage | Out-Null
    Copy-Item -LiteralPath $docsSource -Destination (Join-Path $docsStage 'bytehound-dashboard.png')
}

$checksums = Get-ChildItem -LiteralPath $stage -Recurse -File |
    Where-Object { $_.Name -ne 'SHA256SUMS.txt' } |
    Sort-Object FullName |
    ForEach-Object { '{0}  {1}' -f (Get-FileHash -LiteralPath $_.FullName -Algorithm SHA256).Hash.ToLowerInvariant(), $_.FullName.Substring($stage.Length + 1).Replace('\', '/') }
Set-Content -LiteralPath (Join-Path $stage 'SHA256SUMS.txt') -Value $checksums -Encoding ASCII

if (Test-Path -LiteralPath $zip) { Remove-Item -LiteralPath $zip -Force }
Add-Type -AssemblyName System.IO.Compression.FileSystem
[System.IO.Compression.ZipFile]::CreateFromDirectory($stage, $zip, [System.IO.Compression.CompressionLevel]::Optimal, $false)
$zipHash = (Get-FileHash -LiteralPath $zip -Algorithm SHA256).Hash.ToLowerInvariant()
Set-Content -LiteralPath "$zip.sha256" -Value "$zipHash  $(Split-Path -Leaf $zip)" -Encoding ASCII
Write-Host "Packaged: $zip"
Write-Host "SHA256:   $zipHash"
