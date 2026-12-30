#include "service.h"

#include "collector.h"
#include "etw.h"

#include <sddl.h>

#include <string>

namespace bh {
namespace {

SERVICE_STATUS_HANDLE g_statusHandle = nullptr;
SERVICE_STATUS g_status{};
HANDLE g_stopEvent = nullptr;
HANDLE g_tickStop = nullptr;
HANDLE g_tickThread = nullptr;
HANDLE g_uiQuitEvent = nullptr;

void ReportStatus(DWORD state, DWORD exitCode = NO_ERROR, DWORD waitHint = 0) {
    static DWORD checkpoint = 1;
    g_status.dwServiceType = SERVICE_WIN32_OWN_PROCESS;
    g_status.dwCurrentState = state;
    g_status.dwWin32ExitCode = exitCode;
    g_status.dwServiceSpecificExitCode = 0;
    g_status.dwWaitHint = waitHint;
    if (state == SERVICE_START_PENDING) {
        g_status.dwControlsAccepted = 0;
        g_status.dwCheckPoint = checkpoint++;
    } else {
        g_status.dwCheckPoint = 0;
        g_status.dwControlsAccepted =
            (state == SERVICE_RUNNING)
                ? (SERVICE_ACCEPT_STOP | SERVICE_ACCEPT_SHUTDOWN | SERVICE_ACCEPT_PRESHUTDOWN)
                : 0;
    }
    if (g_statusHandle) SetServiceStatus(g_statusHandle, &g_status);
}

DWORD WINAPI ServiceControlHandler(DWORD control, DWORD, LPVOID, LPVOID) {
    switch (control) {
        case SERVICE_CONTROL_STOP:
        case SERVICE_CONTROL_SHUTDOWN:
        case SERVICE_CONTROL_PRESHUTDOWN:
            if (g_status.dwCurrentState == SERVICE_RUNNING) {
                ReportStatus(SERVICE_STOP_PENDING, NO_ERROR, 5000);
            }
            if (g_stopEvent) SetEvent(g_stopEvent);
            // Stopping the ETW session causes ProcessTrace to drain and return.
            StopCollectorSession();
            return NO_ERROR;
        case SERVICE_CONTROL_INTERROGATE:
            if (g_statusHandle) SetServiceStatus(g_statusHandle, &g_status);
            return NO_ERROR;
        default:
            return ERROR_CALL_NOT_IMPLEMENTED;
    }
}

struct TickContext {
    Collector* collector = nullptr;
    HANDLE stop = nullptr;
    HANDLE uiQuit = nullptr;
};

DWORD WINAPI TickThreadProc(LPVOID param) {
    auto* ctx = static_cast<TickContext*>(param);
    HANDLE waits[2] = {ctx->stop, ctx->uiQuit};
    const DWORD count = ctx->uiQuit ? 2 : 1;
    while (true) {
        const DWORD result = WaitForMultipleObjects(count, waits, FALSE, kTickIntervalMs);
        if (result == WAIT_TIMEOUT) {
            ctx->collector->OnTimer(NowFileTime());
            continue;
        }
        if (result == WAIT_OBJECT_0 + 1) {
            // An explicit "Quit ByteHound" from the user's tray/dashboard asks
            // the collector to stop completely until Windows starts it again.
            LogMessage(L"Collector stop requested from the ByteHound tray menu");
            StopCollectorSession();
        }
        break;
    }
    return 0;
}

HANDLE CreateUiQuitEvent() {
    PSECURITY_DESCRIPTOR descriptor = nullptr;
    SECURITY_ATTRIBUTES attributes{};
    attributes.nLength = sizeof(attributes);
    // SYSTEM and Administrators have full control; interactive authenticated
    // users may only signal this event (EVENT_MODIFY_STATE = 0x0002).
    if (ConvertStringSecurityDescriptorToSecurityDescriptorW(
            L"D:(A;;GA;;;SY)(A;;GA;;;BA)(A;;0x0002;;;AU)", SDDL_REVISION_1, &descriptor, nullptr)) {
        attributes.lpSecurityDescriptor = descriptor;
    }
    HANDLE event = CreateEventW(descriptor ? &attributes : nullptr, TRUE, FALSE, kCollectorQuitEvent);
    if (descriptor) LocalFree(descriptor);
    return event;
}

void WriteServiceStats(const CollectorStats& stats) {
    std::wstring summary = FormatW(
        L"Collector stats: accounted_events=%llu excluded_local_events=%llu bytes_up=%llu bytes_down=%llu "
        L"sessions_started=%llu sessions_closed=%llu flush_batches=%llu write_failures=%llu",
        static_cast<unsigned long long>(stats.accountedEvents),
        static_cast<unsigned long long>(stats.excludedLocalEvents),
        static_cast<unsigned long long>(stats.bytesUpload),
        static_cast<unsigned long long>(stats.bytesDownload),
        static_cast<unsigned long long>(stats.sessionsStarted),
        static_cast<unsigned long long>(stats.sessionsClosed),
        static_cast<unsigned long long>(stats.flushBatches),
        static_cast<unsigned long long>(stats.writeFailures));
    LogMessage(summary);
}

VOID WINAPI ServiceMain(DWORD, LPWSTR*) {
    g_statusHandle = RegisterServiceCtrlHandlerExW(kServiceName, &ServiceControlHandler, nullptr);
    if (!g_statusHandle) return;
    ReportStatus(SERVICE_START_PENDING, NO_ERROR, 3000);

    g_stopEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    g_tickStop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    g_uiQuitEvent = CreateUiQuitEvent();
    CollectorOptions options;
    options.dataDir = DataDirectory();
    Collector collector(options);
    std::wstring error;
    if (!g_stopEvent || !g_tickStop || !g_uiQuitEvent || !collector.Initialize(error)) {
        LogMessage(L"Service startup failed: " + (error.empty() ? L"unable to create synchronization objects" : error));
        collector.Shutdown();
        if (g_tickStop) CloseHandle(g_tickStop);
        if (g_uiQuitEvent) CloseHandle(g_uiQuitEvent);
        if (g_stopEvent) CloseHandle(g_stopEvent);
        g_tickStop = nullptr;
        g_uiQuitEvent = nullptr;
        g_stopEvent = nullptr;
        ReportStatus(SERVICE_STOPPED, ERROR_SERVICE_SPECIFIC_ERROR);
        return;
    }
    LogMessage(L"ByteHound service starting");
    TickContext tick{&collector, g_tickStop, g_uiQuitEvent};
    g_tickThread = CreateThread(nullptr, 0, &TickThreadProc, &tick, 0, nullptr);
    ReportStatus(SERVICE_RUNNING);
    std::wstring etwError;
    bool ok = RunCollectorSession(collector, etwError, g_stopEvent);
    if (!ok) LogMessage(L"ETW collector failed: " + etwError);

    SetEvent(g_tickStop);
    if (g_tickThread) {
        WaitForSingleObject(g_tickThread, INFINITE);
        CloseHandle(g_tickThread);
        g_tickThread = nullptr;
    }
    collector.OnTimer(NowFileTime());
    collector.FlushPending();
    collector.Shutdown();
    WriteServiceStats(collector.SnapshotStats());
    CloseHandle(g_tickStop);
    CloseHandle(g_uiQuitEvent);
    CloseHandle(g_stopEvent);
    g_tickStop = nullptr;
    g_uiQuitEvent = nullptr;
    g_stopEvent = nullptr;
    LogMessage(ok ? L"ByteHound service stopped" : L"ByteHound service stopped after a collector error");
    ReportStatus(SERVICE_STOPPED, ok ? NO_ERROR : ERROR_SERVICE_SPECIFIC_ERROR);
}

}  // namespace

int RunServiceDispatcher() {
    SERVICE_TABLE_ENTRYW table[] = {
        {const_cast<LPWSTR>(kServiceName), &ServiceMain},
        {nullptr, nullptr},
    };
    if (!StartServiceCtrlDispatcherW(table)) return static_cast<int>(GetLastError());
    return 0;
}

}  // namespace bh
