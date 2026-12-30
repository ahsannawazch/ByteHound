#include "common.h"

#include <cstdarg>
#include <cstdio>
#include <cwchar>
#include <mutex>

namespace bh {
namespace {

const wchar_t* const kLongWeekdays[] = {
    L"Sunday", L"Monday", L"Tuesday", L"Wednesday", L"Thursday", L"Friday", L"Saturday"};
const wchar_t* const kShortWeekdays[] = {
    L"Sun", L"Mon", L"Tue", L"Wed", L"Thu", L"Fri", L"Sat"};
const wchar_t* const kLongMonths[] = {
    L"", L"January", L"February", L"March", L"April", L"May", L"June",
    L"July", L"August", L"September", L"October", L"November", L"December"};
const wchar_t* const kShortMonths[] = {
    L"", L"Jan", L"Feb", L"Mar", L"Apr", L"May", L"Jun",
    L"Jul", L"Aug", L"Sep", L"Oct", L"Nov", L"Dec"};

std::wstring ParentDirectory(const std::wstring& path) {
    size_t pos = path.find_last_of(L"\\/");
    if (pos == std::wstring::npos) return L"";
    if (pos == 2 && path[1] == L':') return path.substr(0, 3);
    return path.substr(0, pos);
}

bool ConvertFileTimeToLocal(uint64_t filetime, SYSTEMTIME& local) {
    FILETIME ft{};
    ft.dwLowDateTime = static_cast<DWORD>(filetime & 0xffffffffULL);
    ft.dwHighDateTime = static_cast<DWORD>(filetime >> 32);
    SYSTEMTIME utc{};
    if (!FileTimeToSystemTime(&ft, &utc)) return false;
    return SystemTimeToTzSpecificLocalTime(nullptr, &utc, &local) != FALSE;
}

}  // namespace

std::wstring FormatW(const wchar_t* fmt, ...) {
    wchar_t buffer[512];
    va_list args;
    va_start(args, fmt);
    int n = _vsnwprintf(buffer, _countof(buffer) - 1, fmt, args);
    va_end(args);
    if (n < 0) n = _countof(buffer) - 1;
    buffer[n] = L'\0';
    return std::wstring(buffer);
}

std::wstring ModuleDirectory() {
    std::vector<wchar_t> buffer(4096);
    DWORD n = GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
    if (n == 0) return L"";
    std::wstring path(buffer.data(), n);
    size_t pos = path.find_last_of(L"\\/");
    return pos == std::wstring::npos ? L"" : path.substr(0, pos);
}

std::wstring DataDirectory() {
    wchar_t env[4096];
    DWORD n = GetEnvironmentVariableW(L"BYTEHOUND_DATA_DIR", env, _countof(env));
    if (n > 0 && n < _countof(env)) {
        std::wstring value(env, n);
        while (!value.empty() && (value.back() == L'\\' || value.back() == L'/')) value.pop_back();
        return value;
    }
    n = GetEnvironmentVariableW(L"ProgramData", env, _countof(env));
    std::wstring base = (n > 0 && n < _countof(env)) ? std::wstring(env, n) : L"C:\\ProgramData";
    while (!base.empty() && (base.back() == L'\\' || base.back() == L'/')) base.pop_back();
    return base + L"\\ByteHound\\data";
}

std::wstring LogDirectory() {
    wchar_t env[4096];
    DWORD n = GetEnvironmentVariableW(L"BYTEHOUND_LOG_DIR", env, _countof(env));
    if (n > 0 && n < _countof(env)) {
        std::wstring value(env, n);
        while (!value.empty() && (value.back() == L'\\' || value.back() == L'/')) value.pop_back();
        return value;
    }
    std::wstring parent = ParentDirectory(DataDirectory());
    if (parent.size() == 3 && parent[1] == L':') parent = parent.substr(0, 2);
    return parent.empty() ? (ModuleDirectory() + L"\\logs") : parent + L"\\logs";
}

bool EnsureDirectory(const std::wstring& path) {
    if (path.empty()) return false;
    DWORD attrs = GetFileAttributesW(path.c_str());
    if (attrs != INVALID_FILE_ATTRIBUTES) return (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0;
    std::wstring parent = ParentDirectory(path);
    if (!parent.empty() && parent != path) {
        DWORD parentAttrs = GetFileAttributesW(parent.c_str());
        if (parentAttrs == INVALID_FILE_ATTRIBUTES && !EnsureDirectory(parent)) return false;
    }
    if (CreateDirectoryW(path.c_str(), nullptr)) return true;
    DWORD err = GetLastError();
    if (err == ERROR_ALREADY_EXISTS) {
        attrs = GetFileAttributesW(path.c_str());
        return attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0;
    }
    return false;
}

std::wstring DayFilePath(const std::wstring& dataDir, uint32_t dayKey) {
    return FormatW(L"%s\\usage-%04u-%02u-%02u.bhg", dataDir.c_str(),
                   dayKey / 10000u, (dayKey / 100u) % 100u, dayKey % 100u);
}

std::string WideToUtf8(const std::wstring& value) {
    if (value.empty()) return {};
    int size = WideCharToMultiByte(CP_UTF8, 0, value.data(), static_cast<int>(value.size()),
                                   nullptr, 0, nullptr, nullptr);
    if (size <= 0) return {};
    std::string out(static_cast<size_t>(size), '\0');
    WideCharToMultiByte(CP_UTF8, 0, value.data(), static_cast<int>(value.size()),
                        out.data(), size, nullptr, nullptr);
    return out;
}

std::wstring Utf8ToWide(const std::string& value) {
    if (value.empty()) return {};
    int size = MultiByteToWideChar(CP_UTF8, 0, value.data(), static_cast<int>(value.size()), nullptr, 0);
    if (size <= 0) return {};
    std::wstring out(static_cast<size_t>(size), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, value.data(), static_cast<int>(value.size()), out.data(), size);
    return out;
}

uint64_t NowFileTime() {
    FILETIME ft{};
    GetSystemTimePreciseAsFileTime(&ft);
    return (static_cast<uint64_t>(ft.dwHighDateTime) << 32) | ft.dwLowDateTime;
}

int DaysFromCivil(int y, unsigned m, unsigned d) {
    y -= m <= 2;
    const int era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = static_cast<unsigned>(y - era * 400);
    const unsigned doy = (153 * (m + (m > 2 ? static_cast<unsigned>(-3) : 9)) + 2) / 5 + d - 1;
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + static_cast<int>(doe) - 719468;
}

void CivilFromDays(int z, int& y, unsigned& m, unsigned& d) {
    z += 719468;
    const int era = (z >= 0 ? z : z - 146096) / 146097;
    const unsigned doe = static_cast<unsigned>(z - era * 146097);
    const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    y = static_cast<int>(yoe) + era * 400;
    const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const unsigned mp = (5 * doy + 2) / 153;
    d = doy - (153 * mp + 2) / 5 + 1;
    m = mp + (mp < 10 ? 3 : static_cast<unsigned>(-9));
    y += (m <= 2);
}

int DaysFromDayKey(uint32_t dayKey) {
    int y = static_cast<int>(dayKey / 10000u);
    unsigned m = (dayKey / 100u) % 100u;
    unsigned d = dayKey % 100u;
    if (y < 1601 || m < 1 || m > 12 || d < 1 || d > 31) return 0;
    return DaysFromCivil(y, m, d);
}

uint32_t DayKeyFromDays(int days) {
    int y; unsigned m, d;
    CivilFromDays(days, y, m, d);
    return static_cast<uint32_t>(y) * 10000u + m * 100u + d;
}

uint32_t TodayDayKey() {
    SYSTEMTIME utc{}, local{};
    GetSystemTime(&utc);
    SystemTimeToTzSpecificLocalTime(nullptr, &utc, &local);
    return static_cast<uint32_t>(local.wYear) * 10000u + local.wMonth * 100u + local.wDay;
}

std::wstring FormatDayLong(uint32_t dayKey) {
    int y; unsigned m, d;
    int days = DaysFromDayKey(dayKey);
    CivilFromDays(days, y, m, d);
    int wd = (days + 4) % 7;
    if (wd < 0) wd += 7;
    if (m < 1 || m > 12) return L"";
    return FormatW(L"%s, %u %s %d", kLongWeekdays[wd], d, kLongMonths[m], y);
}

std::wstring FormatDayCompact(uint32_t dayKey) {
    int y; unsigned m, d;
    int days = DaysFromDayKey(dayKey);
    CivilFromDays(days, y, m, d);
    int wd = (days + 4) % 7;
    if (wd < 0) wd += 7;
    if (m < 1 || m > 12) return L"";
    return FormatW(L"%s, %u %s %d", kShortWeekdays[wd], d, kShortMonths[m], y);
}

std::wstring FormatRangeShort(uint32_t firstDay, uint32_t lastDay) {
    int y1, y2; unsigned m1, d1, m2, d2;
    CivilFromDays(DaysFromDayKey(firstDay), y1, m1, d1);
    CivilFromDays(DaysFromDayKey(lastDay), y2, m2, d2);
    if (m1 < 1 || m1 > 12 || m2 < 1 || m2 > 12) return L"";
    if (firstDay == lastDay) return FormatW(L"%u %s %d", d1, kShortMonths[m1], y1);
    if (y1 == y2 && m1 == m2)
        return FormatW(L"%u \u2013 %u %s %d", d1, d2, kShortMonths[m2], y2);
    if (y1 == y2)
        return FormatW(L"%u %s \u2013 %u %s %d", d1, kShortMonths[m1], d2, kShortMonths[m2], y2);
    return FormatW(L"%u %s %d \u2013 %u %s %d", d1, kShortMonths[m1], y1, d2, kShortMonths[m2], y2);
}

std::wstring FormatFileTimeLocal(uint64_t filetime, bool withSeconds) {
    SYSTEMTIME local{};
    if (!ConvertFileTimeToLocal(filetime, local)) return L"--:--";
    if (withSeconds)
        return FormatW(L"%02u:%02u:%02u", local.wHour, local.wMinute, local.wSecond);
    return FormatW(L"%02u:%02u", local.wHour, local.wMinute);
}

std::wstring FormatBytes(uint64_t bytes) {
    if (bytes == 0) return L"0 MB";
    if (bytes >= 1024ULL * 1024ULL * 1024ULL) {
        return FormatW(L"%.2f GB", static_cast<double>(bytes) / (1024.0 * 1024.0 * 1024.0));
    }
    if (bytes >= 1024ULL * 1024ULL) {
        double mb = static_cast<double>(bytes) / (1024.0 * 1024.0);
        return mb >= 100.0 ? FormatW(L"%.1f MB", mb) : FormatW(L"%.2f MB", mb);
    }
    if (bytes >= 1024ULL) {
        return FormatW(L"%.1f KB", static_cast<double>(bytes) / 1024.0);
    }
    return FormatW(L"%llu B", static_cast<unsigned long long>(bytes));
}

std::wstring FormatCount(uint64_t value) {
    return FormatW(L"%llu", static_cast<unsigned long long>(value));
}

void LogMessage(const std::wstring& message) {
    static std::mutex logMutex;
    std::lock_guard<std::mutex> lock(logMutex);
    std::wstring dir = LogDirectory();
    if (!EnsureDirectory(dir)) return;
    std::wstring path = dir + L"\\collector.log";
    WIN32_FILE_ATTRIBUTE_DATA data{};
    if (GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data) &&
        data.nFileSizeHigh == 0 && data.nFileSizeLow > 1024 * 1024) {
        std::wstring old = dir + L"\\collector.old.log";
        MoveFileExW(path.c_str(), old.c_str(), MOVEFILE_REPLACE_EXISTING);
    }
    SYSTEMTIME utc{}, local{};
    GetSystemTime(&utc);
    SystemTimeToTzSpecificLocalTime(nullptr, &utc, &local);
    std::wstring line = FormatW(L"%04u-%02u-%02u %02u:%02u:%02u.%03u  %s\r\n",
                                local.wYear, local.wMonth, local.wDay, local.wHour, local.wMinute,
                                local.wSecond, local.wMilliseconds, message.c_str());
    HANDLE file = CreateFileW(path.c_str(), FILE_APPEND_DATA,
                              FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                              nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return;
    std::string utf8 = WideToUtf8(line);
    DWORD written = 0;
    WriteFile(file, utf8.data(), static_cast<DWORD>(utf8.size()), &written, nullptr);
    CloseHandle(file);
}

std::vector<std::string> SplitLines(const std::string& text) {
    std::vector<std::string> result;
    size_t start = 0;
    while (start <= text.size()) {
        size_t pos = text.find('\n', start);
        if (pos == std::string::npos) pos = text.size();
        std::string line = text.substr(start, pos - start);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        result.push_back(std::move(line));
        if (pos == text.size()) break;
        start = pos + 1;
    }
    return result;
}

}  // namespace bh
