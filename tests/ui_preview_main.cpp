// Scratch preview harness for the ByteHound UI. Not part of the shipped app.
//
//   ByteHoundUiPreview.exe                 seed preview data, then run the UI
//   ByteHoundUiPreview.exe --no-seed       run the UI against existing data
//   ByteHoundUiPreview.exe --startup       seed/hidden tray launch (with --no-seed: no reseed)
//   ByteHoundUiPreview.exe --seed-only     only (re)generate the synthetic journals
//   ByteHoundUiPreview.exe --append-live   append live traffic to today's active session
//   ByteHoundUiPreview.exe --data-dir DIR  override the scratch data directory
//
// Data defaults to <exe dir>\preview-data (never ProgramData). Running the
// harness sets BYTEHOUND_DATA_DIR to that scratch folder before starting the UI.

#include "common.h"
#include "store.h"
#include "ui.h"

#include <shellapi.h>
#include <winsvc.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <string>
#include <vector>

using namespace bh;

namespace {

uint64_t LocalFt(int dayOffset, int minuteOfDay) {
    const int days = DaysFromDayKey(TodayDayKey()) + dayOffset;
    int y;
    unsigned m, d;
    CivilFromDays(days, y, m, d);
    SYSTEMTIME local{};
    local.wYear = static_cast<WORD>(y);
    local.wMonth = static_cast<WORD>(m);
    local.wDay = static_cast<WORD>(d);
    local.wHour = static_cast<WORD>(minuteOfDay / 60);
    local.wMinute = static_cast<WORD>(minuteOfDay % 60);
    local.wSecond = 0;
    SYSTEMTIME utc{};
    TzSpecificLocalTimeToSystemTime(nullptr, &local, &utc);
    FILETIME ft{};
    SystemTimeToFileTime(&utc, &ft);
    return (static_cast<uint64_t>(ft.dwHighDateTime) << 32) | ft.dwLowDateTime;
}

std::wstring ExeDir() {
    std::vector<wchar_t> buffer(4096);
    DWORD n = GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
    if (n == 0) return L".";
    std::wstring path(buffer.data(), n);
    size_t pos = path.find_last_of(L"\\/");
    return pos == std::wstring::npos ? L"." : path.substr(0, pos);
}

bool ContainsProgramData(const std::wstring& path) {
    std::wstring lower = path;
    std::transform(lower.begin(), lower.end(), lower.begin(), [](wchar_t ch) { return static_cast<wchar_t>(towlower(ch)); });
    return lower.find(L"programdata") != std::wstring::npos;
}

bool Has(const std::wstring& arg) {
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    bool found = false;
    for (int i = 1; i < argc; ++i) {
        if (_wcsicmp(argv[i], arg.c_str()) == 0) found = true;
    }
    if (argv) LocalFree(argv);
    return found;
}

uint64_t MB(double value) {
    return static_cast<uint64_t>(std::llround(value * 1024.0 * 1024.0));
}

class Rng {
public:
    explicit Rng(uint32_t seed) : state_(seed ? seed : 0x9E3779B9u) {}
    uint32_t Next() {
        uint32_t x = state_;
        x ^= x << 13;
        x ^= x >> 17;
        x ^= x << 5;
        state_ = x;
        return x;
    }
    double Unit() { return static_cast<double>(Next() & 0xffffffu) / static_cast<double>(0x1000000u); }

private:
    uint32_t state_;
};

struct AppProfile {
    const wchar_t* name;
    double upFraction;
};

const AppProfile kApps[] = {
    {L"chrome.exe", 0.14},
    {L"msedge.exe", 0.18},
    {L"ms-teams.exe", 0.64},
    {L"spotify.exe", 0.035},
    {L"steam.exe", 0.08},
    {L"onedrive.exe", 0.80},
    {L"discord.exe", 0.36},
    {L"code.exe", 0.22},
    {L"firefox.exe", 0.16},
    {L"system", 0.46},
    {L"unknown (pid 4212)", 0.50},
};
constexpr int kAppCount = static_cast<int>(sizeof(kApps) / sizeof(kApps[0]));

struct DaySpec {
    int offset;
    double megabytes;
    int sessionCount;
};

const DaySpec kDays[] = {
    {-27, 3.8, 3},  {-26, 0.0, 0},  {-25, 7.2, 5},  {-24, 2.1, 2},  {-23, 11.6, 6},
    {-22, 4.4, 4},  {-21, 0.0, 0},  {-20, 8.9, 5},  {-19, 1.7, 2},  {-18, 6.3, 5},
    {-17, 13.2, 6}, {-16, 4.9, 4},  {-15, 0.0, 0},  {-14, 8.6, 5},  {-13, 9.4, 6},
    {-12, 0.0, 0},  {-11, 14.7, 7}, {-10, 4.2, 4},  {-9, 17.5, 7},  {-8, 2.6, 3},
    {-7, 7.8, 6},   {-6, 11.4, 6},  {-5, 5.1, 4},   {-4, 15.2, 8},  {-3, 3.5, 3},
    {-2, 10.6, 6},  {-1, 18.2, 7},
};

bool WriteToday(DayWriter& writer) {
    struct AppAmount {
        const wchar_t* name;
        double downMb;
        double upMb;
    };
    struct SessionSpec {
        int startOffset;
        int duration;
        std::vector<AppAmount> apps;
    };
    const std::vector<SessionSpec> sessions = {
        {0, 10, {{L"msedge.exe", 0.95, 0.10}, {L"system", 0.12, 0.08}}},
        {14, 8, {{L"spotify.exe", 0.77, 0.03}}},
        {25, 14, {{L"chrome.exe", 1.08, 0.17}, {L"ms-teams.exe", 0.14, 0.19}, {L"onedrive.exe", 0.03, 0.17}}},
        {43, 7, {{L"discord.exe", 0.52, 0.13}, {L"system", 0.20, 0.13}}},
        {54, 21, {{L"chrome.exe", 1.38, 0.24}, {L"ms-teams.exe", 0.27, 0.45}, {L"spotify.exe", 0.40, 0.02},
                  {L"onedrive.exe", 0.06, 0.24}, {L"msedge.exe", 0.19, 0.04}, {L"system", 0.06, 0.04}}},
        {79, 7, {{L"discord.exe", 0.41, 0.12}, {L"system", 0.08, 0.07}}},
        {89, 11, {{L"chrome.exe", 0.66, 0.12}, {L"ms-teams.exe", 0.12, 0.21}}},
        {103, 9, {{L"steam.exe", 1.10, 0.08}, {L"chrome.exe", 0.29, 0.05}}},
        {115, 10, {{L"chrome.exe", 0.43, 0.07}, {L"spotify.exe", 0.38, 0.01}}},
    };
    SYSTEMTIME local{};
    GetLocalTime(&local);
    const int nowMinute = static_cast<int>(local.wHour) * 60 + static_cast<int>(local.wMinute);
    const int baseMinute = std::max(0, nowMinute - 128);
    for (size_t i = 0; i < sessions.size(); ++i) {
        const uint32_t id = static_cast<uint32_t>(i + 1);
        const int startMin = baseMinute + sessions[i].startOffset;
        const int endMin = std::min(1439, startMin + sessions[i].duration);
        if (!writer.WriteSessionStart(id, LocalFt(0, startMin))) return false;
        for (const AppAmount& app : sessions[i].apps) {
            const uint16_t appId = writer.GetOrCreateAppId(WideToUtf8(app.name));
            if (appId == 0) return false;
            if (!writer.WriteUsage(id, appId, MB(app.upMb), MB(app.downMb))) return false;
        }
        if (i + 1 == sessions.size()) {
            if (!writer.WriteHeartbeat(id, LocalFt(0, endMin))) return false;
        } else {
            if (!writer.WriteSessionEnd(id, LocalFt(0, endMin))) return false;
        }
    }
    return true;
}

bool WriteHistoricalDay(const std::wstring& dataDir, int offset, double targetMb, int sessionCount) {
    const uint32_t key = DayKeyFromDays(DaysFromDayKey(TodayDayKey()) + offset);
    DayWriter writer;
    std::wstring error;
    if (!writer.Open(dataDir, key, error)) {
        std::fwprintf(stderr, L"preview: open failed for %u: %s\n", key, error.c_str());
        return false;
    }
    Rng rng(0x51ED270Bu ^ (static_cast<uint32_t>(offset + 100) * 2654435761u));
    const uint64_t target = MB(targetMb);
    std::vector<double> weights(static_cast<size_t>(sessionCount));
    double sumW = 0.0;
    for (double& w : weights) {
        w = 0.42 + rng.Unit() * 1.20;
        sumW += w;
    }
    const int biggest = std::max(0, sessionCount / 2 - 1);
    weights[static_cast<size_t>(biggest)] *= 1.35;
    sumW = 0.0;
    for (double w : weights) sumW += w;

    uint64_t assignedTotal = 0;
    for (int i = 0; i < sessionCount; ++i) {
        const uint32_t id = static_cast<uint32_t>(i + 1);
        uint64_t sessionTotal;
        if (i + 1 == sessionCount) {
            sessionTotal = target > assignedTotal ? target - assignedTotal : 0;
        } else {
            sessionTotal = MB(targetMb) > 0 ? static_cast<uint64_t>(std::llround(static_cast<double>(target) * (weights[static_cast<size_t>(i)] / sumW))) : 0;
            if (sessionTotal > target - assignedTotal) sessionTotal = target - assignedTotal;
            assignedTotal += sessionTotal;
        }
        if (sessionTotal == 0) continue;
        int startMinute = 8 * 60 + 12 + (i * 13 * 60) / std::max(1, sessionCount - 1) + static_cast<int>(rng.Next() % 9u);
        startMinute = std::min(startMinute, 22 * 60 + 20);
        int duration = 8 + static_cast<int>(rng.Next() % 36u);
        duration = std::min(duration, 1439 - startMinute);
        const uint64_t startFt = LocalFt(offset, startMinute);
        const uint64_t endFt = LocalFt(offset, startMinute + std::max(2, duration));
        if (!writer.WriteSessionStart(id, startFt)) return false;

        int appCount = 2 + static_cast<int>(rng.Next() % 4u);
        if (i == biggest) appCount = std::min(5, kAppCount);
        std::vector<int> chosen;
        int cursor = (i == biggest) ? 0 : static_cast<int>(rng.Next() % static_cast<uint32_t>(kAppCount));
        for (int guard = 0; guard < kAppCount && static_cast<int>(chosen.size()) < appCount; ++guard) {
            int idx = (cursor + guard * 3) % kAppCount;
            if (std::find(chosen.begin(), chosen.end(), idx) == chosen.end()) chosen.push_back(idx);
        }
        appCount = static_cast<int>(chosen.size());
        std::vector<double> appWeights(static_cast<size_t>(appCount));
        double sum = 0.0;
        for (double& w : appWeights) {
            w = 0.28 + rng.Unit() * 1.15;
            sum += w;
        }
        uint64_t assignedApps = 0;
        for (int a = 0; a < appCount; ++a) {
            const AppProfile& profile = kApps[chosen[static_cast<size_t>(a)]];
            uint64_t appTotal = (a + 1 == appCount) ? (sessionTotal > assignedApps ? sessionTotal - assignedApps : 0)
                                                    : static_cast<uint64_t>(std::llround(static_cast<double>(sessionTotal) * (appWeights[static_cast<size_t>(a)] / sum)));
            if (appTotal > sessionTotal - assignedApps) appTotal = sessionTotal - assignedApps;
            assignedApps += appTotal;
            const uint64_t up = static_cast<uint64_t>(std::llround(static_cast<double>(appTotal) * std::clamp(profile.upFraction + (rng.Unit() - 0.5) * 0.08, 0.01, 0.98)));
            const uint64_t down = appTotal >= up ? appTotal - up : 0;
            const uint16_t appId = writer.GetOrCreateAppId(WideToUtf8(profile.name));
            if (appId == 0 || !writer.WriteUsage(id, appId, up, down)) return false;
        }
        if (!writer.WriteSessionEnd(id, endFt)) return false;
    }
    writer.Close();
    return true;
}

bool SeedData(const std::wstring& dataDir, const std::wstring& exeDir) {
    std::error_code ec;
    if (ContainsProgramData(dataDir)) {
        std::fwprintf(stderr, L"preview: refusing to write synthetic data under ProgramData (%s)\n", dataDir.c_str());
        return false;
    }
    // Only clear our own scratch folders, never an arbitrary existing directory.
    std::wstring scratch = exeDir + L"\\preview-data";
    if (_wcsicmp(dataDir.c_str(), scratch.c_str()) == 0) {
        std::filesystem::remove_all(dataDir, ec);
    }
    std::filesystem::create_directories(dataDir, ec);
    for (const DaySpec& day : kDays) {
        const uint32_t key = DayKeyFromDays(DaysFromDayKey(TodayDayKey()) + day.offset);
        std::wstring path = DayFilePath(dataDir, key);
        std::error_code rm;
        std::filesystem::remove(path, rm);
        if (day.sessionCount <= 0 || day.megabytes <= 0.0) continue;
        if (!WriteHistoricalDay(dataDir, day.offset, day.megabytes, day.sessionCount)) return false;
    }
    const uint32_t todayKey = TodayDayKey();
    std::wstring todayPath = DayFilePath(dataDir, todayKey);
    std::error_code rm;
    std::filesystem::remove(todayPath, rm);
    DayWriter writer;
    std::wstring error;
    if (!writer.Open(dataDir, todayKey, error)) {
        std::fwprintf(stderr, L"preview: open today failed: %s\n", error.c_str());
        return false;
    }
    if (!WriteToday(writer)) return false;
    writer.Close();

    LoadedDay today;
    LoadDay(dataDir, todayKey, today);
    uint32_t largestId = 0;
    uint64_t largestTotal = 0;
    for (const auto& item : today.sessions) {
        if (item.second.total() > largestTotal) {
            largestTotal = item.second.total();
            largestId = item.second.id;
        }
    }
    std::fwprintf(stdout, L"preview: seeded %s (today=%u, total=%s, sessions=%llu, largest=%u)\n",
                  dataDir.c_str(), todayKey, FormatBytes(today.total()).c_str(),
                  static_cast<unsigned long long>(today.sessionCount()), largestId);
    for (const auto& item : today.sessions) {
        std::fwprintf(stdout, L"  session %u total=%s\n", item.second.id,
                      FormatBytes(item.second.total()).c_str());
    }
    return true;
}

bool AppendLive(const std::wstring& dataDir) {
    const uint32_t key = TodayDayKey();
    DayWriter writer;
    std::wstring error;
    if (!writer.Open(dataDir, key, error)) {
        std::fwprintf(stderr, L"preview: append open failed: %s\n", error.c_str());
        return false;
    }
    const uint16_t appId = writer.GetOrCreateAppId("chrome.exe");
    if (appId == 0) return false;
    // Session 9 is the still-open morning session in the synthetic today file.
    if (!writer.WriteUsage(9, appId, MB(0.12), MB(1.70))) return false;
    if (!writer.WriteHeartbeat(9, NowFileTime())) return false;
    writer.Close();
    std::fwprintf(stdout, L"preview: appended live traffic to session 9 (+%s down, +%s up)\n",
                  FormatBytes(MB(1.70)).c_str(), FormatBytes(MB(0.12)).c_str());
    return true;
}

std::wstring DataDirFromArgs(const std::wstring& exeDir) {
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    std::wstring dir;
    for (int i = 1; i < argc; ++i) {
        if (_wcsicmp(argv[i], L"--data-dir") == 0 && i + 1 < argc) dir = argv[i + 1];
    }
    if (argv) LocalFree(argv);
    if (!dir.empty()) return dir;
    wchar_t env[4096];
    DWORD n = GetEnvironmentVariableW(L"BYTEHOUND_DATA_DIR", env, _countof(env));
    if (n > 0 && n < _countof(env)) return std::wstring(env, n);
    return exeDir + L"\\preview-data";
}

}  // namespace

int main() {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    const std::wstring exeDir = ExeDir();
    const std::wstring dataDir = DataDirFromArgs(exeDir);
    if (ContainsProgramData(dataDir)) {
        std::fwprintf(stderr, L"preview: refusing to use ProgramData path %s; pass --data-dir with a scratch folder.\n", dataDir.c_str());
        return 2;
    }
    SetEnvironmentVariableW(L"BYTEHOUND_DATA_DIR", dataDir.c_str());
    const std::wstring logDir = exeDir + L"\\logs";
    SetEnvironmentVariableW(L"BYTEHOUND_LOG_DIR", logDir.c_str());

    if (Has(L"--append-live")) {
        return AppendLive(dataDir) ? 0 : 1;
    }
    if (Has(L"--seed-only") || !Has(L"--no-seed")) {
        if (!SeedData(dataDir, exeDir)) return 1;
    }
    if (Has(L"--seed-only")) return 0;

    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    int rc = RunUiApp(GetModuleHandleW(nullptr), argc, argv);
    if (argv) LocalFree(argv);
    return rc;
}
