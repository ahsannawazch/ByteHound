# ByteHound

### Your data plan is finite. Windows acts like it isn’t.

**ByteHound is the lightweight bandwidth tracker for people who are tired of guessing where their internet data went.**

You close every browser tab. The PC sits idle. Yet the data meter keeps climbing. Windows Update, Delivery Optimization, telemetry, Microsoft Store, Edge and Office updaters, OneDrive, Defender, driver utilities, game launchers, and background sync services all keep talking to the internet when the apps you opened are already closed.

Your ISP only sends one message: **you’re out of data.**

ByteHound answers the question they won’t: **which process used it, when, and how much?**

Built natively for Windows 10, ByteHound runs silently from boot, records internet usage by application and by session, and turns it into a clear daily graph. Click a session and the mystery disappears: every executable and Windows service behind that usage is listed with its uploads, downloads, totals, and share.

**Free to install and use. No account. No ads. No upsell. No catch.**

---

## See what is really going on in the background

Most people never see the real bandwidth hogs because Windows hides them in plain sight.

A download may not say “Windows Update.” It may appear as a generic `svchost.exe`. Telemetry may be another `svchost.exe`. Delivery Optimization, BITS, Store installs, Office updates, Edge updates, OneDrive sync, and security products can all move gigabytes while looking like nothing is happening.

ByteHound was built for exactly this problem.

- **It starts before you do.** The native `ByteHoundSvc` service starts automatically at boot, before anyone signs in, and records background internet traffic even while the PC is sitting at the lock screen.
- **It names the hidden consumers.** Traffic from shared `svchost.exe` hosts is labelled with the services actually running in that process—for example `[windows update]`, `[telemetry (diagtrack)]`, `[delivery optimization]`, `[update orchestrator]`, `[bits]`, and Store install traffic.
- **It recognises common background updaters.** Office Click-to-Run, Microsoft Edge Update, Windows Update workers, telemetry runners, Microsoft Defender, OneDrive, Google Update, Dropbox Update, Adobe updaters, NVIDIA telemetry/update helpers, and more get readable tags beside their real executable names.
- **It never hides an untagged program.** If ByteHound does not know a process’s friendly name, it still lists that process under its executable name. Every internet-active process is counted; tags are there to make the culprits easier to recognise.
- **It shows the whole day as a story.** Each day is a stacked bar built from its internet sessions. Select a bar or a coloured block, and the right-hand panel breaks that session down by application and service.
- **It shows live evidence.** Today’s bar and the open session update automatically while traffic is flowing, so you can watch a background download grow in real time.

Example of what ByteHound makes visible:

```text
svchost.exe [windows update]
svchost.exe [delivery optimization]
svchost.exe [telemetry (diagtrack)]
mousocoreworker.exe [windows update]
officeclicktorun.exe [office update]
microsoftedgeupdate.exe [edge update]
onedrive.exe [onedrive sync]
msmpeng.exe [microsoft defender]
smartscreen.exe [windows security]
```

No guessing which Microsoft service is behind a transfer. No waiting for a monthly ISP report. No accepting “Windows is just using data” as an answer.

---

## Who should install ByteHound?

**Install it if your internet is limited, metered, slow, expensive, or shared.**

- **You have a monthly data cap or “unlimited” plan with a fair-use limit.** Find out what ate the allowance before the throttling starts.
- **You use a mobile hotspot, 4G/5G dongle, or metered Wi-Fi.** Every background gigabyte is money.
- **You manage a small office, family PC, or low-RAM machine.** See which background apps are wasting both bandwidth and RAM.
- **You are curious—or suspicious—about Windows telemetry.** Get a local, per-service ledger instead of taking Microsoft’s word for it.
- **You troubleshoot slow internet.** See whether a background download is competing with your work, calls, or gaming.
- **You want long-term history.** ByteHound keeps one tiny local journal per day indefinitely. It does not silently roll off after a short Windows report window.

ByteHound is for anyone who believes **“I want to see exactly what my PC is sending and receiving, even when I’m not using it.”**

---

## Why ByteHound is different

| What you need | What ByteHound gives you |
| --- | --- |
| Know what used data in the background | A boot-time service records machine-wide internet traffic, including session-0 Windows services, before and after sign-in. |
| Know which app did it | Per-executable upload and download totals across TCP and UDP, IPv4 and IPv6. |
| Know which Windows service did it | Shared `svchost.exe` processes are resolved to their real hosted services and labelled clearly. |
| See when it happened | Daily activity sessions with timestamps, totals, and a 7-, 14-, or 30-day stacked graph. |
| Prove it to yourself | Click any coloured session block to see every app in that session, with totals, download/upload split, percentage share, and relative bars. |
| Keep history | Compact per-day BHG1 journals on your own PC, kept until you delete them. |
| Avoid noise from LAN sharing | LAN, loopback, link-local, multicast, and shared/CGNAT destinations are excluded. Only public-internet traffic counts. |
| Run on a weak PC | One native executable of about **453 KB**, no Electron, no .NET, no browser engine, and no measurable CPU use while idle. |
| Keep it private | No account, no cloud, no telemetry, no ads, no packet contents, no URLs, no remote destinations. |

### Windows shows you a total. ByteHound shows you the suspect.

Windows’ built-in Data Usage screen is a useful overview, but it is not built to answer “which background service is draining my cap?” It reports interface usage that includes LAN traffic, groups system activity under generic processes, and offers only a limited rolling history.

ByteHound is purpose-built for the opposite job:

1. **It separates internet traffic from local-network traffic.**
2. **It puts a name to hidden service-host traffic.**
3. **It preserves the session timeline and the per-app evidence behind every bar.**
4. **It keeps the receipts as long as you want them.**

> **Premium-grade visibility. Zero price tag. Free is the business model.**

There is no “Pro” button holding the useful parts hostage. ByteHound includes the graph, the session drill-down, background-service labels, indefinite local history, installer, tray app, and uninstaller. Everything is unlocked.

---

## What it looks like

The dashboard is a native dark window built around the question **“Where did my data go?”**

- **Summary cards for the selected day:** data used, downloaded, uploaded, session count, and top app.
- **Stacked daily graph with 7D / 14D / 30D views.** Each bar is a day. Each coloured block inside it is one activity session. Hover for details; the selected day’s total appears in a callout above its column; the session open on the right is gently highlighted in the bar.
- **Range intelligence:** total usage in the visible range, number of active days, and peak day—right inside the chart footer.
- **Session list and app breakdown:** every session for the selected day is listed with time range and total. The selected session expands to show each application or service, its download and upload amounts, total, percentage of the session, and a relative bar.
- **Tray-first design:** closing the dashboard hides it to the notification area; monitoring never stops. Right-click the tray icon to reopen the dashboard, open the data folder, or exit the tray UI. Exiting the tray does **not** stop the background collector.

The dashboard is opened only when you want it. Everything you need to catch a bandwidth thief is one double-click away.

---

## Built to be light. Really light.

A bandwidth monitor that eats your RAM is just another resource hog. ByteHound is engineered in native C++/Win32 around Windows’ existing Event Tracing for Windows (ETW) network provider. It does not capture packets, inject drivers, poll per-process network interfaces, or ship a browser runtime.

| Process | State | Working set | Private memory | CPU added while idle |
| --- | --- | ---: | ---: | ---: |
| `ByteHoundSvc` collector | Running silently in the background | about 7.1 MB | about 2.1 MB | 0 ms over 20 s |
| Tray UI after sign-in | Hidden; dashboard graphics not loaded | about 8.9 MB | about 2.0 MB | 0 ms over 20 s |
| Tray after closing the dashboard | Working set trimmed by Windows | below 1 MB after trim | settles near 3.9 MB | 0 ms over 20 s |
| Dashboard while open and visible | Live-refreshing graphs | about 21–33 MB | about 16–20 MB | about 31 ms over 20 s |

- **Resident cost:** roughly **16 MB working set and 4 MB private memory combined** for the hidden collector plus tray—with zero measurable CPU while idle in testing.
- **On disk:** the final executable is **463,872 bytes (~453 KB)**. After monitoring hundreds of megabytes across several apps and sessions, the day’s journal was still only about **24 KB**.
- **Zero bundled runtime:** Windows system DLLs only. No Electron, .NET runtime, Java, Python, Node, or third-party database.
- **No background UI cost:** Direct2D/DirectWrite objects are created only when you open the dashboard and released when you close it.

Measured on the Windows 10 test PC running the final build. Actual figures vary with DPI, system memory pressure, GPU state, and activity. Working set is not the same as private memory; both are reported here so you can judge for yourself.

---

## Install in about a minute

### Requirements

- Windows 10 x64.
- Administrator rights **once**, for installation. Accept the UAC prompt.
- No other runtime or account.

### Steps

1. Download the latest release ZIP and extract the **whole** archive to a folder.
2. Double-click **`Install.cmd`** and accept the UAC prompt.
3. The installer:
   - copies `ByteHound.exe` to `%ProgramFiles%\ByteHound`;
   - registers `ByteHoundSvc` (**ByteHound Network Monitor**) with automatic startup and restart-on-failure recovery;
   - starts the service immediately, so background traffic is recorded even before sign-in;
   - registers the tray app to start at sign-in for the installing user;
   - creates a **ByteHound** Start Menu shortcut and starts the tray icon now.
4. Open the dashboard from the tray icon or Start Menu. The first time you leave the PC idle, come back and look at the graph. The background hogs will be there.

> **The ByteHound test:** install it, leave Windows alone for a day, then open the graph. If ByteHound exposes even one surprise gigabyte, it has paid for itself—even though it is free.

### Updating or repairing

Run `Install.cmd` again. It stops the old service and tray, replaces the executable, re-applies all settings, and keeps your existing history. Your journals are never deleted by the installer.

### Installer options

| Option | Effect |
| --- | --- |
| `-InstallDir "<path>"` | Install somewhere other than `%ProgramFiles%\ByteHound`. Must be an absolute local path ending in a folder named `ByteHound`. Pass the same folder to `Uninstall.cmd` later. |
| `-NoLaunch` | Do not start the tray UI immediately after installing. The service still starts and tray auto-start is still registered. |
| `-Quiet` | Suppress progress and the final summary. Errors still go to stderr and the exit code is non-zero on failure. |
| `-NoElevate` | Skip UAC self-elevation when already running from an elevated PowerShell process. |

```bat
Install.cmd -NoLaunch -Quiet
Install.cmd -InstallDir "D:\Apps\ByteHound"
```

PowerShell can also run the script directly:

```powershell
powershell.exe -NoProfile -ExecutionPolicy Bypass -File .\Install.ps1 -NoLaunch
```

### Which account gets tray auto-start?

The service is machine-wide. The tray auto-start entry and Start Menu shortcut belong to the account that runs the elevated installer. With normal UAC consent that is your account. Other Windows accounts are still covered by the service, but do not receive their own tray auto-start or shortcut from this installer.

---

## Uninstall

Double-click **`Uninstall.cmd`** and accept the UAC prompt. It removes the tray auto-start entry, Start Menu shortcut, `ByteHoundSvc` service, and install folder. Nothing from ByteHound remains running.

**Your usage history is kept by default** under `%ProgramData%\ByteHound`, so reinstalling restores your records. To remove history and logs too:

```bat
Uninstall.cmd -RemoveData
```

`-RemoveData` permanently deletes `%ProgramData%\ByteHound` (journals and logs). For custom installs, pass the same `-InstallDir`. `Uninstall.cmd` is idempotent and safe to rerun.

> Share only the release ZIP with friends. Never share your `%ProgramData%\ByteHound` folder unless you deliberately want to give away your usage history.

---

## Reading the evidence

### The daily graph

Each bar is one local calendar day. Its height is that day’s counted internet traffic. Each coloured block inside is one activity session, so a day with several bursts of online activity becomes a stack of colours.

- Switch between **7D**, **14D**, and **30D** views to see a week, a fortnight, or a month at a glance.
- Hover a bar or coloured block to see its date, session time range, and traffic.
- Click a block or session row. The right-hand panel expands that session and ranks every app/service by usage.
- Use **Prev / Next / Today**, the arrow keys, or Home to move through your history.

### What is an activity session?

A session is one continuous stretch of counted internet activity:

- The first counted internet byte after an idle period starts it.
- Traffic arriving with gaps shorter than **15 minutes** keeps it open; all apps add to the same session.
- After **15 minutes** with no counted internet traffic, the session ends. New traffic starts a new session and a new colour.
- A session never crosses local midnight: the first counted event on a new day closes the old day and starts a fresh one.
- LAN transfers do not keep a session alive, because they are not internet usage.

### Where the records live

The service writes under `%ProgramData%\ByteHound`:

| Path | Contents |
| --- | --- |
| `data\usage-YYYY-MM-DD.bhg` | One compact binary journal per local day with counted internet traffic. |
| `logs\collector.log` | Service diagnostics, rotated to `collector.old.log` at about 1 MB. |

Journals use the BHG1 format: a small header followed by CRC32-protected records for app names, session start/end, heartbeats, and per-app upload/download counters. One file is kept per day indefinitely; ByteHound does not prune your history. The service creates and owns these files.

---

## How ByteHound counts

### The data source

`ByteHoundSvc` subscribes to Windows’ built-in **Microsoft-Windows-Kernel-Network** ETW provider and consumes TCP and UDP send/receive events for IPv4 and IPv6. For each event, the transport payload `size` reported by Windows is added to the sending or receiving process’s upload or download counter. A second, very low-volume **Microsoft-Windows-Kernel-Process** subscription records short-lived process names so fast-exiting downloaders still get attributed correctly.

Traffic is grouped by executable image name, so multiple processes of the same executable share an entry. Process names are resolved from the process ID in the network event, **not** from whichever thread happened to be on the CPU when the packet arrived.

### Internet traffic only: your LAN sharing does not inflate the bill

A transfer is counted only when its remote endpoint is a public internet address. ByteHound deliberately excludes:

- loopback (`127.0.0.0/8`, `::1`)
- private RFC 1918 networks (`10.0.0.0/8`, `172.16.0.0/12`, `192.168.0.0/16`)
- IPv6 unique-local (`fc00::/7`), link-local, site-local, and multicast
- carrier-grade NAT / shared address space (`100.64.0.0/10`) and other shared ranges
- documentation and benchmarking ranges
- IPv4-mapped and NAT64 forms of the above

So copying a movie to a phone on your own Wi-Fi, sharing a folder with another PC at home, or running a localhost server does **not** count. ByteHound measures internet usage—the traffic that can actually consume your ISP allowance.

### Seeing Windows Update, telemetry, Office, Edge, and other background consumers

Windows frequently runs background transfers inside shared host processes. ByteHound adds a readability tag after the real executable name for traffic it records:

- **Service-host resolution.** For each `svchost.exe` PID, ByteHound asks Windows which services are actually hosted there. Examples:
  - `svchost.exe [windows update]` — Windows Update (`wuauserv`)
  - `svchost.exe [telemetry (diagtrack)]` — Connected User Experiences and Telemetry
  - `svchost.exe [delivery optimization]` — Delivery Optimization (`DoSvc`)
  - `svchost.exe [update orchestrator]` — Update Orchestrator (`UsoSvc`)
  - `svchost.exe [update medic]` — Windows Update Medic
  - `svchost.exe [bits]` — Background Intelligent Transfer Service
  - `svchost.exe [microsoft store install]` — Store install service
  - Any other hosted service appears under its real service short name. If several services share one host, up to three are shown, followed by `+N more`.
- **Known background executables get instant tags:**
  - Windows Update: `mousocoreworker.exe`, `usoclient.exe`, `wuauclt.exe`, `waasmedicagent.exe`, `tiworker.exe`, `trustedinstaller.exe`, `wusa.exe`, `windowsupdateelevatedinstaller.exe`
  - Telemetry/diagnostics: `compattelrunner.exe`, `devicecensus.exe`, `wermgr.exe`
  - Security: `smartscreen.exe`, `msmpeng.exe`, `mpdefendercoreservice.exe`, `mpcmdrun.exe`, `nissrv.exe`, `securityhealthservice.exe`, `mssense.exe`
  - Browsers and Microsoft background services: `microsoftedgeupdate.exe`, `microsoftedgeupdateondemand.exe`, `msedgewebview2.exe`, `officeclicktorun.exe`, `officec2rclient.exe`, `onedrive.exe`, `onedrivestandaloneupdater.exe`, `onedrivesetup.exe`, `winstore.app.exe`, `appinstaller.exe`, `winget.exe`
  - Generic hosts: `backgroundtaskhost.exe`, `runtimebroker.exe`
  - Common third-party updaters/sync: `googleupdate.exe`, `googlecrashhandler.exe`, `googlecrashhandler64.exe`, `googledrivefs.exe`, `dropbox.exe`, `dropboxupdate.exe`, `adobearm.exe`, `adobeupdateservice.exe`, `armsvc.exe`, `nvtelemetrycontainer.exe`, `nvidia update core.exe`, `nvidia web helper.exe`
- **Everything else still appears by real executable name.** No friendly tag means no hidden exclusion. If a process has internet traffic, it gets a line.
- **Tags improve readability; they never change the measured owner.** Bytes always belong to the actual process/service host Windows reports. A `svchost.exe` hosting several unrelated services cannot be split between those services by ETW; ByteHound lists the hosted service names instead of guessing. Tags describe the owning executable; they are not a claim about *what* was downloaded or where it came from. ByteHound does not record URLs, file names, or download contents.

> Background tags apply to traffic recorded by this build. Earlier records keep the labels they were written with. Programs without a known tag are still fully counted.

### Privacy: your usage history is yours

Everything ByteHound records stays on your PC.

- It stores **application/service names, session timestamps, and upload/download byte counts** only.
- It does **not** store packet contents, payload data, URLs, domains, remote destinations, or file names.
- It makes **no network calls**, no telemetry uploads, no cloud sync, no ads, and no account.
- The installer is local-only. The dashboard and tray do not call home.
- Journals are plain local files you can inspect, back up, or delete.

No subscription. No analytics. No “anonymous usage statistics.” The only thing ByteHound is watching is the traffic meter—not you.

---

## Accuracy and honest limits

ByteHound is a precise practical ledger, not a billing-grade meter or packet sniffer. Knowing its limits makes the numbers more useful:

- **Transport payload bytes.** Windows reports the transport payload `size` through ETW. ByteHound counts that. On-the-wire usage also has TCP/IP headers, retransmissions, and protocol overhead; those can make ISP or interface totals slightly higher. In a live test, a 1,500,000-byte HTTPS download appeared under `curl.exe` as 1,509,309 bytes of payload, including HTTP/TLS payload overhead reported by Windows.
- **ISP bills can differ.** Your ISP may count differently, round differently, bill in decimal units, or include overhead. Use ByteHound to see *which app or service* is responsible and *when*, not to dispute a bill to the byte.
- **Windows Data Usage Overview is different by design.** Windows counts interface/LAN traffic too. ByteHound excludes local traffic and adds session history plus background-service labels. Even for internet traffic, the two use different measurement points and are not expected to match exactly.
- **VPN and proxies.** Encrypted VPN traffic usually appears under the VPN process, not the sites/apps tunnelled through it. A local proxy can likewise own the traffic on the wire. ByteHound reports what Windows attributes to each process.
- **Shared host processes.** Multiple unrelated services in one `svchost.exe` cannot be separated by ETW. ByteHound shows the hosted service names together. Generic hosts (`backgroundTaskHost.exe`, `RuntimeBroker.exe`, browser child processes) may represent work done for another app.
- **Unknown or protected processes.** The kernel and a few protected processes can appear as `system` or `unknown (pid N)`. PID 0 and PID 4 network events are grouped under `system`.
- **Extreme bursts.** Real-time ETW uses bounded buffers. Under sustained bursts beyond what the consumer can drain, Windows may drop events. Normal desktop testing did not reveal loss; ByteHound does not promise byte-for-byte completeness during extreme bursts.
- **The service must be running.** Nothing is recorded while it is stopped or restarting. It starts at boot and restarts after failures at 5 s, 10 s, then 30 s, but a gap during recovery is not backfilled.
- **Sessions reflect activity, not open windows.** The 15-minute idle rule means background traffic can keep a session alive; an app sitting idle without traffic does not create one.
- **Tags cover known names.** Background tagging is a curated readability layer, not a complete classification of every program on Earth. Any unlisted program is still recorded under its executable name.

Free software can still be honest software. These limits are documented so every number ByteHound shows means exactly what it claims.

---

## Building from source

Zig 0.13.0 is the only build-time dependency. Neither Zig nor any other runtime is needed to install and run ByteHound. Scripts are compatible with Windows PowerShell 5.1.

The build script looks for Zig via the `ZIG` environment variable, a tools folder beside the repository, and `PATH`. From the repository root:

```powershell
.\build.ps1
```

This compiles `build\ByteHound.exe` and, unless `-SkipTests` is passed, builds and runs the native test executable. To assemble a distributable release ZIP (executable, installer scripts, README, checksums):

```powershell
.\package.ps1
```

The package is written under `dist\` as `ByteHound-1.0.0-win64.zip` with a `.sha256` file.

### Validation performed on this build

- `.\build.ps1` compiles the final executable and native test suite (`PASS`). Tests cover internet-vs-local IPv4/IPv6 filtering, per-app upload/download attribution, system traffic, the 15-minute idle boundary, midnight rollover, persistence, restart/session-ID continuation, torn-tail repair, corrupt-journal quarantine, process-start attribution with PID reuse, and background labels for Windows Update, Office Update, Edge Update, and Google Update.
- An elevated live ETW probe was verified against a known HTTPS download; the expected `curl.exe` entry matched delivered payload plus protocol payload overhead.
- The installed service recorded real traffic for multiple apps and background services. After several hours it had produced a valid journal with sessions and tagged entries including `svchost.exe [windows update]` and `svchost.exe [delivery optimization]`.
- The elevated installer was run end-to-end: files copied, service registered and started, Run entry and Start Menu shortcut created, `ExitCode=0`. Reinstall preserved the journal.
- The tray UI launched hidden and opened from a normal user session without a tray-registration failure being logged. The 1080×680 logical dashboard is DPI-aware, fits a 1366×768 display, and all three graph ranges were rendered and visually checked.

### Project layout

```text
ByteHound\
  README.md          This document
  build.ps1          Builds the app and runs native tests
  package.ps1        Builds and packages the release ZIP
  src\               Native C++/Win32 sources: service, ETW collector, store, UI, tray, probe
  assets\            Application icon sources and resources
  tests\             Native test sources
  installer\         Install.cmd, Install.ps1, Uninstall.cmd, Uninstall.ps1
  build\             Generated build output (ByteHound.exe, test binaries)
  dist\              Generated release packages
```

The release ZIP contains `ByteHound.exe`, `README.md`, the four installer/uninstaller scripts, and `SHA256SUMS.txt` in one folder. Install from that folder. For a development build, `Install.ps1` also finds `ByteHound.exe` in the repository’s `build\` folder.

---

## Troubleshooting

- **“ByteHound.exe was not found.”** Extract the complete release ZIP, or build from source first so `build\ByteHound.exe` exists.
- **The service did not start.** The installer prints recent entries from `%ProgramData%\ByteHound\logs\collector.log` and exits non-zero. Review that log, then try `sc.exe start ByteHoundSvc` or rerun the installer.
- **No tray icon after installing.** Check the notification-area overflow. You can open ByteHound from the Start Menu immediately; the tray icon returns at next sign-in. Check Task Manager > Startup or Settings > Apps > Startup if it never starts.
- **A background download does not show a friendly tag.** It is still listed under its real executable. Send the executable name as a suggestion so it can be added to the readability table. ByteHound never discards untagged traffic.
- **No new usage appears.** Confirm `ByteHoundSvc` is running. Traffic to LAN devices, localhost, private, link-local, multicast, or shared-address ranges is intentionally not counted.
- **I use a VPN.** Expect the VPN process to own the encrypted traffic. ByteHound cannot see individual apps inside an encrypted tunnel.
- **Install or uninstall will not proceed.** Close ByteHound tray/dashboard windows and tools holding the service open (such as `services.msc`), then retry. A restart clears a service stuck stopping.
- **Windows SmartScreen warns about the app.** ByteHound is not code-signed, so Windows may say “unknown publisher.” Only run copies you received from someone you trust and verify the SHA-256 checksum in `SHA256SUMS.txt`.

---

## The bottom line

You work hard for your data allowance. You should not have to guess which invisible Windows service, updater, or background app is spending it.

**ByteHound gives you the names, the numbers, the timeline, and the proof—without slowing down your PC, without sending your data anywhere, and without charging you a cent.**

[Get the latest release](../../releases/latest) · [Read the source](src) · [Report an issue](../../issues)

**ByteHound 1.0.0** — *Hunt down every megabyte.*

Provided as-is, free to use, with no warranty. Windows 10 x64.
