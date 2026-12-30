#pragma once

#include "common.h"
#include "store.h"

#include <memory>
#include <unordered_map>

namespace bh {

struct CollectorOptions {
    std::wstring dataDir;
    uint64_t idleFiletime = kSessionIdleFiletime;
};

struct CollectorStats {
    uint64_t matchedEvents = 0;
    uint64_t accountedEvents = 0;
    uint64_t excludedLocalEvents = 0;
    uint64_t bytesUpload = 0;
    uint64_t bytesDownload = 0;
    uint64_t sessionsStarted = 0;
    uint64_t sessionsClosed = 0;
    uint64_t flushBatches = 0;
    uint64_t writeFailures = 0;
};

bool IsInternetAddress(const uint8_t* address, bool ipv6);

class Collector {
public:
    explicit Collector(const CollectorOptions& options);
    ~Collector();
    Collector(const Collector&) = delete;
    Collector& operator=(const Collector&) = delete;

    bool Initialize(std::wstring& error);
    void Shutdown();

    // Event IDs: IPv4 10/11 TCP tx/rx, 42/43 UDP tx/rx;
    // IPv6 26/27 TCP tx/rx, 58/59 UDP tx/rx. remote is the external endpoint.
    void OnNetworkEvent(uint16_t eventId, uint32_t pid, uint32_t size,
                        const uint8_t* remote, uint64_t timestampFt);
    // Supplied by the Kernel-Process ETW provider so very short-lived apps are
    // still attributed after their process object has already exited.
    void OnProcessStart(uint32_t pid, const std::wstring& imagePath);
    void OnTimer(uint64_t nowFt);
    void FlushPending();
    CollectorStats SnapshotStats();

private:
    struct ProcEntry {
        HANDLE handle = nullptr;
        std::string name;
        std::string baseName;
        bool labelResolved = false;
        uint32_t appDay = 0;
        uint16_t appId = 0;
        ULONGLONG lastSeenTick = 0;
    };
    struct CalendarCache {
        bool valid = false;
        uint32_t dayKey = 0;
        uint64_t startFt = 0;
        uint64_t endFt = 0;
    };

    bool CalendarForLocked(uint64_t ft, uint32_t& dayKey);
    bool EnsureWriterLocked(uint32_t dayKey);
    bool StartSessionLocked(uint32_t dayKey, uint64_t startFt);
    bool WritePendingLocked();
    void FlushLocked();
    void CloseCurrentLocked();
    ProcEntry* ResolveProcessLocked(uint32_t pid);
    void CleanupProcessesLocked();
    void LogFailureLocked(const std::wstring& message);

    CollectorOptions options_;
    CRITICAL_SECTION cs_{};
    bool initialized_ = false;
    bool shutDown_ = false;
    std::unique_ptr<DayWriter> writer_;
    uint32_t writerDay_ = 0;
    uint32_t failedWriterDay_ = 0;
    ULONGLONG nextWriterRetryTick_ = 0;
    bool active_ = false;
    uint32_t sessionId_ = 0;
    uint32_t sessionDay_ = 0;
    uint64_t sessionStartFt_ = 0;
    uint64_t sessionLastFt_ = 0;
    std::unordered_map<uint16_t, UsagePair> pending_;
    std::unordered_map<uint32_t, ProcEntry> processes_;
    CalendarCache calendar_;
    ULONGLONG lastFlushTick_ = 0;
    ULONGLONG nextProcessCleanupTick_ = 0;
    ULONGLONG lastFailureLogTick_ = 0;
    CollectorStats stats_{};
};

}  // namespace bh
