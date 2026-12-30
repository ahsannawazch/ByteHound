# ByteHound

ByteHound is a native Windows 10 app that measures internet traffic per application and records lightweight, private daily usage journals on your own PC.

<!-- Optional screenshot: once a real dashboard capture exists, add it here, e.g. ![ByteHound dashboard](docs/dashboard.png) -->

## What it does

- **Starts with Windows.** A background service (`ByteHoundSvc`) starts automatically at boot, before anyone signs in. A tray icon starts at sign-in for the user who installed ByteHound.
- **Measures internet traffic per application.** Uploads and downloads are attributed to the executable that sent or received them, across TCP and UDP, IPv4 and IPv6.
- **Shows your days as activity sessions.** The dashboard draws a stacked daily bar chart with 7-day, 14-day, and 30-day views. Each coloured block is one activity session; the selected block is highlighted and labelled with the day's total. Click a coloured segment, or its row in the session list, to see that session's upload/download breakdown by application in the right-hand panel.
- **Keeps a local history.** One small journal is kept per day with internet traffic, indefinitely. Prev/Next move through pages of the chosen range length; Today returns to the current page.
- **Stays out of the way.** Closing the dashboard hides it to the notification area; monitoring continues. The tray menu can reopen the dashboard or the data folder, or exit the tray UI. Exiting the tray does **not** stop the service.
- **Stays local.** No account, no cloud, no telemetry, and no packet contents or destinations are stored.

## Installation

### Requirements

- Windows 10 x64.
- Administrator rights once, for installation. The installer shows a UAC prompt; choose **Yes** to continue.
- No extra runtime is needed. ByteHound is a single native executable and does not bundle .NET, Electron, or a browser engine. The installer scripts use Windows PowerShell 5.1, which is built into Windows 10.

### Install steps

1. Extract the **entire** release zip to a folder. Keep `Install.cmd`, `Install.ps1`, `Uninstall.cmd`, `Uninstall.ps1`, `ByteHound.exe`, and `README.md` together.
2. Double-click **`Install.cmd`** and accept the UAC prompt.
3. The installer stops any older ByteHound service/UI, installs `ByteHound.exe` to `%ProgramFiles%\ByteHound`, registers the `ByteHoundSvc` service (shown as **ByteHound Network Monitor** in Services), and starts it. It then registers tray auto-start for the current user, creates a Start Menu shortcut, and starts the tray icon now.
4. Look for the ByteHound icon in the notification area; you may need to click the overflow arrow to see it. Open the dashboard from the tray icon's right-click menu or the **ByteHound** Start Menu shortcut.

At the next sign-in, the service starts with Windows and the tray icon starts automatically for the installing user. ByteHound only has usage to show after the service has been installed and running; the first journal appears once there is counted internet traffic.

The installer prints the install path, service state, and data folder when it finishes (unless `-Quiet` is used). If it is run from an ordinary Command Prompt or by double-clicking `Install.cmd`, the elevated window reports progress and errors; if an error occurs after elevation, that window stays open until you press Enter, and the original window then repeats the failure status.

### Installing or repairing again

Run `Install.cmd` again. It stops the existing service and tray/dashboard windows, replaces the executable, re-applies the service settings and per-user entries, and starts everything again. Existing usage journals are not touched, so upgrades keep your history.

### Installer options

| Option | Effect |
| --- | --- |
| `-InstallDir "<path>"` | Install somewhere other than `%ProgramFiles%\ByteHound`. Must be an absolute local path ending in a folder named `ByteHound`, for example `D:\Apps\ByteHound`. Pass the same folder to `Uninstall.cmd` later. |
| `-NoLaunch` | Do not start the tray UI when installation finishes. The service is still started and tray auto-start is still registered for the next sign-in. |
| `-Quiet` | Suppress progress and the final summary. Errors still go to stderr and the exit code is non-zero on failure. |
| `-NoElevate` | Skip UAC self-elevation. Only useful from an already elevated PowerShell, for automation or testing. |

Options can be passed through the CMD wrappers, for example:

```bat
Install.cmd -NoLaunch -Quiet
Install.cmd -InstallDir "D:\Apps\ByteHound"
```

You can also call PowerShell directly from the folder containing the scripts:

```powershell
powershell.exe -NoProfile -ExecutionPolicy Bypass -File .\Install.ps1 -NoLaunch
```

### Which account gets auto-start?

The service is installed machine-wide. The tray auto-start entry and Start Menu shortcut belong to the account that runs the elevated installer. With a normal UAC consent that is your own account. If you type a different administrator's credentials at the UAC prompt, those per-user items are created for that administrator instead. Other Windows accounts are still covered by the service, but they do not receive their own tray auto-start or shortcut from this installer.

## Uninstalling

Double-click **`Uninstall.cmd`** and accept the UAC prompt. It removes the tray auto-start entry, the Start Menu shortcut, the `ByteHoundSvc` service, and the install folder. You do not need to close the tray first; the uninstaller stops it.

**Usage history is kept by default.** Journals and logs under `%ProgramData%\ByteHound` are left in place, so a later reinstall can still show your history and does not lose it. Nothing is left running from ByteHound.

To remove usage history and logs as well, run:

```bat
Uninstall.cmd -RemoveData
```

`-RemoveData` permanently deletes `%ProgramData%\ByteHound` (all `data\usage-*.bhg` journals and `logs\`). If you installed to a custom folder, pass the same `-InstallDir` to `Uninstall.cmd`. `Uninstall.cmd` also accepts `-Quiet` and `-NoElevate` with the same meanings as above. The uninstaller is safe to run again if parts are already gone. Any taskbar pins or shortcuts you copied elsewhere are not removed by the uninstaller and will stop working.

## Using ByteHound

### Tray icon and dashboard

The tray icon is ByteHound's always-available control point. Right-click it to open the dashboard, open the data folder, or exit the tray UI.

- Closing the dashboard hides it to the notification area. ByteHound keeps monitoring because the service keeps running.
- **Exit** on the tray menu ends only the tray UI process. Traffic collection continues in `ByteHoundSvc`, and you can reopen the UI from the Start Menu whenever you like. The tray icon returns at your next sign-in.
- If you want to stop collection as well, stop the `ByteHoundSvc` service. No usage is recorded while it is not running.

### Reading the dashboard

The dashboard is a dark, native window with:

- **Summary cards** for the selected day: data used, downloaded, uploaded, session count, and top app.
- **A stacked daily bar chart with 7D / 14D / 30D views.** Each bar is one day; its height is that day's total counted internet traffic. Each coloured block inside a bar is one activity session, so a day with several bursts of activity shows several colours. The selected day's column is outlined, its coloured bar segments have subtle depth, the session open in the right-hand panel is gently highlighted, and a floating callout shows the selected day's total. Hovering a bar or block reveals its date, session time range, and traffic. The chart footer summarises the range total, number of active days, and the peak day.
- **A session list and detail panel.** Click a coloured segment in a bar or a session row to select that session. The right-hand panel then lists each application's upload and download for that session, with percentage share and relative bars.
- **Prev / Next / Today.** Prev and Next page through older and newer windows of the selected range length; Today jumps back to the page containing the current day. You can also use the Left/Right arrow keys to select a day and Home for today.

Days with no counted internet traffic have no journal and therefore no recorded activity to show. Totals are displayed in MB/GB using 1024-based units (1 GB = 1024 MB).

### What is an activity session?

A session is a continuous stretch of counted internet activity:

- The first counted internet byte after an idle period starts a session. That byte also sets the session's application and direction.
- While counted internet traffic keeps arriving with gaps shorter than 15 minutes, the session stays open and each application's upload/download counters accumulate.
- If 15 minutes pass with no counted internet traffic, the session ends. A later transfer starts a new session and a new colour.
- A session never spans local midnight. If counted traffic is still flowing across midnight, the first counted event on the new local day closes the old day's session and starts a new session in the new day's journal.

Because the timeout is based on counted internet traffic only, LAN transfers do not keep a session alive. Each session is stored in the journal for the local calendar day on which its activity occurred.

## How ByteHound counts

### Traffic and applications

The service subscribes to Windows' built-in **Microsoft-Windows-Kernel-Network** ETW provider and processes TCP and UDP events for IPv4 and IPv6. For each event, the transport payload `size` reported by Windows is added to the sending or receiving process's upload or download counter.

Traffic is grouped by executable image name (for example, `chrome.exe` or `teams.exe`), so multiple processes of the same executable share one application entry. The executable is resolved from the process ID attached to the network event, with Windows process-start events covering short-lived programs that exit before their bytes are processed.

### Internet traffic only

ByteHound counts a transfer only when the remote endpoint is a public internet address. It deliberately excludes:

- loopback (`127.0.0.0/8`, `::1`)
- private RFC 1918 networks (`10.0.0.0/8`, `172.16.0.0/12`, `192.168.0.0/16`)
- IPv6 unique-local addresses (`fc00::/7`), link-local addresses, and multicast
- carrier-grade NAT / shared address space (`100.64.0.0/10`) and other shared ranges
- documentation and benchmarking ranges
- IPv4-mapped and NAT64 forms of the above

As a result, LAN file sharing, localhost development servers, and traffic to your own router or other devices on your network are not counted. This is intentional: ByteHound is about internet usage, not interface throughput.

### Seeing background data use (Windows Update, telemetry, Office, Edge, and updaters)

Every process with internet traffic is listed, including services running in session 0 while nobody is signed in. Windows often hides background transfers inside shared host processes, so ByteHound adds a readability tag after the real executable name:

- `svchost.exe [windows update]`, `svchost.exe [telemetry (diagtrack)]`, `svchost.exe [delivery optimization]`, `svchost.exe [update orchestrator]`, `svchost.exe [bits]`, and `svchost.exe [microsoft store install]` are resolved from the services actually hosted by that specific `svchost.exe` process ID. If one host runs several services, up to three are shown and the rest are counted in `+N more`.
- Known servicing and background executables are tagged at a glance: for example `mousocoreworker.exe [windows update]`, `tiworker.exe [windows update]`, `compattelrunner.exe [windows telemetry]`, `officeclicktorun.exe [office update]`, `microsoftedgeupdate.exe [edge update]`, `msedgewebview2.exe [webview2 runtime]`, `onedrive.exe [onedrive sync]`, `msmpeng.exe [microsoft defender]`, `googleupdate.exe [google update]`, `dropboxupdate.exe [dropbox update]`, `adobearm.exe [adobe update]`, and NVIDIA telemetry/update helpers.
- Any other program is still shown under its executable name even when it has no friendly tag. Tags only improve readability; the byte counters always belong to the real owning process/service host. A shared host with several unrelated services cannot be split between those services by ETW, so its traffic is listed with all the hosted service names rather than guessed.
- Tags apply to traffic recorded after upgrading to this build. A process that has no known tag is never hidden or discarded.

### Storage

The service creates and writes under `%ProgramData%\ByteHound`:

| Path | Contents |
| --- | --- |
| `data\usage-YYYY-MM-DD.bhg` | One binary journal per local day that had counted internet traffic. |
| `logs\collector.log` | Service and collector diagnostics. It is rotated to `collector.old.log` when it grows past about 1 MB. |

Journals are compact binary files in the BHG1 format: a small file header followed by CRC32-protected records for application names, session start/end, heartbeats, and per-application upload/download byte counters for each session. They are designed to stay small and are kept indefinitely; ByteHound does not automatically prune history. The service creates the folders and files; the installer never deletes them.

### Privacy

Everything ByteHound records stays on this PC. It stores application names, session timestamps, and upload/download byte counts. It does **not** record packet contents, payload data, URLs, or remote destinations, and it makes no network calls, telemetry uploads, or cloud sync. The installer is local-only as well.

## Accuracy and limitations

ByteHound is a practical per-application activity ledger, not a billing-grade meter or a packet capture tool.

- **Payload bytes only.** Windows reports the transport payload `size` through ETW. On-the-wire usage also includes TCP/IP headers, retransmissions, and protocol overhead that ByteHound does not count. VPN encapsulation can add overhead ByteHound cannot see, and VPN traffic can appear under the VPN process instead of the applications tunnelled through it.
- **May differ from Windows and your ISP.** Totals can differ from Windows Data Usage / SRUM and from ISP billing because of the above, plus different measurement points and timing. Use it to understand which apps use the internet and when, not to dispute a bill.
- **Compared with Windows Data Usage Overview.** ByteHound is inspired by Windows 10 Settings > Network & Internet > Data usage (Overview). Windows Data Usage counts traffic on local/LAN interfaces too; ByteHound deliberately excludes LAN and non-internet destinations. Even for internet-only traffic, the two use different accounting paths and are not expected to match exactly.
- **Some traffic has no friendly app name.** Shared Windows services that run in `svchost.exe` are grouped as `svchost.exe`. Protected processes, the kernel, or processes whose name cannot be resolved may appear as `system` or `unknown (pid ...)`. If several applications share one host process, their traffic is grouped under that host.
- **Extreme bursts can be approximate.** Real-time ETW uses bounded buffers. Under sustained traffic bursts beyond what the consumer can drain, Windows may drop events; normal desktop use in testing did not drop any. ByteHound does not claim byte-for-byte completeness under those conditions.
- **Gaps happen when the service is not running.** Nothing is recorded while the service is stopped or while it is restarting after a failure. The service is set to start automatically at boot and to restart after failures (after 5 s, 10 s, then 30 s), but a gap during recovery is not backfilled.
- **Sessions are activity-based.** The 15-minute idle timeout means a session reflects when traffic actually flowed, not how long an app window was open.

## Resource design and measured footprint

ByteHound is built as a small native C++/Win32 program with no bundled runtime, so there is no browser or managed-runtime baseline memory cost.

- **Event-driven collection.** The service consumes ETW network events instead of polling per-process counters or network interfaces. Its trace uses bounded buffers and only writes journals for counted traffic.
- **Compact storage.** Daily journals are small binary files containing counters and names, not packet logs.
- **Lazy UI.** At sign-in the tray process only creates a hidden window, a tray icon, and a message loop. Direct2D/DirectWrite graphics, periodic refresh, and journal loading start only when you open the dashboard. Closing it releases those graphics and trims the process working set; the collector lives separately in the service process.
- **No runtime dependencies.** The release is a single native executable linked only against Windows system DLLs. Zig is needed only to build from source.

Measured footprint from actual test runs:

- **Final executable:** 463,872 bytes (about 453 KB), single file, PE32+ x64 GUI subsystem. Its imports are Windows system DLLs only (UCRT API sets, kernel, user, GDI, shell, OLE, Direct2D, DirectWrite, TDH and Advapi32). No third-party runtime DLL is shipped or required.

| Process | State | Working set | Private memory | CPU added while idle |
| --- | --- | --- | --- | --- |
| `ByteHoundSvc` collector | Running in the background | about 7.1 MB | about 2.1 MB | 0 ms over 20 s |
| Tray UI, just after sign-in | Hidden; no dashboard graphics loaded | about 8.9 MB | about 2.0 MB | 0 ms over 20 s |
| Tray UI | Hidden again after opening and closing the dashboard | below 1 MB after Windows trims the working set | settled to about 3.9 MB | 0 ms over 20 s |
| Dashboard | Open and left visible with live refresh | observed about 21–33 MB | observed about 16–20 MB | about 31 ms over 20 s (roughly 0.16% of one CPU core) |

The resident background cost is therefore the collector plus the hidden tray process: roughly 16 MB of working set and 4 MB of private memory combined at a fresh sign-in, with no measurable CPU use while idle. Windows may report working set differently depending on system memory pressure and GPU/Direct2D state; private memory and measured CPU time are the more stable comparisons. Closing the dashboard releases its Direct2D/DirectWrite objects and asks Windows to trim the process working set. The dashboard is on-demand; only the collector and tray run continuously.

Other observations from the same machine:

- **Live capture cost:** during a 24-second elevated live-traffic probe that downloaded a 1.5 MB test file, the collector process used about 6–7 MB working set and 15.6 ms of total CPU time (including startup). The download was attributed to `curl.exe` as 1,509,309 bytes; the extra bytes are HTTP/TLS payload overhead in the counted stream.
- **Disk:** the executable is under half a megabyte. After live monitoring of hundreds of megabytes across five sessions and several apps, the day's journal was still only about 24 KB. Journals contain only app names, timestamps and counters.
- **Startup state:** the service was registered with automatic start and restart-on-failure actions, the tray Run entry targeted `ByteHound.exe --tray --startup`, and the Start Menu shortcut launched the dashboard. Closing the dashboard, stopping the service gracefully and restarting it all left the journal readable and the session boundaries intact.

## Building from source

Zig 0.13.0 is the only build toolchain. It is needed only to build ByteHound from source; installing and running the app requires neither Zig nor any other runtime. Build scripts are Windows PowerShell 5.1-compatible.

With Zig 0.13.0 available (the build script checks the `ZIG` environment variable, a `tools` folder beside the repository, and `PATH`; see `build.ps1` for the exact lookup), run from the repository root:

```powershell
.\build.ps1
```

This compiles `build\ByteHound.exe` and, unless `-SkipTests` is passed, builds and runs the native test executable. To also assemble a distributable release zip (executable, installer scripts, README, and checksums), run:

```powershell
.\package.ps1
```

The package is written under `dist\` as `ByteHound-1.0.0-win64.zip`, together with a `.sha256` file.

Validation performed on this build:

- `.\build.ps1` compiles the final executable and runs the native storage/session test executable (`PASS`). The test suite covers internet-vs-local IPv4/IPv6 filtering, per-app upload/download attribution, the 15-minute idle boundary, midnight rollover, flush and session-end persistence, restart/session-ID continuation, torn-tail repair, quarantining of a corrupt journal, and process-start names with PID reuse.
- An elevated live ETW probe was checked against a known HTTPS download; the corresponding `curl.exe` entry matched the transferred payload plus protocol payload overhead. The installed service then recorded real traffic from multiple applications into the same journal format.
- The elevated installer was run end-to-end on this PC: executable and README copied, service registered/configured and started, Run entry and Start Menu shortcut created, and `ExitCode=0` reported. A reinstall preserved the existing day journal and continued session IDs. The saved service configuration reports `AUTO_START`, recovery delays 5 s / 10 s / 30 s, and the installed executable hash matches the built artifact.
- The tray UI was launched hidden and then opened from a normal user session without any tray-registration failure being logged. The dashboard is DPI-aware, renders at 1080×680 logical client pixels, and fits the 1366×768 test display with its standard title bar. The 7-day, 14-day and 30-day graph views were each rendered and checked visually.

### Project layout

```text
ByteHound\
  README.md          This documentation
  build.ps1          Builds the app and runs native tests
  package.ps1        Builds and packages the release zip
  src\               Native C++/Win32 sources: service, ETW collector, store, UI, tray, probe
  assets\            Application icon sources and resources
  tests\             Native test sources
  installer\         Install.cmd, Install.ps1, Uninstall.cmd, Uninstall.ps1
  build\             Generated build output (ByteHound.exe, test binaries)
  dist\              Generated release packages
```

The release zip places `ByteHound.exe`, `README.md`, and the four installer scripts in one folder. Install from that folder; for a development build, `Install.ps1` also finds `ByteHound.exe` in the repository's `build\` folder.

## Troubleshooting

- **"ByteHound.exe was not found."** Extract the complete release zip, or build from source first so `build\ByteHound.exe` exists.
- **The service did not start.** The installer prints recent entries from `%ProgramData%\ByteHound\logs\collector.log` and exits non-zero. Review that log; then try `sc.exe start ByteHoundSvc` or re-run the installer. The service is configured to restart after failures, but repeated failures indicate a real problem worth reading the log for.
- **No tray icon after installing.** It may be in the notification-area overflow. You can open ByteHound from the Start Menu immediately; the tray icon returns at the next sign-in. If it never starts at sign-in, check Task Manager > Startup or Settings > Apps > Startup and make sure ByteHound has not been disabled there.
- **No new usage appears.** Confirm the `ByteHoundSvc` service is running. Traffic to LAN devices, localhost, or private addresses is intentionally not counted, and a day with no counted internet traffic has no recorded activity.
- **Install or uninstall will not proceed.** Close ByteHound windows/tray icons from the notification area (for every signed-in user) and any tools that hold the service open, such as `services.msc`, then try again. A restart clears a service that is stuck stopping.

## Version

ByteHound **1.0.0**. Personal use; provided as-is, with no warranty.
