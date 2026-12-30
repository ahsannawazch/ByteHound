#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>

#include <cstdint>
#include <string>
#include <vector>

namespace bh {

constexpr wchar_t kAppName[] = L"ByteHound";
constexpr wchar_t kAppVersion[] = L"1.0.0";
constexpr wchar_t kServiceName[] = L"ByteHoundSvc";
constexpr wchar_t kServiceDisplayName[] = L"ByteHound Network Monitor";
constexpr wchar_t kServiceDescription[] =
    L"Measures internet traffic per application and records lightweight daily usage journals for ByteHound.";
constexpr wchar_t kEtwSessionName[] = L"ByteHound Kernel Network Trace";
constexpr wchar_t kCollectorQuitEvent[] = L"Global\\ByteHound.StopCollector.v1";
constexpr wchar_t kRunValueName[] = L"ByteHound";

// A session ends after 15 minutes without a single counted internet byte.
constexpr uint64_t kSessionIdleFiletime = 15ULL * 60ULL * 10000000ULL;
constexpr DWORD kTickIntervalMs = 5000;
constexpr ULONGLONG kFlushIntervalMs = 10000;
constexpr uint64_t kFingerprintIntervalMs = 30000;

constexpr uint32_t kInvalidDay = 0;

std::wstring DataDirectory();
std::wstring LogDirectory();
std::wstring ModuleDirectory();
bool EnsureDirectory(const std::wstring& path);
std::wstring DayFilePath(const std::wstring& dataDir, uint32_t dayKey);

std::string WideToUtf8(const std::wstring& value);
std::wstring Utf8ToWide(const std::string& value);
std::wstring FormatW(const wchar_t* fmt, ...);

uint64_t NowFileTime();
int DaysFromCivil(int y, unsigned m, unsigned d);
void CivilFromDays(int z, int& y, unsigned& m, unsigned& d);
int DaysFromDayKey(uint32_t dayKey);
uint32_t DayKeyFromDays(int days);
uint32_t TodayDayKey();
std::wstring FormatDayLong(uint32_t dayKey);
std::wstring FormatDayCompact(uint32_t dayKey);
std::wstring FormatRangeShort(uint32_t firstDay, uint32_t lastDay);
std::wstring FormatFileTimeLocal(uint64_t filetime, bool withSeconds = false);
std::wstring FormatBytes(uint64_t bytes);
std::wstring FormatCount(uint64_t value);

void LogMessage(const std::wstring& message);
std::vector<std::string> SplitLines(const std::string& text);

}  // namespace bh
