[CmdletBinding()]
param(
    [switch]$SkipTests
)

$ErrorActionPreference = 'Stop'
$root = $PSScriptRoot
$build = Join-Path $root 'build'
New-Item -ItemType Directory -Force -Path $build | Out-Null

$zigCandidates = @(
    $env:ZIG,
    (Join-Path $root '..\tools\zig-0.13.0\zig-windows-x86_64-0.13.0\zig.exe'),
    (Join-Path $root '..\tools\zig\zig.exe'),
    (Join-Path $root 'tools\zig\zig.exe')
) | Where-Object { $_ -and (Test-Path -LiteralPath $_ -PathType Leaf) }
$zig = $zigCandidates | Select-Object -First 1
if (-not $zig) {
    $cmd = Get-Command zig.exe -ErrorAction SilentlyContinue
    if ($cmd) { $zig = $cmd.Source }
}
if (-not $zig) {
    throw 'Zig 0.13.0 was not found. Set ZIG to the full path of zig.exe or place it under tools\zig-0.13.0 in the workspace.'
}
$zig = (Resolve-Path -LiteralPath $zig).Path
Write-Host "Compiler: $zig"

$commonFlags = @(
    'c++', '-target', 'x86_64-windows-gnu', '-std=c++17', '-O2',
    '-Wno-macro-redefined', '-Wno-dll-attribute-on-redeclaration',
    '-Wno-unused-command-line-argument', '-DUNICODE', '-D_UNICODE', '-DWINVER=0x0A00',
    '-D_WIN32_WINNT=0x0A00', '-DNOMINMAX', '-DWIN32_LEAN_AND_MEAN',
    "-I$(Join-Path $root 'src')"
)
$systemLibs = @(
    '-ladvapi32', '-lshell32', '-lole32', '-loleaut32', '-luuid', '-luser32',
    '-lgdi32', '-lshlwapi', '-ld2d1', '-ldwrite', '-ltdh', '-lwindowscodecs', '-lcomctl32'
)

Push-Location $root
try {
    # Embed the application icon and other Win32 resources.
    $rc = Join-Path $root 'src\bytehound.rc'
    $res = Join-Path $build 'bytehound.res'
    & $zig rc /fo $res $rc
    if ($LASTEXITCODE -ne 0) { throw 'Resource compilation failed.' }

    $sources = @(
        'src\main.cpp', 'src\common.cpp', 'src\store.cpp', 'src\collector.cpp',
        'src\etw.cpp', 'src\service.cpp', 'src\probe.cpp', 'src\ui.cpp'
    ) | ForEach-Object { Join-Path $root $_ }
    $exe = Join-Path $build 'ByteHound.exe'
    $appArgs = $commonFlags + @('-municode', '-s', '-Wl,--subsystem,windows', '-o', $exe) + $sources + @($res) + $systemLibs
    Write-Host 'Building ByteHound.exe ...'
    & $zig @appArgs
    if ($LASTEXITCODE -ne 0) { throw 'Application link failed.' }
    $built = Get-Item -LiteralPath $exe
    Write-Host ("Built {0} ({1:N0} bytes)" -f $built.FullName, $built.Length)

    # Native single-file setup/uninstaller with the application and README embedded.
    $setupStage = Join-Path $build 'setup'
    New-Item -ItemType Directory -Force -Path $setupStage | Out-Null
    Copy-Item -LiteralPath $exe -Destination (Join-Path $setupStage 'payload.bin') -Force
    $setupRc = Join-Path $root 'installer\native\setup.rc'
    $setupRes = Join-Path $setupStage 'setup.res'
    & $zig rc /fo $setupRes $setupRc
    if ($LASTEXITCODE -ne 0) { throw 'Setup resource compilation failed.' }
    $setupExe = Join-Path $build 'ByteHoundSetup.exe'
    $setupSource = Join-Path $root 'installer\native\setup.cpp'
    Write-Host 'Building ByteHoundSetup.exe ...'
    & $zig @commonFlags @('-municode', '-s', '-Wl,--subsystem,windows', '-o', $setupExe, $setupSource, $setupRes) @('-lcomctl32', '-lole32', '-loleaut32', '-luuid', '-lshell32', '-ladvapi32', '-luser32', '-lgdi32')
    if ($LASTEXITCODE -ne 0) { throw 'Setup build failed.' }
    $setupBuilt = Get-Item -LiteralPath $setupExe
    Write-Host ("Built {0} ({1:N0} bytes)" -f $setupBuilt.FullName, $setupBuilt.Length)

    if (-not $SkipTests) {
        $testExe = Join-Path $build 'ByteHoundTests.exe'
        $testSources = @(
            'tests\test_store.cpp', 'src\common.cpp', 'src\store.cpp', 'src\collector.cpp'
        ) | ForEach-Object { Join-Path $root $_ }
        Write-Host 'Building tests ...'
        & $zig @commonFlags @('-o', $testExe) @testSources @('-ladvapi32', '-lshell32')
        if ($LASTEXITCODE -ne 0) { throw 'Test build failed.' }
        & $testExe
        if ($LASTEXITCODE -ne 0) { throw 'Tests failed.' }
    }
} finally {
    Pop-Location
}

Write-Host ("SHA256 {0}" -f (Get-FileHash -LiteralPath (Join-Path $build 'ByteHound.exe') -Algorithm SHA256).Hash)
