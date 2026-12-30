#include "collector.h"

#include <winsvc.h>

#include <algorithm>
#include <cstring>
#include <vector>

namespace bh {
namespace {

bool IsZero(const uint8_t* p, size_t n) {
    for (size_t i = 0; i < n; ++i) {
        if (p[i] != 0) return false;
    }
    return true;
}

bool IsInternetV4(const uint8_t* a) {
    const uint8_t b0 = a[0], b1 = a[1], b2 = a[2];
    if (b0 == 0 || b0 == 10 || b0 == 127 || b0 >= 224) return false;
    if (b0 == 100 && (b1 & 0xc0) == 64) return false;          // 100.64.0.0/10 shared / overlay
    if (b0 == 169 && b1 == 254) return false;                  // link-local
    if (b0 == 172 && b1 >= 16 && b1 <= 31) return false;       // private
    if (b0 == 192 && b1 == 0 && (b2 == 0 || b2 == 2)) return false;
    if (b0 == 192 && b1 == 88 && b2 == 99) return false;
    if (b0 == 192 && b1 == 168) return false;                  // private
    if (b0 == 198 && (b1 == 18 || b1 == 19)) return false;      // benchmarking
    if (b0 == 198 && b1 == 51 && b2 == 100) return false;      // documentation
    if (b0 == 203 && b1 == 0 && b2 == 113) return false;       // documentation
    return true;
}

// Readability tags for executables that are unambiguously updaters, sync
// clients, telemetry reporters, or Windows background plumbing. The raw
// executable name is always kept at the front of the label.
const wchar_t* KnownExecutableTag(const std::wstring& base) {
    struct Known {
        const wchar_t* exe;
        const wchar_t* tag;
    };
    static const Known kKnown[] = {
        // Windows Update / servicing
        {L"mousocoreworker.exe", L"Windows Update"},
        {L"usoclient.exe", L"Windows Update"},
        {L"wuauclt.exe", L"Windows Update"},
        {L"waasmedicagent.exe", L"Windows Update"},
        {L"tiworker.exe", L"Windows Update"},
        {L"trustedinstaller.exe", L"Windows Update"},
        {L"wusa.exe", L"Windows Update"},
        {L"windowsupdateelevatedinstaller.exe", L"Windows Update"},
        // Windows telemetry, diagnostics and reporting
        {L"compattelrunner.exe", L"Windows Telemetry"},
        {L"devicecensus.exe", L"Windows Telemetry"},
        {L"wermgr.exe", L"Windows Error Reporting"},
        // Windows security and Defender updates
        {L"smartscreen.exe", L"Windows Security"},
        {L"msmpeng.exe", L"Microsoft Defender"},
        {L"mpdefendercoreservice.exe", L"Microsoft Defender"},
        {L"mpcmdrun.exe", L"Microsoft Defender"},
        {L"nissrv.exe", L"Microsoft Defender"},
        {L"securityhealthservice.exe", L"Microsoft Defender"},
        {L"mssense.exe", L"Microsoft Defender"},
        // Microsoft browsers, updaters, sync clients and store
        {L"microsoftedgeupdate.exe", L"Edge Update"},
        {L"microsoftedgeupdateondemand.exe", L"Edge Update"},
        {L"msedgewebview2.exe", L"WebView2 runtime"},
        {L"officeclicktorun.exe", L"Office Update"},
        {L"officec2rclient.exe", L"Office Update"},
        {L"onedrive.exe", L"OneDrive Sync"},
        {L"onedrivestandaloneupdater.exe", L"OneDrive Update"},
        {L"onedrivesetup.exe", L"OneDrive Update"},
        {L"winstore.app.exe", L"Microsoft Store"},
        {L"appinstaller.exe", L"App Installer / winget"},
        {L"winget.exe", L"App Installer / winget"},
        // Generic Windows background hosts
        {L"backgroundtaskhost.exe", L"Background Task Host"},
        {L"runtimebroker.exe", L"Background Broker"},
        // Common third-party background updaters and sync clients
        {L"googleupdate.exe", L"Google Update"},
        {L"googlecrashhandler.exe", L"Google Update"},
        {L"googlecrashhandler64.exe", L"Google Update"},
        {L"googledrivefs.exe", L"Google Drive Sync"},
        {L"dropbox.exe", L"Dropbox Sync"},
        {L"dropboxupdate.exe", L"Dropbox Update"},
        {L"adobearm.exe", L"Adobe Update"},
        {L"adobeupdateservice.exe", L"Adobe Update"},
        {L"armsvc.exe", L"Adobe Update"},
        {L"nvtelemetrycontainer.exe", L"NVIDIA Telemetry"},
        {L"nvidia update core.exe", L"NVIDIA Update"},
        {L"nvidia web helper.exe", L"NVIDIA Background Helper"},
    };
    for (const Known& item : kKnown) {
        if (_wcsicmp(base.c_str(), item.exe) == 0) return item.tag;
    }
    return nullptr;
}

// Service names hosted by a PID. On a default Windows install these include
// Windows Update (wuauserv), telemetry (DiagTrack), Delivery Optimization
// (DoSvc), and the other services that share svchost.exe.
std::vector<std::wstring> ServiceNamesForPid(DWORD pid) {
    std::vector<std::wstring> names;
    SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_ENUMERATE_SERVICE);
    if (!scm) return names;
    for (int attempt = 0; attempt < 4; ++attempt) {
        DWORD bytesNeeded = 0;
        DWORD count = 0;
        DWORD resume = 0;
        BOOL ok = EnumServicesStatusExW(scm, SC_ENUM_PROCESS_INFO, SERVICE_WIN32, SERVICE_STATE_ALL,
                                        nullptr, 0, &bytesNeeded, &count, &resume, nullptr);
        if (ok || GetLastError() != ERROR_MORE_DATA || bytesNeeded == 0) break;
        std::vector<uint8_t> buffer(bytesNeeded + 4096);
        count = 0;
        resume = 0;
        DWORD bytes = static_cast<DWORD>(buffer.size());
        ok = EnumServicesStatusExW(scm, SC_ENUM_PROCESS_INFO, SERVICE_WIN32, SERVICE_STATE_ALL,
                                   buffer.data(), bytes, &bytesNeeded, &count, &resume, nullptr);
        if (ok) {
            auto* items = reinterpret_cast<LPENUM_SERVICE_STATUS_PROCESSW>(buffer.data());
            for (DWORD i = 0; i < count; ++i) {
                if (items[i].ServiceStatusProcess.dwProcessId == pid && items[i].lpServiceName) {
                    names.emplace_back(items[i].lpServiceName);
                }
            }
            break;
        }
        if (GetLastError() != ERROR_MORE_DATA) break;
    }
    CloseServiceHandle(scm);
    return names;
}

std::string BuildAppLabel(DWORD pid, const std::string& baseLower) {
    std::wstring base = Utf8ToWide(baseLower);
    if (base.empty()) return baseLower;
    if (const wchar_t* tag = KnownExecutableTag(base)) {
        return WideToUtf8(base + L" [" + tag + L"]");
    }
    if (_wcsicmp(base.c_str(), L"svchost.exe") != 0) return baseLower;

    struct Tag {
        int priority;
        std::wstring text;
    };
    std::vector<Tag> tags;
    for (const std::wstring& service : ServiceNamesForPid(pid)) {
        Tag tag{100, service};
        if (_wcsicmp(service.c_str(), L"wuauserv") == 0) tag = {0, L"Windows Update"};
        else if (_wcsicmp(service.c_str(), L"DiagTrack") == 0) tag = {1, L"Telemetry (DiagTrack)"};
        else if (_wcsicmp(service.c_str(), L"DoSvc") == 0) tag = {2, L"Delivery Optimization"};
        else if (_wcsicmp(service.c_str(), L"UsoSvc") == 0) tag = {3, L"Update Orchestrator"};
        else if (_wcsicmp(service.c_str(), L"WaaSMedicSvc") == 0) tag = {4, L"Update Medic"};
        else if (_wcsicmp(service.c_str(), L"BITS") == 0) tag = {5, L"BITS"};
        else if (_wcsicmp(service.c_str(), L"InstallService") == 0) tag = {6, L"Microsoft Store Install"};
        tags.push_back(std::move(tag));
    }
    if (tags.empty()) return baseLower;
    std::sort(tags.begin(), tags.end(), [](const Tag& a, const Tag& b) {
        if (a.priority != b.priority) return a.priority < b.priority;
        return _wcsicmp(a.text.c_str(), b.text.c_str()) < 0;
    });
    const size_t shown = std::min<size_t>(3, tags.size());
    std::wstring joined;
    for (size_t i = 0; i < shown; ++i) {
        if (i > 0) joined += L", ";
        joined += tags[i].text;
    }
    if (tags.size() > shown) joined += FormatW(L", +%u more", static_cast<unsigned>(tags.size() - shown));
    return WideToUtf8(base + L" [" + joined + L"]");
}

}  // namespace

bool IsInternetAddress(const uint8_t* address, bool ipv6) {
    if (!address) return false;
    if (!ipv6) return IsInternetV4(address);
    if (IsZero(address, 10) && address[10] == 0xff && address[11] == 0xff) {
        return IsInternetV4(address + 12);  // IPv4-mapped IPv6
    }
    if (IsZero(address, 15) && address[15] == 1) return false;  // ::1
    if (IsZero(address, 16)) return false;
    if (address[0] == 0xfe || address[0] == 0xff) return false; // link/site-local, multicast
    if ((address[0] & 0xfe) == 0xfc) return false;              // unique-local fc00::/7
    if (address[0] == 0x00 && address[1] == 0x64 && address[2] == 0xff &&
        address[3] == 0x9b && IsZero(address + 4, 8)) {
        return IsInternetV4(address + 12);  // well-known NAT64
    }
    if ((address[0] & 0xe0) == 0x20) {  // global unicast 2000::/3
        if (address[0] == 0x20 && address[1] == 0x01 && address[2] == 0x0d && address[3] == 0xb8)
            return false;  // documentation 2001:db8::/32
        if (address[0] == 0x20 && address[1] == 0x01 && address[2] == 0x00 && address[3] == 0x02 &&
            address[4] == 0x00 && address[5] == 0x00)
            return false;  // benchmarking 2001:2::/48
        return true;
    }
    return false;
}

Collector::Collector(const CollectorOptions& options) : options_(options) {
    if (options_.dataDir.empty()) options_.dataDir = DataDirectory();
    if (options_.idleFiletime == 0) options_.idleFiletime = kSessionIdleFiletime;
}

Collector::~Collector() { Shutdown(); }

bool Collector::Initialize(std::wstring& error) {
    InitializeCriticalSection(&cs_);
    initialized_ = true;
    if (!EnsureDirectory(options_.dataDir)) {
        error = L"Unable to create ByteHound data directory: " + options_.dataDir;
        return false;
    }
    nextProcessCleanupTick_ = GetTickCount64() + kFingerprintIntervalMs;
    return true;
}

void Collector::Shutdown() {
    if (!initialized_) return;
    EnterCriticalSection(&cs_);
    if (!shutDown_) {
        CloseCurrentLocked();
        if (writer_) {
            writer_->Close();
            writer_.reset();
        }
        for (auto& item : processes_) {
            if (item.second.handle) CloseHandle(item.second.handle);
        }
        processes_.clear();
        shutDown_ = true;
    }
    LeaveCriticalSection(&cs_);
    DeleteCriticalSection(&cs_);
    initialized_ = false;
}

Collector::ProcEntry* Collector::ResolveProcessLocked(uint32_t pid) {
    auto found = processes_.find(pid);
    if (found != processes_.end()) {
        // Entries first seen through Kernel-Process start events carry the raw
        // executable name. Resolve their readability tag on first network use.
        if (!found->second.labelResolved) {
            if (!found->second.baseName.empty() && found->second.baseName != "system") {
                found->second.name = BuildAppLabel(pid, found->second.baseName);
            }
            found->second.labelResolved = true;
        }
        return &found->second;
    }

    ProcEntry entry;
    entry.lastSeenTick = GetTickCount64();
    if (pid == 0 || pid == 4) {
        entry.name = "system";
        entry.baseName = "system";
        entry.labelResolved = true;
    } else {
        HANDLE handle = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
        if (!handle) return nullptr;
        entry.handle = handle;
        wchar_t path[1024];
        DWORD length = static_cast<DWORD>(_countof(path));
        if (QueryFullProcessImageNameW(handle, 0, path, &length) && length > 0) {
            std::wstring full(path, length);
            size_t slash = full.find_last_of(L"\\/");
            std::wstring base = slash == std::wstring::npos ? full : full.substr(slash + 1);
            if (!base.empty()) CharLowerBuffW(base.data(), static_cast<DWORD>(base.size()));
            entry.baseName = WideToUtf8(base);
            entry.name = BuildAppLabel(pid, entry.baseName);
        }
        if (entry.name.empty()) {
            entry.name = WideToUtf8(FormatW(L"unknown (pid %u)", pid));
            entry.baseName = entry.name;
        }
        entry.labelResolved = true;
    }
    auto inserted = processes_.emplace(pid, std::move(entry));
    return &inserted.first->second;
}

void Collector::OnProcessStart(uint32_t pid, const std::wstring& imagePath) {
    if (!initialized_ || shutDown_ || pid == 0 || imagePath.empty()) return;
    std::wstring base = imagePath;
    size_t slash = base.find_last_of(L"\\/");
    if (slash != std::wstring::npos) base = base.substr(slash + 1);
    if (base.empty()) return;
    CharLowerBuffW(base.data(), static_cast<DWORD>(base.size()));
    std::string name = WideToUtf8(base);
    if (name.empty()) return;

    EnterCriticalSection(&cs_);
    auto found = processes_.find(pid);
    if (found != processes_.end()) {
        if (found->second.handle) {
            // A new process owns this PID; drop the old process object.
            CloseHandle(found->second.handle);
            found->second.handle = nullptr;
        }
        found->second.name = std::move(name);
        found->second.baseName = found->second.name;
        found->second.labelResolved = false;
        found->second.appDay = 0;
        found->second.appId = 0;
        found->second.lastSeenTick = GetTickCount64();
    } else {
        ProcEntry entry;
        entry.name = std::move(name);
        entry.baseName = entry.name;
        entry.labelResolved = false;
        entry.lastSeenTick = GetTickCount64();
        processes_.emplace(pid, std::move(entry));
    }
    LeaveCriticalSection(&cs_);
}

void Collector::CleanupProcessesLocked() {
    ULONGLONG nowTick = GetTickCount64();
    for (auto it = processes_.begin(); it != processes_.end();) {
        ProcEntry& entry = it->second;
        if (entry.handle) {
            DWORD code = 0;
            if (!GetExitCodeProcess(entry.handle, &code) || code != STILL_ACTIVE) {
                // Keep the name briefly: ETW can deliver the last network events
                // of a process after its process object has already exited.
                CloseHandle(entry.handle);
                entry.handle = nullptr;
            }
        }
        bool stale = entry.handle == nullptr && entry.lastSeenTick != 0 &&
                     nowTick > entry.lastSeenTick && nowTick - entry.lastSeenTick > 5ULL * 60ULL * 1000ULL;
        if (stale) {
            it = processes_.erase(it);
        } else {
            ++it;
        }
    }
    // appId is assigned per open day writer; a writer change invalidates cached IDs.
    for (auto& item : processes_) {
        if (item.second.appDay != writerDay_) {
            item.second.appDay = 0;
            item.second.appId = 0;
        }
    }
}

bool Collector::CalendarForLocked(uint64_t ft, uint32_t& dayKey) {
    if (calendar_.valid && ft >= calendar_.startFt && ft < calendar_.endFt) {
        dayKey = calendar_.dayKey;
        return true;
    }
    FILETIME filetime{};
    filetime.dwLowDateTime = static_cast<DWORD>(ft & 0xffffffffULL);
    filetime.dwHighDateTime = static_cast<DWORD>(ft >> 32);
    SYSTEMTIME utc{}, local{};
    if (!FileTimeToSystemTime(&filetime, &utc) || !SystemTimeToTzSpecificLocalTime(nullptr, &utc, &local)) {
        return false;
    }
    dayKey = static_cast<uint32_t>(local.wYear) * 10000u + local.wMonth * 100u + local.wDay;
    CalendarCache next{};
    next.dayKey = dayKey;
    SYSTEMTIME localStart = local;
    localStart.wHour = localStart.wMinute = localStart.wSecond = localStart.wMilliseconds = 0;
    SYSTEMTIME utcStart{}, utcEnd{};
    SYSTEMTIME localEnd = localStart;
    int nextDays = DaysFromCivil(local.wYear, local.wMonth, local.wDay) + 1;
    int ny; unsigned nm, nd;
    CivilFromDays(nextDays, ny, nm, nd);
    localEnd.wYear = static_cast<WORD>(ny);
    localEnd.wMonth = static_cast<WORD>(nm);
    localEnd.wDay = static_cast<WORD>(nd);
    FILETIME startFt{}, endFt{};
    if (TzSpecificLocalTimeToSystemTime(nullptr, &localStart, &utcStart) &&
        TzSpecificLocalTimeToSystemTime(nullptr, &localEnd, &utcEnd) &&
        SystemTimeToFileTime(&utcStart, &startFt) && SystemTimeToFileTime(&utcEnd, &endFt)) {
        next.startFt = (static_cast<uint64_t>(startFt.dwHighDateTime) << 32) | startFt.dwLowDateTime;
        next.endFt = (static_cast<uint64_t>(endFt.dwHighDateTime) << 32) | endFt.dwLowDateTime;
        next.valid = next.endFt > next.startFt;
    }
    calendar_ = next;
    return true;
}

bool Collector::EnsureWriterLocked(uint32_t dayKey) {
    if (writer_ && writerDay_ == dayKey && writer_->IsOpen()) return true;
    if (writer_) {
        writer_->Close();
        writer_.reset();
    }
    ULONGLONG nowTick = GetTickCount64();
    if (failedWriterDay_ == dayKey && nowTick < nextWriterRetryTick_) return false;
    auto fresh = std::make_unique<DayWriter>();
    std::wstring error;
    if (!fresh->Open(options_.dataDir, dayKey, error)) {
        failedWriterDay_ = dayKey;
        nextWriterRetryTick_ = nowTick + 30000;
        ++stats_.writeFailures;
        LogFailureLocked(L"Journal open failed: " + error);
        return false;
    }
    writer_ = std::move(fresh);
    writerDay_ = dayKey;
    failedWriterDay_ = 0;
    for (auto& item : processes_) item.second.appDay = 0;
    return true;
}

bool Collector::StartSessionLocked(uint32_t dayKey, uint64_t startFt) {
    if (!EnsureWriterLocked(dayKey)) return false;
    uint32_t id = writer_->NextSessionId();
    if (!writer_->WriteSessionStart(id, startFt)) {
        ++stats_.writeFailures;
        LogFailureLocked(L"Unable to write session start record");
        writer_.reset();
        writerDay_ = 0;
        return false;
    }
    active_ = true;
    sessionId_ = id;
    sessionDay_ = dayKey;
    sessionStartFt_ = startFt;
    sessionLastFt_ = startFt;
    pending_.clear();
    ++stats_.sessionsStarted;
    return true;
}

bool Collector::WritePendingLocked() {
    if (!active_ || pending_.empty() || !writer_ || !writer_->IsOpen()) return true;
    bool ok = writer_->WriteHeartbeat(sessionId_, sessionLastFt_);
    for (const auto& item : pending_) {
        if (!ok) break;
        if (item.second.up == 0 && item.second.down == 0) continue;
        ok = writer_->WriteUsage(sessionId_, item.first, item.second.up, item.second.down);
    }
    if (ok) ok = writer_->Flush();
    pending_.clear();
    lastFlushTick_ = GetTickCount64();
    if (!ok) {
        ++stats_.writeFailures;
        LogFailureLocked(L"Journal write failed; closing this in-memory session");
        if (writer_) {
            writer_->Close();
            writer_.reset();
        }
        writerDay_ = 0;
        active_ = false;
        return false;
    }
    ++stats_.flushBatches;
    return true;
}

void Collector::FlushLocked() {
    if (!active_ || pending_.empty()) return;
    WritePendingLocked();
}

void Collector::CloseCurrentLocked() {
    if (!active_) return;
    bool writerUsable = writer_ && writer_->IsOpen();
    if (writerUsable && !pending_.empty()) writerUsable = WritePendingLocked();
    // WritePendingLocked clears active_ only on failure; remember the id explicitly.
    if (writerUsable && writer_ && writer_->IsOpen()) {
        if (!writer_->WriteSessionEnd(sessionId_, sessionLastFt_) || !writer_->Flush()) {
            ++stats_.writeFailures;
            LogFailureLocked(L"Unable to finalize session record");
            writer_.reset();
            writerDay_ = 0;
        }
    }
    if (active_) ++stats_.sessionsClosed;
    active_ = false;
    pending_.clear();
    sessionId_ = 0;
}

void Collector::FlushPending() {
    if (!initialized_ || shutDown_) return;
    EnterCriticalSection(&cs_);
    FlushLocked();
    LeaveCriticalSection(&cs_);
}

void Collector::OnNetworkEvent(uint16_t eventId, uint32_t pid, uint32_t size,
                               const uint8_t* remote, uint64_t timestampFt) {
    if (!initialized_ || shutDown_ || size == 0 || !remote || timestampFt == 0) return;
    if (eventId != 10 && eventId != 11 && eventId != 42 && eventId != 43 &&
        eventId != 26 && eventId != 27 && eventId != 58 && eventId != 59) return;
    bool sent = false, ipv6 = false;
    switch (eventId) {
        case 10: case 42: sent = true; break;
        case 11: case 43: sent = false; break;
        case 26: case 58: sent = true; ipv6 = true; break;
        case 27: case 59: sent = false; ipv6 = true; break;
        default: return;
    }

    EnterCriticalSection(&cs_);
    ++stats_.matchedEvents;
    if (!IsInternetAddress(remote, ipv6)) {
        ++stats_.excludedLocalEvents;
        LeaveCriticalSection(&cs_);
        return;
    }
    ++stats_.accountedEvents;
    if (sent) stats_.bytesUpload += size; else stats_.bytesDownload += size;

    uint32_t eventDay = 0;
    if (!CalendarForLocked(timestampFt, eventDay)) {
        LeaveCriticalSection(&cs_);
        return;
    }

    if (active_) {
        bool differentDay = eventDay != sessionDay_;
        bool idleGap = timestampFt > sessionLastFt_ &&
                        timestampFt - sessionLastFt_ >= options_.idleFiletime;
        if (differentDay || idleGap) CloseCurrentLocked();
    }
    if (!active_) {
        if (!StartSessionLocked(eventDay, timestampFt)) {
            LeaveCriticalSection(&cs_);
            return;
        }
    }
    if (active_) {
        ProcEntry* proc = ResolveProcessLocked(pid);
        if (proc) proc->lastSeenTick = GetTickCount64();
        std::string fallback = WideToUtf8(FormatW(L"unknown (pid %u)", pid));
        const std::string& appName = proc && !proc->name.empty() ? proc->name : fallback;
        uint16_t appId = 0;
        if (proc && proc->appDay == writerDay_ && proc->appId != 0) {
            appId = proc->appId;
        } else {
            appId = writer_ ? writer_->GetOrCreateAppId(appName) : 0;
            if (proc && appId != 0) {
                proc->appDay = writerDay_;
                proc->appId = appId;
            }
        }
        if (appId == 0 || !writer_ || !writer_->IsOpen()) {
            ++stats_.writeFailures;
            LogFailureLocked(L"Unable to register application in the day journal");
            if (writer_) writer_.reset();
            writerDay_ = 0;
            active_ = false;
            pending_.clear();
        } else {
            UsagePair& usage = pending_[appId];
            if (sent) usage.up += size; else usage.down += size;
            if (timestampFt > sessionLastFt_) sessionLastFt_ = timestampFt;
        }
    }
    LeaveCriticalSection(&cs_);
}

void Collector::OnTimer(uint64_t nowFt) {
    if (!initialized_ || shutDown_) return;
    EnterCriticalSection(&cs_);
    ULONGLONG nowTick = GetTickCount64();
    if (active_) {
        if (nowFt > sessionLastFt_ && nowFt - sessionLastFt_ >= options_.idleFiletime) {
            CloseCurrentLocked();
        } else if (!pending_.empty() &&
                   (lastFlushTick_ == 0 || nowTick - lastFlushTick_ >= kFlushIntervalMs)) {
            FlushLocked();
        }
    }
    if (nowTick >= nextProcessCleanupTick_) {
        CleanupProcessesLocked();
        nextProcessCleanupTick_ = nowTick + kFingerprintIntervalMs;
    }
    LeaveCriticalSection(&cs_);
}

CollectorStats Collector::SnapshotStats() {
    CollectorStats copy{};
    if (!initialized_) return stats_;
    EnterCriticalSection(&cs_);
    copy = stats_;
    LeaveCriticalSection(&cs_);
    return copy;
}

void Collector::LogFailureLocked(const std::wstring& message) {
    ULONGLONG nowTick = GetTickCount64();
    if (lastFailureLogTick_ != 0 && nowTick - lastFailureLogTick_ < 30000) return;
    lastFailureLogTick_ = nowTick;
    LogMessage(message);
}

}  // namespace bh
