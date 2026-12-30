<#
.SYNOPSIS
    Installs or upgrades ByteHound 1.0.0 on Windows 10 x64.

.DESCRIPTION
    Copies ByteHound.exe into the install folder, registers and starts the
    ByteHoundSvc Windows service (automatic start, restart on failure), adds a
    per-user tray auto-start entry and Start Menu shortcut, and launches the
    tray icon unless -NoLaunch is given.

    The script elevates itself through UAC when needed. It is safe to run again
    to repair or upgrade the installation. Usage journals already stored under
    %ProgramData%\ByteHound are never removed by this script.

.PARAMETER InstallDir
    Target folder. Must be an absolute local path ending in a folder named
    "ByteHound". Defaults to %ProgramFiles%\ByteHound.

.PARAMETER NoLaunch
    Do not start the tray icon when installation finishes. The service is still
    started and the tray auto-start entry is still registered.

.PARAMETER NoElevate
    Do not attempt to self-elevate. The script must already be running from an
    elevated (administrator) PowerShell process. Mainly for automation and
    testing.

.PARAMETER Quiet
    Suppress progress and the final summary. Errors are still written to
    stderr and reflected in the exit code.

.EXAMPLE
    .\Install.cmd

.EXAMPLE
    powershell.exe -NoProfile -ExecutionPolicy Bypass -File .\Install.ps1 -NoLaunch -Quiet

.NOTES
    Exit codes: 0 = success, 1 = failure. When self-elevation is used, the
    elevated child's exit code is returned.
#>
[CmdletBinding()]
param(
    [string]$InstallDir = $(if ($env:ProgramW6432) { Join-Path $env:ProgramW6432 'ByteHound' } else { Join-Path $env:ProgramFiles 'ByteHound' }),
    [switch]$NoLaunch,
    [switch]$NoElevate,
    [switch]$Quiet,
    [switch]$ElevatedChild
)

Set-StrictMode -Version 2.0
$ErrorActionPreference = 'Stop'

# ---------------------------------------------------------------------------
# Constants and script state
# ---------------------------------------------------------------------------
$script:AppVersion = '1.0.0'
$script:ServiceName = 'ByteHoundSvc'
$script:ServiceDisplayName = 'ByteHound Network Monitor'
$script:ServiceDescription = 'Measures internet traffic per application and records lightweight daily usage journals for ByteHound.'
$script:RunValueName = 'ByteHound'
$script:MarkerName = '.bytehound-install'
$script:ScriptDir = $PSScriptRoot
$script:RepoRoot = Split-Path -Parent $PSScriptRoot
$script:ElevatedChild = [bool]$ElevatedChild
$script:PowerShellExe = Join-Path $env:SystemRoot 'System32\WindowsPowerShell\v1.0\powershell.exe'
if (-not (Test-Path -LiteralPath $script:PowerShellExe -PathType Leaf)) {
    $script:PowerShellExe = 'powershell.exe'
}

# ---------------------------------------------------------------------------
# Output helpers
# ---------------------------------------------------------------------------
function Write-Info {
    param([string]$Message = '')
    if (-not $Quiet) {
        Write-Host $Message
    }
}

function Wait-BeforeElevatedWindowCloses {
    # When this process was started by our own UAC relaunch, keep the elevated
    # window open after an error so the user can read the message. Success
    # closes normally; the waiting parent repeats the summary.
    if (-not $script:ElevatedChild -or $Quiet -or -not [Environment]::UserInteractive) {
        return
    }
    try {
        if ([Console]::IsInputRedirected -or [Console]::IsOutputRedirected) {
            return
        }
        Write-Host ''
        [void](Read-Host 'Press Enter to close this window')
    } catch {
        # No usable console: nothing to pause.
    }
}

function Get-ProgramDataRoot {
    return (Join-Path $env:ProgramData 'ByteHound')
}

function Get-CollectorLogPath {
    return (Join-Path (Get-ProgramDataRoot) 'logs\collector.log')
}

function Get-CollectorLogTail {
    param([int]$Lines = 8)
    $logPath = Get-CollectorLogPath
    if (-not (Test-Path -LiteralPath $logPath -PathType Leaf)) {
        return $null
    }
    try {
        $tail = @(Get-Content -LiteralPath $logPath -Tail $Lines -Encoding UTF8 -ErrorAction Stop)
        if ($tail.Count -gt 0) {
            return ($tail -join [Environment]::NewLine)
        }
    } catch {
        # The log is diagnostic only; failing to read it must not hide the real error.
    }
    return $null
}

# ---------------------------------------------------------------------------
# General helpers
# ---------------------------------------------------------------------------
function Test-IsAdministrator {
    $identity = [Security.Principal.WindowsIdentity]::GetCurrent()
    $principal = New-Object Security.Principal.WindowsPrincipal($identity)
    return $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
}

function ConvertTo-QuotedArgument {
    # Quote one argument using the standard Windows CommandLineToArgvW rules so
    # Start-Process passes paths with spaces, quotes or trailing backslashes
    # through to the elevated powershell.exe unchanged.
    param([string]$Value)
    if ([string]::IsNullOrEmpty($Value)) {
        return '""'
    }
    if ($Value -notmatch '[\s"]') {
        return $Value
    }
    $builder = New-Object System.Text.StringBuilder
    [void]$builder.Append('"')
    $backslashes = 0
    foreach ($ch in $Value.ToCharArray()) {
        if ($ch -eq '\') {
            $backslashes++
        } elseif ($ch -eq '"') {
            [void]$builder.Append('\' * ($backslashes * 2 + 1))
            [void]$builder.Append('"')
            $backslashes = 0
        } else {
            if ($backslashes -gt 0) {
                [void]$builder.Append('\' * $backslashes)
                $backslashes = 0
            }
            [void]$builder.Append($ch)
        }
    }
    if ($backslashes -gt 0) {
        [void]$builder.Append('\' * ($backslashes * 2))
    }
    [void]$builder.Append('"')
    return $builder.ToString()
}

function Test-SamePath {
    param([string]$PathA, [string]$PathB)
    try {
        return [string]::Equals([IO.Path]::GetFullPath($PathA), [IO.Path]::GetFullPath($PathB), [StringComparison]::OrdinalIgnoreCase)
    } catch {
        return $false
    }
}

# ---------------------------------------------------------------------------
# Path / payload validation
# ---------------------------------------------------------------------------
function Resolve-InstallDir {
    param([string]$Path)
    if ([string]::IsNullOrWhiteSpace($Path)) {
        throw 'The install folder must not be empty.'
    }
    if ($Path.IndexOfAny([IO.Path]::GetInvalidPathChars()) -ge 0 -or $Path -match '[*?]') {
        throw "The install folder '$Path' contains characters that are not allowed."
    }
    # Require an absolute local drive path (C:\... or C:/...). This rejects
    # relative paths, drive-relative paths and UNC/device paths.
    if ($Path -notmatch '^[A-Za-z]:[\\/]') {
        throw "The install folder '$Path' must be an absolute local path such as C:\Program Files\ByteHound."
    }
    try {
        $full = [IO.Path]::GetFullPath($Path)
    } catch {
        throw "The install folder '$Path' is not a valid path: $($_.Exception.Message)"
    }
    $full = $full.TrimEnd('\', '/')
    if ($full.Length -eq 0 -or $full -match '^[A-Za-z]:$' -or $full.StartsWith('\\')) {
        throw "Refusing to use a drive root or network path as the install folder: '$Path'."
    }
    if ($full.IndexOf(':', 2) -ge 0) {
        throw "The install folder '$Path' is not a valid local folder path."
    }
    $leaf = [IO.Path]::GetFileName($full)
    if ($leaf -ine 'ByteHound') {
        throw "The install folder must end with a folder named 'ByteHound' (got '$full'). This keeps install, upgrade and uninstall limited to ByteHound's own folder."
    }
    return $full
}

function Assert-InstallDirReady {
    # Refuse to take over a foreign non-empty folder: uninstall later removes
    # the whole ByteHound folder, so it must contain only ByteHound files.
    param([string]$Path)
    if (-not (Test-Path -LiteralPath $Path)) {
        return
    }
    if (-not (Test-Path -LiteralPath $Path -PathType Container)) {
        throw "The install path '$Path' already exists but is not a folder. Remove that file manually or choose a different -InstallDir."
    }
    $item = Get-Item -LiteralPath $Path -Force -ErrorAction Stop
    if (($item.Attributes -band [IO.FileAttributes]::ReparsePoint) -ne 0) {
        throw "The install folder '$Path' is a junction or symbolic link. Choose a normal folder for ByteHound."
    }
    $hasMarker = Test-Path -LiteralPath (Join-Path $Path $script:MarkerName) -PathType Leaf
    $hasExe = Test-Path -LiteralPath (Join-Path $Path 'ByteHound.exe') -PathType Leaf
    $children = @(Get-ChildItem -LiteralPath $Path -Force -ErrorAction Stop)
    if ($children.Count -gt 0 -and -not $hasMarker) {
        # A legacy/manual install may consist only of our own payload files.
        # Anything else without the installer marker is treated as a foreign folder.
        $ownedNames = @('ByteHound.exe', 'README.md')
        $foreign = @($children | Where-Object { $ownedNames -notcontains $_.Name })
        if (-not $hasExe -or $foreign.Count -gt 0) {
            throw "The folder '$Path' already exists and does not look like a ByteHound installation. Choose an empty or new folder, or move its contents away first."
        }
    }
}

function Find-Payload {
    # Release zip layout first (files next to the scripts), then the repository
    # build output for development runs from installer\.
    $candidates = @(
        (Join-Path $script:ScriptDir 'ByteHound.exe'),
        (Join-Path $script:RepoRoot 'build\ByteHound.exe')
    )
    foreach ($candidate in $candidates) {
        if (Test-Path -LiteralPath $candidate -PathType Leaf) {
            $full = [IO.Path]::GetFullPath($candidate)
            if ((Get-Item -LiteralPath $full -Force -ErrorAction Stop).Length -le 0) {
                throw "The payload '$full' is empty. Rebuild ByteHound or re-extract the release zip, then try again."
            }
            return $full
        }
    }
    $tried = ($candidates | ForEach-Object { '  - ' + $_ }) -join [Environment]::NewLine
    throw "ByteHound.exe was not found. The installer looks next to Install.ps1 first (release package), then in the repository's build folder. Looked in:`n$tried`nBuild the app first (run .\build.ps1 from the repository root) or extract the complete release zip before installing."
}

function Find-Readme {
    $candidates = @(
        (Join-Path $script:ScriptDir 'README.md'),
        (Join-Path $script:RepoRoot 'README.md')
    )
    foreach ($candidate in $candidates) {
        if (Test-Path -LiteralPath $candidate -PathType Leaf) {
            return [IO.Path]::GetFullPath($candidate)
        }
    }
    return $null
}

# ---------------------------------------------------------------------------
# Service helpers (sc.exe is used for all configuration so quoting is explicit)
# ---------------------------------------------------------------------------
function Invoke-Sc {
    param(
        [Parameter(Mandatory = $true)][string[]]$Arguments,
        [switch]$AllowFailure
    )
    # sc.exe reports failures on stdout on some builds and stderr on others.
    # Run it with a local Continue preference so stderr never becomes a
    # terminating NativeCommandError before we can inspect the exit code.
    $previous = $ErrorActionPreference
    $ErrorActionPreference = 'Continue'
    try {
        $output = @(& sc.exe @Arguments 2>&1 | ForEach-Object { "$_" })
        $exitCode = $LASTEXITCODE
    } finally {
        $ErrorActionPreference = $previous
    }
    $text = (($output | Where-Object { $_ -ne $null }) -join ' ').Trim()
    if ($exitCode -ne 0 -and -not $AllowFailure) {
        throw "sc.exe $($Arguments[0]) failed (exit code $exitCode). $text"
    }
    return [pscustomobject]@{ ExitCode = $exitCode; Output = $output; Text = $text }
}

function Get-ByteHoundService {
    return (Get-Service -Name $script:ServiceName -ErrorAction SilentlyContinue)
}

function Register-ByteHoundService {
    param([string]$ExePath)

    # sc.exe expects every "option=" and its value as separate argv tokens.
    # Backslash-escaped quotes preserve the quoted executable path inside the
    # binPath value when Windows PowerShell 5.1 builds the native command line.
    $binPathValue = '\"' + $ExePath + '\" --service'
    $existing = Get-ByteHoundService
    try {
        if ($null -eq $existing) {
            [void](Invoke-Sc -Arguments @('create', $script:ServiceName, 'binPath=', $binPathValue, 'start=', 'auto', 'DisplayName=', $script:ServiceDisplayName))
        } else {
            [void](Invoke-Sc -Arguments @('config', $script:ServiceName, 'binPath=', $binPathValue, 'start=', 'auto', 'DisplayName=', $script:ServiceDisplayName))
        }
        [void](Invoke-Sc -Arguments @('description', $script:ServiceName, $script:ServiceDescription))
        # Restart after 5 s, 10 s and 30 s; reset the failure counter after a
        # quiet day. failureflag 1 also applies recovery when the service
        # reports SERVICE_STOPPED with a non-zero exit code (collector error).
        [void](Invoke-Sc -Arguments @('failure', $script:ServiceName, 'reset=', '86400', 'actions=', 'restart/5000/restart/10000/restart/30000'))
        [void](Invoke-Sc -Arguments @('failureflag', $script:ServiceName, '1'))
    } catch {
        throw "Unable to register or configure the ByteHound service ($($script:ServiceName)): $($_.Exception.Message)"
    }
}

function Stop-ByteHoundServiceGracefully {
    param([int]$TimeoutSeconds = 20)

    $deadline = [DateTime]::UtcNow.AddSeconds($TimeoutSeconds)
    $stopRequested = $false
    $stopResult = $null
    $lastStatus = 'Unknown'

    while ($true) {
        $service = Get-ByteHoundService
        if ($null -eq $service) {
            return
        }
        $lastStatus = [string]$service.Status
        if ($lastStatus -eq 'Stopped') {
            return
        }
        if ($lastStatus -eq 'Running' -and -not $stopRequested) {
            $stopResult = Invoke-Sc -Arguments @('stop', $script:ServiceName) -AllowFailure
            $stopRequested = $true
        }
        if ([DateTime]::UtcNow -ge $deadline) {
            break
        }
        Start-Sleep -Milliseconds 300
    }

    $details = "The ByteHound service ($($script:ServiceName)) did not stop within $TimeoutSeconds seconds (last state: $lastStatus)."
    if ($null -ne $stopResult -and $stopResult.ExitCode -ne 0 -and $stopResult.ExitCode -ne 1062) {
        $details += " sc.exe stop returned exit code $($stopResult.ExitCode): $($stopResult.Text)"
    }
    $details += " Collector log: $(Get-CollectorLogPath). Stop the service manually (sc.exe stop $($script:ServiceName)) or restart Windows, then try again."
    throw $details
}

function Start-ByteHoundService {
    param([int]$TimeoutSeconds = 15)

    $start = Invoke-Sc -Arguments @('start', $script:ServiceName) -AllowFailure
    $deadline = [DateTime]::UtcNow.AddSeconds($TimeoutSeconds)
    $lastStatus = 'Unknown'

    while ($true) {
        $service = Get-ByteHoundService
        if ($null -eq $service) {
            $lastStatus = 'not registered'
            break
        }
        $lastStatus = [string]$service.Status
        if ($lastStatus -eq 'Running') {
            return
        }
        if ([DateTime]::UtcNow -ge $deadline) {
            break
        }
        Start-Sleep -Milliseconds 250
    }

    $details = "The ByteHound service ($($script:ServiceName)) did not reach the Running state within $TimeoutSeconds seconds (last state: $lastStatus)."
    if ($start.ExitCode -ne 0 -and $start.ExitCode -ne 1056) {
        $details += " sc.exe start returned exit code $($start.ExitCode): $($start.Text)"
    }
    $details += " Collector log: $(Get-CollectorLogPath)"
    $tail = Get-CollectorLogTail -Lines 8
    if ($null -ne $tail) {
        $details += [Environment]::NewLine + 'Recent collector.log entries:' + [Environment]::NewLine + $tail
    }
    throw $details
}

# ---------------------------------------------------------------------------
# Process helpers (only ByteHound processes running from our install path)
# ---------------------------------------------------------------------------
function Get-InstalledByteHoundProcesses {
    param(
        [string]$ExePath,
        [switch]$ExcludeService
    )
    $result = @()
    $seen = @{}

    # Primary source: WMI/CIM gives the image path and command line, which lets
    # us tell the service (--service) apart from the tray/dashboard UI.
    try {
        $processes = @(Get-CimInstance -ClassName Win32_Process -Filter "Name = 'ByteHound.exe'" -ErrorAction Stop)
        foreach ($process in $processes) {
            $processId = [int]$process.ProcessId
            $commandLine = ''
            try { $commandLine = [string]$process.CommandLine } catch { $commandLine = '' }
            $isService = ($commandLine -match '(?i)(^|\s)--service(\s|$)')
            $processPath = $null
            try { $processPath = [string]$process.ExecutablePath } catch { $processPath = $null }
            if ([string]::IsNullOrEmpty($processPath)) {
                # WMI can omit the path; the .NET process API is a second source.
                try { $processPath = (Get-Process -Id $processId -ErrorAction Stop).Path } catch { $processPath = $null }
            }
            $seen[$processId] = $true
            if ($ExcludeService -and $isService) { continue }
            $result += [pscustomobject]@{ Id = $processId; IsService = $isService }
        }
    } catch {
        # WMI/CIM unavailable; the .NET-only pass below still finds matching images.
    }

    # Secondary pass with Get-Process: covers processes WMI omitted or could not
    # describe. Callers invoke this after the service has been stopped, so the
    # remaining ByteHound.exe images at the install path are tray/dashboard UI.
    foreach ($process in @(Get-Process -Name 'ByteHound' -ErrorAction SilentlyContinue)) {
        $processId = [int]$process.Id
        if ($seen.ContainsKey($processId)) { continue }
        if ($ExcludeService) {
            # Without a command line, never risk selecting a service that is
            # somehow still running; the service is managed through the SCM.
            $service = Get-ByteHoundService
            if ($null -ne $service -and [string]$service.Status -eq 'Running') { continue }
        }
        $seen[$processId] = $true
        $result += [pscustomobject]@{ Id = $processId; IsService = $false }
    }
    return @($result)
}

function Stop-ByteHoundUiProcesses {
    param(
        [string]$ExePath,
        [int]$TimeoutSeconds = 10
    )
    $stopped = 0
    $deadline = [DateTime]::UtcNow.AddSeconds($TimeoutSeconds)

    while ($true) {
        # The running service shares the image name, so never select it here.
        $targets = @(Get-InstalledByteHoundProcesses -ExePath $ExePath -ExcludeService)
        if ($targets.Count -eq 0) {
            return $stopped
        }
        foreach ($target in $targets) {
            if (Get-Process -Id $target.Id -ErrorAction SilentlyContinue) {
                try {
                    Stop-Process -Id $target.Id -Force -ErrorAction Stop
                    $stopped++
                } catch {
                    if (Get-Process -Id $target.Id -ErrorAction SilentlyContinue) {
                        throw "Unable to close the running ByteHound window or tray icon (PID $($target.Id)): $($_.Exception.Message) Exit ByteHound from the notification area and run the installer again."
                    }
                }
            }
        }
        if ([DateTime]::UtcNow -ge $deadline) {
            $remaining = @(Get-InstalledByteHoundProcesses -ExePath $ExePath -ExcludeService)
            if ($remaining.Count -eq 0) {
                return $stopped
            }
            throw "ByteHound is still running from '$ExePath' (PID $($remaining[0].Id)). Exit ByteHound from the notification area for every user, then run the installer again."
        }
        Start-Sleep -Milliseconds 250
    }
}

function Get-ByteHoundProcessIds {
    return @(Get-Process -Name 'ByteHound' -ErrorAction SilentlyContinue | ForEach-Object { [int]$_.Id })
}

function Wait-NewByteHoundProcess {
    # The service process is already running and is in $Baseline. A new
    # ByteHound PID after the launch request is the tray/UI process.
    param(
        [int[]]$Baseline = @(),
        [int]$TimeoutSeconds = 6
    )
    $deadline = [DateTime]::UtcNow.AddSeconds($TimeoutSeconds)
    $found = $null
    while ([DateTime]::UtcNow -lt $deadline) {
        $current = @(Get-ByteHoundProcessIds)
        $new = @($current | Where-Object { $Baseline -notcontains $_ })
        if ($new.Count -gt 0) {
            $found = [int]$new[0]
            break
        }
        Start-Sleep -Milliseconds 150
    }
    if ($null -eq $found) {
        return $false
    }
    # Make sure the new process is not a crash-and-exit flash.
    Start-Sleep -Milliseconds 700
    return [bool](Get-Process -Id $found -ErrorAction SilentlyContinue)
}

function Start-ByteHoundTray {
    param(
        [string]$ExePath,
        [string]$WorkingDirectory,
        [int]$TimeoutSeconds = 6
    )
    $baseline = @(Get-ByteHoundProcessIds)
    $shellLaunched = $false
    $shellError = ''
    $shell = $null
    try {
        # Shell.Application is hosted by the logged-on desktop shell, so the
        # tray starts with the user's normal (non-elevated) token.
        $shell = New-Object -ComObject Shell.Application
        $shell.ShellExecute($ExePath, '--tray --startup', $WorkingDirectory, 'open', 1)
        $shellLaunched = $true
    } catch {
        $shellError = $_.Exception.Message
    } finally {
        if ($null -ne $shell) {
            try { [void][Runtime.InteropServices.Marshal]::ReleaseComObject($shell) } catch { }
        }
    }
    if ($shellLaunched -and (Wait-NewByteHoundProcess -Baseline $baseline -TimeoutSeconds $TimeoutSeconds)) {
        return 'shell'
    }

    # Fallback if the desktop shell could not launch it. This may start the tray
    # elevated for the current session; the Run entry starts it normally at the
    # next sign-in.
    $startError = ''
    try {
        Start-Process -FilePath $ExePath -ArgumentList @('--tray', '--startup') -WorkingDirectory $WorkingDirectory -ErrorAction Stop
    } catch {
        $startError = $_.Exception.Message
    }
    if (Wait-NewByteHoundProcess -Baseline $baseline -TimeoutSeconds $TimeoutSeconds) {
        return 'direct'
    }

    $detailParts = @()
    if ($shellError) { $detailParts += "shell launch error: $shellError" }
    if ($startError) { $detailParts += "fallback launch error: $startError" }
    $detailText = ''
    if ($detailParts.Count -gt 0) { $detailText = ' (' + ($detailParts -join '; ') + ')' }
    throw "ByteHound was installed and its service is running, but the tray icon did not start$detailText. Sign out and back in, or start ByteHound from the Start Menu."
}

# ---------------------------------------------------------------------------
# Per-user integration
# ---------------------------------------------------------------------------
function Set-ByteHoundRunEntry {
    param([string]$ExePath)
    $runKey = 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Run'
    $value = '"' + $ExePath + '" --tray --startup'
    try {
        if (-not (Test-Path -LiteralPath $runKey)) {
            [void](New-Item -Path $runKey -Force -ErrorAction Stop)
        }
        [void](New-ItemProperty -LiteralPath $runKey -Name $script:RunValueName -Value $value -PropertyType String -Force -ErrorAction Stop)
    } catch {
        throw "Unable to register tray auto-start under HKCU\Software\Microsoft\Windows\CurrentVersion\Run: $($_.Exception.Message)"
    }
}

function Set-ByteHoundShortcut {
    param(
        [string]$ExePath,
        [string]$WorkingDirectory
    )
    $programsDir = Join-Path $env:APPDATA 'Microsoft\Windows\Start Menu\Programs'
    $shortcutPath = Join-Path $programsDir 'ByteHound.lnk'
    $shell = $null
    $shortcut = $null
    try {
        if (-not (Test-Path -LiteralPath $programsDir -PathType Container)) {
            [void](New-Item -ItemType Directory -Path $programsDir -Force -ErrorAction Stop)
        }
        $shell = New-Object -ComObject WScript.Shell
        $shortcut = $shell.CreateShortcut($shortcutPath)
        $shortcut.TargetPath = $ExePath
        $shortcut.Arguments = ''
        $shortcut.WorkingDirectory = $WorkingDirectory
        $shortcut.IconLocation = "$ExePath,0"
        $shortcut.Description = 'ByteHound - internet traffic per application'
        $shortcut.Save()
    } catch {
        throw "Unable to create the Start Menu shortcut at '$shortcutPath': $($_.Exception.Message)"
    } finally {
        if ($null -ne $shortcut) {
            try { [void][Runtime.InteropServices.Marshal]::ReleaseComObject($shortcut) } catch { }
        }
        if ($null -ne $shell) {
            try { [void][Runtime.InteropServices.Marshal]::ReleaseComObject($shell) } catch { }
        }
    }
    if (-not (Test-Path -LiteralPath $shortcutPath -PathType Leaf)) {
        throw "The Start Menu shortcut was not created at '$shortcutPath'."
    }
    return $shortcutPath
}

# ---------------------------------------------------------------------------
# Summary
# ---------------------------------------------------------------------------
function Write-InstallSummary {
    param(
        [string]$InstallDirFull,
        [bool]$TrayRunning,
        [bool]$TraySkipped
    )
    if ($Quiet) {
        return
    }
    $dataRoot = Get-ProgramDataRoot
    Write-Host ''
    Write-Host 'ByteHound is installed.'
    Write-Host "  Install path : $InstallDirFull"
    Write-Host "  Service      : $($script:ServiceName) - Running (automatic start; restarts on failure)"
    Write-Host "  Usage data   : $(Join-Path $dataRoot 'data')"
    Write-Host "  Logs         : $(Join-Path $dataRoot 'logs\collector.log')"
    Write-Host '  Autostart    : HKCU Run entry and Start Menu shortcut for the installing account'
    if ($TraySkipped) {
        Write-Host '  Tray         : not launched (-NoLaunch); it will start at the next sign-in'
    } elseif ($TrayRunning) {
        Write-Host '  Tray         : running in the notification area'
    } else {
        Write-Host '  Tray         : not running'
    }
    if (-not $TraySkipped) {
        Write-Host ''
        Write-Host 'Look for the ByteHound icon in the notification area (you may need to click the overflow arrow).'
    }
}

# ---------------------------------------------------------------------------
# Main
# ---------------------------------------------------------------------------
try {
    $isAdmin = Test-IsAdministrator
    $installDirFull = Resolve-InstallDir -Path $InstallDir
    $payloadPath = Find-Payload

    if (-not $isAdmin -and -not $NoElevate) {
        # --- Self-elevate once, wait for the elevated installer, then relay its result.
        $argParts = @(
            '-NoProfile',
            '-ExecutionPolicy', 'Bypass',
            '-File', (ConvertTo-QuotedArgument $PSCommandPath),
            '-NoElevate',
            '-ElevatedChild',
            '-InstallDir', (ConvertTo-QuotedArgument $installDirFull)
        )
        if ($NoLaunch) { $argParts += '-NoLaunch' }
        if ($Quiet) { $argParts += '-Quiet' }
        $argumentString = $argParts -join ' '

        $child = $null
        try {
            $child = Start-Process -FilePath $script:PowerShellExe -Verb RunAs -ArgumentList $argumentString -Wait -PassThru -ErrorAction Stop
        } catch {
            throw "Administrator rights are required to install ByteHound, and elevation was cancelled or failed. $($_.Exception.Message)"
        }
        if ($null -eq $child) {
            throw 'Elevation did not start an installer process. No changes were made.'
        }
        $childCode = [int]$child.ExitCode
        if ($childCode -ne 0) {
            [Console]::Error.WriteLine("ByteHound installer: installation failed (exit code $childCode).")
            exit $childCode
        }
        # The elevated window has closed; repeat the essentials in this console.
        Write-InstallSummary -InstallDirFull $installDirFull -TrayRunning (-not $NoLaunch) -TraySkipped ([bool]$NoLaunch)
        exit 0
    }

    if (-not $isAdmin) {
        throw 'Administrator rights are required to install ByteHound. Run Install.cmd and accept the UAC prompt, or start PowerShell as administrator. -NoElevate only works when the current process is already elevated.'
    }

    $exePath = Join-Path $installDirFull 'ByteHound.exe'
    $readmePath = Find-Readme
    $dataRoot = Get-ProgramDataRoot

    Write-Info "ByteHound $($script:AppVersion) installer"
    Write-Info "  Payload : $payloadPath"
    Write-Info "  Target  : $installDirFull"
    Write-Info ''

    # Validate the target before touching an existing installation.
    Assert-InstallDirReady -Path $installDirFull

    Write-Info 'Stopping the ByteHound service (if installed and running)...'
    Stop-ByteHoundServiceGracefully -TimeoutSeconds 20

    Write-Info 'Closing running ByteHound windows and tray icons...'
    $closedUi = Stop-ByteHoundUiProcesses -ExePath $exePath -TimeoutSeconds 10

    Write-Info 'Copying program files...'
    if (-not (Test-Path -LiteralPath $installDirFull -PathType Container)) {
        [void](New-Item -ItemType Directory -Path $installDirFull -Force -ErrorAction Stop)
    }

    # Marker written before any binary so an interrupted install can still be
    # recognized (and safely removed) by Uninstall.ps1.
    $markerPath = Join-Path $installDirFull $script:MarkerName
    Set-Content -LiteralPath $markerPath -Value @("ByteHound $($script:AppVersion)", 'Installed by Install.ps1') -Encoding ASCII -Force -ErrorAction Stop

    if (Test-SamePath $payloadPath $exePath) {
        Write-Info '  ByteHound.exe is already in place at the target path; skipping the copy.'
    } else {
        $stagingPath = Join-Path $installDirFull ('ByteHound.exe.' + [Guid]::NewGuid().ToString('N') + '.tmp')
        try {
            Copy-Item -LiteralPath $payloadPath -Destination $stagingPath -Force -ErrorAction Stop
            try {
                Move-Item -LiteralPath $stagingPath -Destination $exePath -Force -ErrorAction Stop
            } catch {
                throw "Unable to replace '$exePath'. Make sure no ByteHound process is still using it, then try again. $($_.Exception.Message)"
            }
        } finally {
            if (Test-Path -LiteralPath $stagingPath) {
                Remove-Item -LiteralPath $stagingPath -Force -ErrorAction SilentlyContinue
            }
        }
        Write-Info "  Installed ByteHound.exe to $exePath"
    }

    if ($null -ne $readmePath) {
        $destinationReadme = Join-Path $installDirFull 'README.md'
        if (Test-SamePath $readmePath $destinationReadme) {
            Write-Info '  README.md is already in place; skipping the copy.'
        } else {
            try {
                Copy-Item -LiteralPath $readmePath -Destination $destinationReadme -Force -ErrorAction Stop
                Write-Info '  Copied README.md'
            } catch {
                Write-Warning "ByteHound was installed, but README.md could not be copied into the install folder: $($_.Exception.Message)"
            }
        }
    } else {
        Write-Info '  README.md was not found next to the installer; skipping the documentation copy.'
    }

    Write-Info "Registering the ByteHound service ($($script:ServiceName))..."
    Register-ByteHoundService -ExePath $exePath

    Write-Info 'Starting the ByteHound service...'
    Start-ByteHoundService -TimeoutSeconds 15

    Write-Info 'Registering tray auto-start and the Start Menu shortcut for the current user...'
    Set-ByteHoundRunEntry -ExePath $exePath
    $shortcutPath = Set-ByteHoundShortcut -ExePath $exePath -WorkingDirectory $installDirFull
    Write-Info "  Run entry : HKCU\Software\Microsoft\Windows\CurrentVersion\Run\$($script:RunValueName)"
    Write-Info "  Shortcut  : $shortcutPath"

    $trayRunning = $false
    $traySkipped = [bool]$NoLaunch
    if (-not $NoLaunch) {
        Write-Info 'Starting the ByteHound tray icon...'
        $launchMode = Start-ByteHoundTray -ExePath $exePath -WorkingDirectory $installDirFull
        $trayRunning = $true
        if ($launchMode -eq 'direct') {
            Write-Info '  Note: the tray was started directly because the desktop shell launch was unavailable; it will start normally at the next sign-in.'
        }
    } else {
        Write-Info 'Skipping the immediate tray launch (-NoLaunch).'
    }

    Write-InstallSummary -InstallDirFull $installDirFull -TrayRunning $trayRunning -TraySkipped $traySkipped
    exit 0
} catch {
    [Console]::Error.WriteLine("ByteHound installer: ERROR: $($_.Exception.Message)")
    Wait-BeforeElevatedWindowCloses
    exit 1
}
