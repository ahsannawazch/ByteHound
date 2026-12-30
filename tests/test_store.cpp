#include "collector.h"
#include "common.h"
#include "store.h"

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <string>
#include <vector>

using namespace bh;

namespace {

int gFailures = 0;

void Check(bool condition, const char* expression, int line) {
    if (!condition) {
        ++gFailures;
        std::fprintf(stderr, "FAIL line %d: %s\n", line, expression);
    }
}

#define CHECK(expr) Check((expr), #expr, __LINE__)

uint64_t LocalFt(int dayOffset, int hour, int minute, int second) {
    int days = DaysFromDayKey(TodayDayKey()) + dayOffset;
    uint32_t key = DayKeyFromDays(days);
    int y; unsigned m, d;
    CivilFromDays(days, y, m, d);
    (void)key;
    SYSTEMTIME local{};
    local.wYear = static_cast<WORD>(y);
    local.wMonth = static_cast<WORD>(m);
    local.wDay = static_cast<WORD>(d);
    local.wHour = static_cast<WORD>(hour);
    local.wMinute = static_cast<WORD>(minute);
    local.wSecond = static_cast<WORD>(second);
    SYSTEMTIME utc{};
    TzSpecificLocalTimeToSystemTime(nullptr, &local, &utc);
    FILETIME ft{};
    SystemTimeToFileTime(&utc, &ft);
    return (static_cast<uint64_t>(ft.dwHighDateTime) << 32) | ft.dwLowDateTime;
}

std::string SelfName() {
    wchar_t path[1024];
    DWORD n = _countof(path);
    QueryFullProcessImageNameW(GetCurrentProcess(), 0, path, &n);
    std::wstring full(path, n);
    size_t slash = full.find_last_of(L"\\/");
    std::wstring base = slash == std::wstring::npos ? full : full.substr(slash + 1);
    CharLowerBuffW(base.data(), static_cast<DWORD>(base.size()));
    return WideToUtf8(base);
}

const uint8_t kV4Public[] = {8, 8, 8, 8};
const uint8_t kV4Public2[] = {1, 1, 1, 1};
const uint8_t kV4Private[] = {192, 168, 1, 50};
const uint8_t kV6Public[] = {0x26, 0x06, 0x47, 0x00, 0x47, 0x00, 0, 0, 0, 0, 0, 0, 0, 0, 0x11, 0x11};
const uint8_t kV6Public2[] = {0x2a, 0x00, 0x14, 0x50, 0x40, 0x01, 0x08, 0x02, 0, 0, 0, 0, 0, 0, 0x08, 0x08};
const uint8_t kV6Link[] = {0xfe, 0x80, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1};

uint64_t UsageFor(const LoadedSession& s, uint16_t appId, bool upload) {
    auto it = s.usage.find(appId);
    if (it == s.usage.end()) return 0;
    return upload ? it->second.up : it->second.down;
}

}  // namespace

int main() {
    CHECK(FormatBytes(0) == L"0 MB");
    CHECK(FormatBytes(1024) == L"1.0 KB");
    CHECK(FormatBytes(1024ULL * 1024) == L"1.00 MB");
    CHECK(FormatBytes(1024ULL * 1024 * 1024) == L"1.00 GB");
    CHECK(FormatDayCompact(20261230) == L"Wed, 30 Dec 2026");

    bool v4public[] = {true, true, false, false, false, true, false, false, false, false, false};
    uint32_t v4list[][4] = {
        {8, 8, 8, 8}, {93, 184, 216, 34}, {192, 168, 1, 1}, {10, 1, 2, 3},
        {172, 16, 0, 1}, {172, 32, 0, 1}, {127, 0, 0, 1}, {169, 254, 5, 5},
        {224, 0, 0, 251}, {198, 18, 0, 1}, {100, 64, 0, 1}};
    for (int i = 0; i < 11; ++i) {
        uint8_t bytes[4] = {static_cast<uint8_t>(v4list[i][0]), static_cast<uint8_t>(v4list[i][1]),
                            static_cast<uint8_t>(v4list[i][2]), static_cast<uint8_t>(v4list[i][3])};
        CHECK(IsInternetAddress(bytes, false) == v4public[i]);
    }
    const uint8_t v6loop[] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1};
    const uint8_t v6ula[] = {0xfd, 0x12, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1};
    const uint8_t v6multi[] = {0xff, 0x02, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1};
    const uint8_t v6doc[] = {0x20, 0x01, 0x0d, 0xb8, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1};
    const uint8_t v6mappedPublic[] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xff, 8, 8, 8, 8};
    const uint8_t v6mappedPrivate[] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xff, 192, 168, 1, 1};
    const uint8_t v6nat64[] = {0x00, 0x64, 0xff, 0x9b, 0, 0, 0, 0, 0, 0, 0, 0, 8, 8, 8, 8};
    CHECK(IsInternetAddress(kV6Public, true));
    CHECK(!IsInternetAddress(kV6Link, true));
    CHECK(!IsInternetAddress(v6loop, true));
    CHECK(!IsInternetAddress(v6ula, true));
    CHECK(!IsInternetAddress(v6multi, true));
    CHECK(!IsInternetAddress(v6doc, true));
    CHECK(IsInternetAddress(v6mappedPublic, true));
    CHECK(!IsInternetAddress(v6mappedPrivate, true));
    CHECK(IsInternetAddress(v6nat64, true));

    // Keep test journals beside the test executable; this works for any checkout
    // location and never touches the real ProgramData journals.
    std::wstring dataDir = ModuleDirectory() + L"\\testdata-" + std::to_wstring(GetCurrentProcessId());
    std::error_code ec;
    std::filesystem::remove_all(dataDir, ec);
    SetEnvironmentVariableW(L"BYTEHOUND_LOG_DIR", (dataDir + L"\\logs").c_str());
    CollectorOptions options;
    options.dataDir = dataDir;
    std::wstring error;
    Collector c(options);
    CHECK(c.Initialize(error));
    if (!error.empty()) std::fwprintf(stderr, L"init error: %s\n", error.c_str());

    uint32_t today = TodayDayKey();
    uint32_t tomorrow = DayKeyFromDays(DaysFromDayKey(today) + 1);
    uint32_t pid = GetCurrentProcessId();
    std::string self = SelfName();
    (void)self;

    c.OnNetworkEvent(10, pid, 1000, kV4Public, LocalFt(0, 10, 0, 0));
    c.OnNetworkEvent(11, pid, 2000, kV4Public, LocalFt(0, 10, 0, 1));
    c.OnNetworkEvent(42, 4, 700, kV4Public, LocalFt(0, 10, 0, 2));
    c.OnNetworkEvent(43, pid, 300, kV4Public2, LocalFt(0, 10, 0, 3));
    c.OnNetworkEvent(26, pid, 400, kV6Public, LocalFt(0, 10, 0, 4));
    c.OnNetworkEvent(59, pid, 500, kV6Public2, LocalFt(0, 10, 0, 5));
    c.OnNetworkEvent(10, pid, 5000, kV4Private, LocalFt(0, 10, 0, 6));
    c.OnNetworkEvent(27, pid, 6000, kV6Link, LocalFt(0, 10, 0, 7));
    c.OnNetworkEvent(10, 0, 999, kV4Public, LocalFt(0, 10, 0, 8));
    c.FlushPending();

    uint64_t ftNow = LocalFt(0, 10, 5, 0);
    c.OnTimer(ftNow);
    LoadedDay day;
    CHECK(LoadDay(dataDir, today, day));
    CHECK(day.exists && day.valid);
    CHECK(day.sessions.size() == 1);
    if (!day.sessions.empty()) {
        const LoadedSession& s = day.sessions.begin()->second;
        CHECK(s.id == 1);
        CHECK(!s.ended);
        CHECK(s.up() == 3099);
        CHECK(s.down() == 2800);
        CHECK(s.total() == 5899);
        auto pid4 = std::find_if(day.appNames.begin(), day.appNames.end(),
                                 [](const auto& p) { return p.second == "system"; });
        CHECK(pid4 != day.appNames.end());
        // PID 4 and PID 0 network events are both attributed to "system".
        if (pid4 != day.appNames.end()) CHECK(UsageFor(s, pid4->first, true) == 1699);
        auto selfIt = std::find_if(day.appNames.begin(), day.appNames.end(),
                                   [&](const auto& p) { return p.second == self; });
        CHECK(selfIt != day.appNames.end());
        if (selfIt != day.appNames.end()) {
            CHECK(UsageFor(s, selfIt->first, true) == 1400);
            CHECK(UsageFor(s, selfIt->first, false) == 2800);
        }
    }
    CollectorStats st = c.SnapshotStats();
    CHECK(st.accountedEvents == 7);
    CHECK(st.excludedLocalEvents == 2);
    CHECK(st.bytesUpload == 3099);
    CHECK(st.bytesDownload == 2800);
    CHECK(st.sessionsStarted == 1);
    CHECK(st.sessionsClosed == 0);
    CHECK(st.writeFailures == 0);

    // A gap of 15 minutes starts a new session; the old one is finalized.
    c.OnNetworkEvent(11, pid, 1200, kV4Public, LocalFt(0, 10, 20, 10));
    c.FlushPending();
    CHECK(LoadDay(dataDir, today, day));
    CHECK(day.sessions.size() == 2);
    CHECK(day.sessions[1].ended);
    CHECK(day.sessions[2].total() == 1200);
    CHECK(day.total() == 5899 + 1200);
    st = c.SnapshotStats();
    CHECK(st.sessionsStarted == 2);
    CHECK(st.sessionsClosed == 1);

    // Crossing local midnight closes the old day's session and opens a fresh journal.
    c.OnNetworkEvent(10, pid, 222, kV4Public, LocalFt(1, 0, 1, 0));
    c.FlushPending();
    LoadedDay nextDay;
    CHECK(LoadDay(dataDir, tomorrow, nextDay));
    CHECK(nextDay.valid && nextDay.sessions.size() == 1);
    CHECK(nextDay.total() == 222);
    CHECK(LoadDay(dataDir, today, day) && day.sessions[2].ended);
    c.OnTimer(LocalFt(1, 0, 16, 1));
    CHECK(LoadDay(dataDir, tomorrow, nextDay) && nextDay.sessions[1].ended);
    st = c.SnapshotStats();
    CHECK(st.sessionsClosed == 3);
    c.FlushPending();
    c.Shutdown();

    // Restart the collector on an existing day and append. Session IDs must continue.
    Collector c2(options);
    CHECK(c2.Initialize(error));
    c2.OnNetworkEvent(11, pid, 300, kV4Public, LocalFt(0, 11, 0, 0));
    c2.FlushPending();
    c2.Shutdown();
    CHECK(LoadDay(dataDir, today, day));
    CHECK(day.sessions.size() == 3);
    CHECK(day.sessions[3].total() == 300);
    CHECK(day.sessions[3].ended);
    CHECK(day.total() == 7099 + 300);

    // Simulate a torn tail after a crash. The next writer must repair it and keep all prior records.
    std::wstring path = DayFilePath(dataDir, today);
    HANDLE h = CreateFileW(path.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    CHECK(h != INVALID_HANDLE_VALUE);
    if (h != INVALID_HANDLE_VALUE) {
        DWORD written = 0;
        const char garbage[] = "\x7f\x00\x00\x00BROKEN";
        WriteFile(h, garbage, sizeof(garbage) - 1, &written, nullptr);
        CloseHandle(h);
    }
    LoadedDay torn;
    CHECK(LoadDay(dataDir, today, torn));
    CHECK(torn.valid && torn.fileSize > torn.validSize);
    Collector c3(options);
    CHECK(c3.Initialize(error));
    c3.OnNetworkEvent(10, pid, 55, kV4Public, LocalFt(0, 11, 10, 0));
    c3.FlushPending();
    c3.Shutdown();
    CHECK(LoadDay(dataDir, today, day));
    CHECK(day.valid && day.fileSize == day.validSize);
    CHECK(day.sessions.size() == 4);
    CHECK(day.total() == 7399 + 55);
    CHECK(day.sessionCount() == 4);

    // Process-start events name short-lived programs and refresh names on PID reuse.
    Collector c4(options);
    CHECK(c4.Initialize(error));
    c4.OnProcessStart(424242, L"\\Device\\HarddiskVolume3\\Tools\\MyApp.EXE");
    c4.OnNetworkEvent(11, 424242, 321, kV4Public, LocalFt(0, 11, 15, 0));
    c4.OnProcessStart(424242, L"C:\\Other\\NextTool.exe");
    c4.OnNetworkEvent(11, 424242, 123, kV4Public, LocalFt(0, 11, 15, 1));
    c4.FlushPending();
    c4.Shutdown();
    CHECK(LoadDay(dataDir, today, day));
    CHECK(day.sessions.size() == 5);
    if (day.sessions.count(5)) {
        const LoadedSession& s = day.sessions[5];
        CHECK(s.total() == 444);
        bool foundMyApp = false, foundNext = false;
        for (const auto& usage : s.usage) {
            auto name = day.appNames.find(usage.first);
            if (name == day.appNames.end()) continue;
            if (name->second == "myapp.exe") {
                foundMyApp = true;
                CHECK(usage.second.down == 321);
            }
            if (name->second == "nexttool.exe") {
                foundNext = true;
                CHECK(usage.second.down == 123);
            }
        }
        CHECK(foundMyApp && foundNext);
    }

    // Known background updaters get readable tags while keeping the executable
    // name first. These synthetic PIDs never need to be real processes.
    Collector c6(options);
    CHECK(c6.Initialize(error));
    c6.OnProcessStart(500001, L"C:\\Windows\\System32\\MoUsoCoreWorker.exe");
    c6.OnNetworkEvent(11, 500001, 500, kV4Public, LocalFt(0, 11, 25, 0));
    c6.OnProcessStart(500002, L"C:\\Program Files\\Common Files\\microsoft shared\\ClickToRun\\OfficeClickToRun.exe");
    c6.OnNetworkEvent(11, 500002, 600, kV4Public, LocalFt(0, 11, 25, 1));
    c6.OnProcessStart(500003, L"C:\\Program Files (x86)\\Microsoft\\EdgeUpdate\\MicrosoftEdgeUpdate.exe");
    c6.OnNetworkEvent(11, 500003, 700, kV4Public, LocalFt(0, 11, 25, 2));
    c6.OnProcessStart(500004, L"C:\\Program Files (x86)\\Google\\Update\\GoogleUpdate.exe");
    c6.OnNetworkEvent(11, 500004, 800, kV4Public, LocalFt(0, 11, 25, 3));
    c6.FlushPending();
    c6.Shutdown();
    CHECK(LoadDay(dataDir, today, day));
    CHECK(day.sessions.size() == 6);
    if (day.sessions.count(6)) {
        const LoadedSession& s = day.sessions[6];
        CHECK(s.total() == 2600);
        bool update = false, office = false, edge = false, google = false;
        for (const auto& usage : s.usage) {
            auto name = day.appNames.find(usage.first);
            if (name == day.appNames.end()) continue;
            if (name->second == "mousocoreworker.exe [windows update]") update = true;
            if (name->second == "officeclicktorun.exe [office update]") office = true;
            if (name->second == "microsoftedgeupdate.exe [edge update]") edge = true;
            if (name->second == "googleupdate.exe [google update]") google = true;
        }
        CHECK(update && office && edge && google);
    }

    // An unreadable existing journal is quarantined, never overwritten, and must not
    // prevent recording for the rest of that day.
    uint32_t dayAfter = DayKeyFromDays(DaysFromDayKey(today) + 2);
    std::wstring badPath = DayFilePath(dataDir, dayAfter);
    HANDLE bad = CreateFileW(badPath.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                             FILE_ATTRIBUTE_NORMAL, nullptr);
    CHECK(bad != INVALID_HANDLE_VALUE);
    if (bad != INVALID_HANDLE_VALUE) {
        const char garbage[] = "NOT A BYTEHOUND JOURNAL";
        DWORD written = 0;
        WriteFile(bad, garbage, sizeof(garbage) - 1, &written, nullptr);
        CloseHandle(bad);
    }
    Collector c5(options);
    CHECK(c5.Initialize(error));
    c5.OnNetworkEvent(11, pid, 77, kV4Public, LocalFt(2, 0, 5, 0));
    c5.FlushPending();
    c5.Shutdown();
    LoadedDay recovered;
    CHECK(LoadDay(dataDir, dayAfter, recovered));
    CHECK(recovered.valid && recovered.total() == 77);
    std::wstring pattern = badPath + L".corrupt-*";
    WIN32_FIND_DATAW found{};
    HANDLE search = FindFirstFileW(pattern.c_str(), &found);
    CHECK(search != INVALID_HANDLE_VALUE);
    if (search != INVALID_HANDLE_VALUE) CloseHandle(search);

    std::filesystem::remove_all(dataDir, ec);
    if (gFailures == 0) {
        std::printf("PASS: ByteHound storage, attribution, filtering, and session tests\n");
    } else {
        std::printf("FAILED: %d checks\n", gFailures);
    }
    return gFailures == 0 ? 0 : 1;
}
