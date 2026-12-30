#include "service.h"

#include "collector.h"
#include "etw.h"

#include <string>
#include <map>
#include <vector>

namespace bh {
namespace {

struct ProbeTickContext {
    Collector* collector = nullptr;
    HANDLE stop = nullptr;
};

DWORD WINAPI ProbeTickThread(LPVOID param) {
    auto* ctx = static_cast<ProbeTickContext*>(param);
    while (WaitForSingleObject(ctx->stop, kTickIntervalMs) == WAIT_TIMEOUT) {
        ctx->collector->OnTimer(NowFileTime());
    }
    return 0;
}

struct ProbeStopContext {
    DWORD milliseconds = 0;
};

DWORD WINAPI ProbeStopThread(LPVOID param) {
    auto* ctx = static_cast<ProbeStopContext*>(param);
    Sleep(ctx->milliseconds);
    StopCollectorSession();
    return 0;
}

std::string StatsReport(const CollectorStats& s, bool ok, const std::wstring& error, uint32_t dayKey) {
    std::string text;
    text += std::string("probe_ok=") + (ok ? "1" : "0") + "\n";
    text += "error=" + WideToUtf8(error) + "\n";
    text += "day_key=" + std::to_string(dayKey) + "\n";
    text += "matched_events=" + std::to_string(s.matchedEvents) + "\n";
    text += "accounted_events=" + std::to_string(s.accountedEvents) + "\n";
    text += "excluded_local_events=" + std::to_string(s.excludedLocalEvents) + "\n";
    text += "bytes_upload=" + std::to_string(s.bytesUpload) + "\n";
    text += "bytes_download=" + std::to_string(s.bytesDownload) + "\n";
    text += "sessions_started=" + std::to_string(s.sessionsStarted) + "\n";
    text += "sessions_closed=" + std::to_string(s.sessionsClosed) + "\n";
    text += "flush_batches=" + std::to_string(s.flushBatches) + "\n";
    text += "write_failures=" + std::to_string(s.writeFailures) + "\n";
    return text;
}

}  // namespace

int RunProbe(int seconds, const std::wstring& dataDir, const std::wstring& reportPath) {
    if (seconds < 1) seconds = 1;
    CollectorOptions options;
    options.dataDir = dataDir;
    Collector collector(options);
    std::wstring error;
    bool initialized = collector.Initialize(error);
    HANDLE tickStop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    HANDLE tickThread = nullptr;
    ProbeTickContext tick{&collector, tickStop};
    if (initialized) {
        tickThread = CreateThread(nullptr, 0, &ProbeTickThread, &tick, 0, nullptr);
    }
    bool ok = false;
    std::wstring etwError;
    if (initialized) {
        ProbeStopContext stopCtx{static_cast<DWORD>(seconds) * 1000u};
        DWORD stopperId = 0;
        HANDLE stopper = CreateThread(nullptr, 0, &ProbeStopThread, &stopCtx, 0, &stopperId);
        ok = RunCollectorSession(collector, etwError);
        if (stopper) {
            WaitForSingleObject(stopper, 5000);
            CloseHandle(stopper);
        }
    } else {
        etwError = error;
    }
    SetEvent(tickStop);
    if (tickThread) {
        WaitForSingleObject(tickThread, INFINITE);
        CloseHandle(tickThread);
    }
    collector.OnTimer(NowFileTime());
    collector.FlushPending();
    collector.Shutdown();
    CollectorStats stats = collector.SnapshotStats();
    uint32_t today = TodayDayKey();
    LoadedDay day;
    LoadDay(dataDir, today, day);
    std::string report = StatsReport(stats, ok, etwError, today);
    report += "journal_valid=" + std::to_string(day.valid ? 1 : 0) + "\n";
    report += "journal_sessions=" + std::to_string(day.sessionCount()) + "\n";
    report += "journal_up=" + std::to_string(day.up()) + "\n";
    report += "journal_down=" + std::to_string(day.down()) + "\n";
    std::map<std::string, UsagePair> byApp;
    for (const auto& session : day.sessions) {
        for (const auto& usage : session.second.usage) {
            auto name = day.appNames.find(usage.first);
            std::string label = name == day.appNames.end() ? "unknown" : name->second;
            byApp[label].up += usage.second.up;
            byApp[label].down += usage.second.down;
        }
    }
    for (const auto& app : byApp) {
        report += "app=" + app.first + " up=" + std::to_string(app.second.up) +
                  " down=" + std::to_string(app.second.down) + "\n";
    }
    if (tickStop) CloseHandle(tickStop);
    HANDLE reportFile = CreateFileW(reportPath.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr,
                                    CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (reportFile != INVALID_HANDLE_VALUE) {
        DWORD written = 0;
        WriteFile(reportFile, report.data(), static_cast<DWORD>(report.size()), &written, nullptr);
        CloseHandle(reportFile);
    }
    return ok ? 0 : 2;
}

}  // namespace bh
