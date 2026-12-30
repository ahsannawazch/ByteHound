<#
.SYNOPSIS
    Uninstalls ByteHound 1.0.0 from Windows 10 x64.

.DESCRIPTION
    Stops and removes the ByteHoundSvc Windows service, removes the current
    user's tray auto-start entry and Start Menu shortcut, stops any ByteHound
    tray/dashboard processes running from the install folder, and deletes the
    install folder.

    Usage journals and logs under %ProgramData%\ByteHound are KEPT by default so
    that reinstalling ByteHound preserves history. Pass -RemoveData to delete
    that folder as well.

    The script elevates itself through UAC when needed and is safe to run again
    if some pieces are already missing.

.PARAMETER RemoveData
    Also delete %ProgramData%\ByteHound (all usage journals and logs). Without
    this switch the folder is left untouched.

.PARAMETER NoElevate
    Do not attempt to self-elevate. The script must already be running from an
    elevated (administrator) PowerShell process. Mainly for automation and
    testing.

.PARAMETER Quiet
    Suppress progress and the final summary. Errors are still written to
    stderr and reflected in the exit code.

.PARAMETER InstallDir
    The folder ByteHound was installed into. Must be an absolute local path
    ending in a folder named "ByteHound". Defaults to %ProgramFiles%\ByteHound,
    which matches the installer's default. Pass the same custom folder you gave
    to Install.ps1 -InstallDir if you did not use the default.

.EXAMPLE
    .\Uninstall.cmd

.EXAMPLE
    .\Uninstall.cmd -RemoveData

.EXAMPLE
    powershell.exe -NoProfile -ExecutionPolicy Bypass -File .\Uninstall.ps1 -Quiet

.NOTES
    Exit codes: 0 = success, 1 = failure. When self-elevation is used, the
    elevated child's exit code is returned.
#>
[CmdletBinding()]
param(
    [switch]$RemoveData,
    [switch]$NoElevate,
    [switch]$Quiet,
    [switch]$ElevatedChild,
    [string]$InstallDir = $(if ($env:ProgramW6432) { Join-Path $env:ProgramW6432 'ByteHound' } else { Join-Path $env:ProgramFiles 'ByteHound' })
)

Set-StrictMode -Version 2.0
$ErrorActionPreference = 'Stop'

# ---------------------------------------------------------------------------
# Constants and script state
# ---------------------------------------------------------------------------
$script:AppVersion = '1.0.0'
$script:ServiceName = 'ByteHoundSvc'
$script:RunValueName = 'ByteHound'
$script:MarkerName = '.bytehound-install'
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
    # Keep an elevated error window open when this process was started by our
    # own UAC relaunch. The waiting parent repeats a short failure message.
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

# ---------------------------------------------------------------------------
# General helpers
# ---------------------------------------------------------------------------
function Test-IsAdministrator {
    $identity = [Security.Principal.WindowsIdentity]::GetCurrent()
    $principal = New-Object Security.Principal.WindowsPrincipal($identity)
    return $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
}

function ConvertTo-QuotedArgument {
    # Standard Windows CommandLineToArgvW quoting for forwarding paths through
    # Start-Process to the elevated powershell.exe.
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

# ---------------------------------------------------------------------------
# Path validation (identical rules to Install.ps1)
# ---------------------------------------------------------------------------
function Resolve-InstallDir {
    param([string]$Path)
    if ([string]::IsNullOrWhiteSpace($Path)) {
        throw 'The install folder must not be empty.'
    }
    if ($Path.IndexOfAny([IO.Path]::GetInvalidPathChars()) -ge 0 -or $Path -match '[*?]') {
        throw "The install folder '$Path' contains characters that are not allowed."
    }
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
        throw "The install folder must end with a folder named 'ByteHound' (got '$full'). This keeps uninstall limited to ByteHound's own folder."
    }
    return $full
}

function Get-InstallDirState {
    # Preflight. Refuse to touch anything that is not demonstrably ByteHound's
    # own folder: a junction/symlink, a file, or a non-empty folder without
    # the installer's marker file.
    param([string]$Path)
    if (-not (Test-Path -LiteralPath $Path)) {
        return [pscustomobject]@{ Exists = $false }
    }
    $item = Get-Item -LiteralPath $Path -Force -ErrorAction Stop
    if (-not $item.PSIsContainer) {
        throw "The install path '$Path' exists but is not a folder. Refusing to change anything."
    }
    if (($item.Attributes -band [IO.FileAttributes]::ReparsePoint) -ne 0) {
        throw "Refusing to remove '$Path': it is a junction or symbolic link. Remove the link manually if it is no longer needed. No changes were made."
    }
    $hasMarker = Test-Path -LiteralPath (Join-Path $Path $script:MarkerName) -PathType Leaf
    $children = @(Get-ChildItem -LiteralPath $Path -Force -ErrorAction Stop)
    if ($children.Count -gt 0 -and -not $hasMarker) {
        throw "Refusing to delete '$Path': the installer's .bytehound-install marker was not found, so this folder may contain non-ByteHound files. No changes were made. Run Install.cmd once to register the folder safely, or review and remove a manually copied folder yourself. If ByteHound is installed in a different folder, re-run with -InstallDir pointing to that folder."
    }
    return [pscustomobject]@{ Exists = $true }
}

# ---------------------------------------------------------------------------
# Service helpers (sc.exe is used so quoting and exit codes are explicit)
# ---------------------------------------------------------------------------
function Invoke-Sc {
    param(
        [Parameter(Mandatory = $true)][string[]]$Arguments,
        [switch]$AllowFailure
    )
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
    $details += " Collector log: $(Get-CollectorLogPath). Stop the service manually (sc.exe stop $($script:ServiceName)) or restart Windows, then run the uninstaller again."
    throw $details
}

function Remove-ByteHoundServiceRegistration {
    param([int]$TimeoutSeconds = 15)

    if ($null -eq (Get-ByteHoundService)) {
        return $false
    }
    $delete = Invoke-Sc -Arguments @('delete', $script:ServiceName) -AllowFailure
    if ($delete.ExitCode -ne 0 -and $delete.ExitCode -ne 1060 -and $delete.ExitCode -ne 1072) {
        throw "Unable to remove the ByteHound service ($($script:ServiceName)): sc.exe delete returned exit code $($delete.ExitCode): $($delete.Text)"
    }
    $deadline = [DateTime]::UtcNow.AddSeconds($TimeoutSeconds)
    while ($true) {
        if ($null -eq (Get-ByteHoundService)) {
            return $true
        }
        if ([DateTime]::UtcNow -ge $deadline) {
            break
        }
        Start-Sleep -Milliseconds 300
    }
    if ($null -eq (Get-ByteHoundService)) {
        return $true
    }
    throw "The ByteHound service was marked for deletion but is still registered after $TimeoutSeconds seconds. Close Services (services.msc) or any tool inspecting the service, then run the uninstaller again."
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
        # Never select the service process; it is stopped through the SCM.
        $targets = @(Get-InstalledByteHoundProcesses -ExePath $ExePath -ExcludeService)
        if ($targets.Count -eq 0) {
            return $stopped
        }
        foreach ($target in $targets) {
            if (Get-Process -Id $target.Id -ErrorAction SilentlyContinue) {
                try {
                    # The UI owns no journals; the service has already flushed and
                    # stopped. Force-closing is safe and avoids a tray that would
                    # otherwise keep the executable locked.
                    Stop-Process -Id $target.Id -Force -ErrorAction Stop
                    $stopped++
                } catch {
                    if (Get-Process -Id $target.Id -ErrorAction SilentlyContinue) {
                        throw "Unable to close the running ByteHound window or tray icon (PID $($target.Id)): $($_.Exception.Message) Exit ByteHound from the notification area for every user, then run the uninstaller again."
                    }
                }
            }
        }
        if ([DateTime]::UtcNow -ge $deadline) {
            $remaining = @(Get-InstalledByteHoundProcesses -ExePath $ExePath -ExcludeService)
            if ($remaining.Count -eq 0) {
                return $stopped
            }
            throw "ByteHound is still running from '$ExePath' (PID $($remaining[0].Id)). Exit ByteHound from the notification area for every user, then run the uninstaller again."
        }
        Start-Sleep -Milliseconds 250
    }
}

# ---------------------------------------------------------------------------
# Removal helpers
# ---------------------------------------------------------------------------
function Remove-ByteHoundRunEntry {
    $runKey = 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Run'
    if (-not (Test-Path -LiteralPath $runKey)) {
        return $false
    }
    $existing = $null
    try {
        $existing = Get-ItemProperty -LiteralPath $runKey -Name $script:RunValueName -ErrorAction Stop
    } catch {
        $existing = $null
    }
    if ($null -eq $existing) {
        return $false
    }
    try {
        Remove-ItemProperty -LiteralPath $runKey -Name $script:RunValueName -ErrorAction Stop
    } catch {
        throw "Unable to remove the ByteHound auto-start entry from HKCU Run: $($_.Exception.Message)"
    }
    return $true
}

function Remove-ByteHoundShortcut {
    $shortcutPath = Join-Path $env:APPDATA 'Microsoft\Windows\Start Menu\Programs\ByteHound.lnk'
    if (-not (Test-Path -LiteralPath $shortcutPath -PathType Leaf)) {
        return $false
    }
    try {
        Remove-Item -LiteralPath $shortcutPath -Force -ErrorAction Stop
    } catch {
        throw "Unable to remove the Start Menu shortcut '$shortcutPath': $($_.Exception.Message)"
    }
    return $true
}

function Remove-DirectoryTree {
    param(
        [string]$Path,
        [int]$Attempts = 6
    )
    for ($attempt = 1; $attempt -le $Attempts; $attempt++) {
        if (-not (Test-Path -LiteralPath $Path)) {
            return
        }
        try {
            Remove-Item -LiteralPath $Path -Recurse -Force -ErrorAction Stop
            return
        } catch {
            if ($attempt -eq $Attempts) {
                throw "Unable to remove '$Path': $($_.Exception.Message) Close any program using files in this folder and run the uninstaller again."
            }
            Start-Sleep -Milliseconds (300 * $attempt)
        }
    }
}

function Remove-ByteHoundDataRoot {
    # -RemoveData deletes exactly %ProgramData%\ByteHound (journals + logs).
    param([string]$DataRoot)
    if (-not (Test-Path -LiteralPath $DataRoot)) {
        return $false
    }
    $item = Get-Item -LiteralPath $DataRoot -Force -ErrorAction Stop
    if (-not $item.PSIsContainer) {
        throw "Refusing to remove '$DataRoot' with -RemoveData because it is not a folder. Remove it manually if appropriate."
    }
    if (($item.Attributes -band [IO.FileAttributes]::ReparsePoint) -ne 0) {
        throw "Refusing to recursively remove '$DataRoot' with -RemoveData because it is a junction or symbolic link. Remove it manually if appropriate."
    }
    Remove-DirectoryTree -Path $DataRoot
    if (Test-Path -LiteralPath $DataRoot) {
        throw "The data folder '$DataRoot' still exists after removal."
    }
    return $true
}

# ---------------------------------------------------------------------------
# Summaries
# ---------------------------------------------------------------------------
function Write-UninstallSummary {
    param(
        [string]$InstallDirFull,
        [bool]$InstallDirExisted,
        [bool]$ServiceRemoved,
        [bool]$RunRemoved,
        [bool]$ShortcutRemoved,
        [bool]$DataExisted,
        [bool]$DataRemoved,
        [bool]$RemoveDataRequested
    )
    if ($Quiet) {
        return
    }
    $dataRoot = Get-ProgramDataRoot
    if ($ServiceRemoved) { $serviceText = "$($script:ServiceName) removed" } else { $serviceText = "$($script:ServiceName) was not installed" }
    if ($RunRemoved) { $runText = 'removed' } else { $runText = 'was not present' }
    if ($ShortcutRemoved) { $shortcutText = 'removed' } else { $shortcutText = 'was not present' }
    if ($InstallDirExisted) { $dirText = 'removed' } else { $dirText = 'was not present' }
    if ($RemoveDataRequested) {
        if ($DataRemoved) {
            $dataText = "removed ($dataRoot)"
        } elseif ($DataExisted) {
            $dataText = "still present at $dataRoot"
        } else {
            $dataText = 'no data folder was present'
        }
    } else {
        if (Test-Path -LiteralPath $dataRoot) {
            $dataText = "KEPT at $dataRoot (pass -RemoveData to delete it)"
        } else {
            $dataText = 'no data folder was present'
        }
    }

    Write-Host ''
    Write-Host 'ByteHound has been uninstalled.'
    Write-Host "  Service       : $serviceText"
    Write-Host "  Tray auto-run : HKCU Run entry $runText"
    Write-Host "  Start Menu    : ByteHound shortcut $shortcutText"
    Write-Host "  Install folder: $InstallDirFull ($dirText)"
    Write-Host "  Usage data    : $dataText"
}

function Write-UninstallParentSummary {
    # Printed by the original, non-elevated process after the elevated window
    # closes, so the outcome (especially data retention) stays on screen.
    param([string]$DataRoot)
    if ($Quiet) {
        return
    }
    Write-Host ''
    Write-Host 'ByteHound has been uninstalled.'
    if ($RemoveData) {
        Write-Host "  Usage data   : removed ($DataRoot)"
    } elseif (Test-Path -LiteralPath $DataRoot) {
        Write-Host "  Usage data   : KEPT at $DataRoot (pass -RemoveData to delete it)"
    } else {
        Write-Host '  Usage data   : no data folder was present'
    }
}

# ---------------------------------------------------------------------------
# Main
# ---------------------------------------------------------------------------
try {
    $isAdmin = Test-IsAdministrator
    $installDirFull = Resolve-InstallDir -Path $InstallDir
    $dataRoot = Get-ProgramDataRoot

    if (-not $isAdmin -and -not $NoElevate) {
        # --- Self-elevate once, wait for the elevated uninstaller, relay result.
        $argParts = @(
            '-NoProfile',
            '-ExecutionPolicy', 'Bypass',
            '-File', (ConvertTo-QuotedArgument $PSCommandPath),
            '-NoElevate',
            '-ElevatedChild',
            '-InstallDir', (ConvertTo-QuotedArgument $installDirFull)
        )
        if ($RemoveData) { $argParts += '-RemoveData' }
        if ($Quiet) { $argParts += '-Quiet' }
        $argumentString = $argParts -join ' '

        $child = $null
        try {
            $child = Start-Process -FilePath $script:PowerShellExe -Verb RunAs -ArgumentList $argumentString -Wait -PassThru -ErrorAction Stop
        } catch {
            throw "Administrator rights are required to uninstall ByteHound, and elevation was cancelled or failed. $($_.Exception.Message)"
        }
        if ($null -eq $child) {
            throw 'Elevation did not start an uninstaller process. No changes were made.'
        }
        $childCode = [int]$child.ExitCode
        if ($childCode -ne 0) {
            [Console]::Error.WriteLine("ByteHound uninstaller: uninstall did not complete (exit code $childCode).")
            exit $childCode
        }
        Write-UninstallParentSummary -DataRoot $dataRoot
        exit 0
    }

    if (-not $isAdmin) {
        throw 'Administrator rights are required to uninstall ByteHound. Run Uninstall.cmd and accept the UAC prompt, or start PowerShell as administrator. -NoElevate only works when the current process is already elevated.'
    }

    $exePath = Join-Path $installDirFull 'ByteHound.exe'
    Write-Info "ByteHound $($script:AppVersion) uninstaller"
    Write-Info ''

    # Safety preflight before changing anything.
    $installState = Get-InstallDirState -Path $installDirFull

    Write-Info 'Stopping the ByteHound service (if installed and running)...'
    Stop-ByteHoundServiceGracefully -TimeoutSeconds 20

    Write-Info 'Closing running ByteHound windows and tray icons...'
    $closedUi = Stop-ByteHoundUiProcesses -ExePath $exePath -TimeoutSeconds 10

    Write-Info 'Removing tray auto-start and the Start Menu shortcut for the current user...'
    $runRemoved = Remove-ByteHoundRunEntry
    $shortcutRemoved = Remove-ByteHoundShortcut

    Write-Info 'Removing the ByteHound service registration...'
    $serviceRemoved = Remove-ByteHoundServiceRegistration -TimeoutSeconds 15

    if (Test-Path -LiteralPath $installDirFull) {
        Write-Info "Removing the install folder $installDirFull ..."
        # Leave the install folder first in case this shell's current directory
        # is inside it (which would otherwise keep it from being deleted).
        try { Set-Location -LiteralPath ($env:SystemDrive + '\') } catch { }
        Remove-DirectoryTree -Path $installDirFull
        if (Test-Path -LiteralPath $installDirFull) {
            throw "The install folder '$installDirFull' still exists after removal. Close any program using its files and run the uninstaller again."
        }
    } else {
        Write-Info 'The install folder is already absent; nothing to delete there.'
    }

    $dataExisted = Test-Path -LiteralPath $dataRoot
    $dataRemoved = $false
    if ($RemoveData) {
        Write-Info 'Removing usage journals and logs (-RemoveData)...'
        $dataRemoved = Remove-ByteHoundDataRoot -DataRoot $dataRoot
    } else {
        Write-Info 'Keeping usage journals and logs (default); pass -RemoveData to delete them.'
    }

    Write-UninstallSummary -InstallDirFull $installDirFull -InstallDirExisted ([bool]$installState.Exists) -ServiceRemoved ([bool]$serviceRemoved) -RunRemoved ([bool]$runRemoved) -ShortcutRemoved ([bool]$shortcutRemoved) -DataExisted ([bool]$dataExisted) -DataRemoved ([bool]$dataRemoved) -RemoveDataRequested ([bool]$RemoveData)
    exit 0
} catch {
    [Console]::Error.WriteLine("ByteHound uninstaller: ERROR: $($_.Exception.Message)")
    Wait-BeforeElevatedWindowCloses
    exit 1
}
