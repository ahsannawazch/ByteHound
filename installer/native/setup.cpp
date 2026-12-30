// ByteHound native setup and uninstaller.
// A single signed-ready Win32 executable with the application and README
// embedded as resources. No script host or installer runtime is needed.

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif

#include <windows.h>
#include <commctrl.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <shlguid.h>
#include <shellapi.h>
#include <tlhelp32.h>
#include <objbase.h>
#include <oleauto.h>

#include <algorithm>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace {

constexpr wchar_t kName[] = L"ByteHound";
constexpr wchar_t kVersion[] = L"1.0.0";
constexpr wchar_t kPublisher[] = L"Ahsan Nawaz";
constexpr wchar_t kServiceName[] = L"ByteHoundSvc";
constexpr wchar_t kServiceDisplay[] = L"ByteHound Network Monitor";
constexpr wchar_t kServiceDescription[] =
    L"Measures internet traffic per application and records lightweight daily usage journals for ByteHound.";
constexpr wchar_t kRunValue[] = L"ByteHound";
constexpr wchar_t kMarkerName[] = L".bytehound-install";
constexpr wchar_t kUninstallKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\ByteHound";
constexpr wchar_t kRunKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr wchar_t kProjectUrl[] = L"https://github.com/ahsannawazch/ByteHound";
constexpr int kPayloadResource = 101;
constexpr int kReadmeResource = 102;
constexpr int kIconResource = 1;

enum class Mode { Install, Uninstall, FinishedInstall, FinishedUninstall };

HINSTANCE g_instance = nullptr;
HWND g_hwnd = nullptr;
HWND g_heading = nullptr;
HWND g_body = nullptr;
HWND g_check = nullptr;
HWND g_status = nullptr;
HWND g_progress = nullptr;
HWND g_primary = nullptr;
HWND g_cancel = nullptr;
HFONT g_font = nullptr;
HFONT g_fontBold = nullptr;
HFONT g_fontTitle = nullptr;
HFONT g_fontSubtitle = nullptr;
HICON g_icon = nullptr;
HBRUSH g_whiteBrush = nullptr;
Mode g_mode = Mode::Install;
bool g_busy = false;
bool g_quiet = false;
bool g_noLaunch = false;
bool g_uninstallRemoveData = false;
std::wstring g_uninstallDir;
std::wstring g_uninstallFrom;
bool g_removeDataResult = false;

constexpr int kIdCheck = 1001;
constexpr int kIdStatus = 1002;
constexpr int kIdProgress = 1003;

std::wstring FormatW(const wchar_t* fmt, ...) {
    wchar_t buffer[2048];
    va_list args;
    va_start(args, fmt);
    int n = _vsnwprintf(buffer, _countof(buffer) - 1, fmt, args);
    va_end(args);
    if (n < 0) n = _countof(buffer) - 1;
    buffer[n] = L'\0';
    return std::wstring(buffer);
}

std::wstring WinErrorText(DWORD code) {
    wchar_t* buffer = nullptr;
    DWORD n = FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM |
                                 FORMAT_MESSAGE_IGNORE_INSERTS,
                             nullptr, code, 0, reinterpret_cast<LPWSTR>(&buffer), 0, nullptr);
    std::wstring text = n && buffer ? std::wstring(buffer, n) : FormatW(L"Windows error %lu", code);
    if (buffer) LocalFree(buffer);
    while (!text.empty() && (text.back() == L'\r' || text.back() == L'\n' || text.back() == L' ')) text.pop_back();
    return text;
}

std::wstring Quote(const std::wstring& value) { return L"\"" + value + L"\""; }

std::wstring Environment(const wchar_t* name) {
    DWORD n = GetEnvironmentVariableW(name, nullptr, 0);
    if (n == 0) return L"";
    std::wstring value(n, L'\0');
    DWORD got = GetEnvironmentVariableW(name, value.data(), n);
    value.resize(got);
    return value;
}

std::wstring ProgramFilesDir() {
    std::wstring pf = Environment(L"ProgramW6432");
    if (pf.empty()) pf = Environment(L"ProgramFiles");
    if (pf.empty()) pf = L"C:\\Program Files";
    while (!pf.empty() && (pf.back() == L'\\' || pf.back() == L'/')) pf.pop_back();
    return pf;
}

std::wstring DefaultInstallDir() { return ProgramFilesDir() + L"\\ByteHound"; }

std::wstring ProgramDataRoot() {
    std::wstring pd = Environment(L"ProgramData");
    if (pd.empty()) pd = L"C:\\ProgramData";
    while (!pd.empty() && (pd.back() == L'\\' || pd.back() == L'/')) pd.pop_back();
    return pd + L"\\ByteHound";
}

std::wstring SelfPath() {
    std::vector<wchar_t> buffer(32768);
    DWORD n = GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
    return std::wstring(buffer.data(), n);
}

std::wstring ParentDir(const std::wstring& path) {
    size_t pos = path.find_last_of(L"\\/");
    return pos == std::wstring::npos ? L"" : path.substr(0, pos);
}

std::wstring FileName(const std::wstring& path) {
    size_t pos = path.find_last_of(L"\\/");
    return pos == std::wstring::npos ? path : path.substr(pos + 1);
}

void LogSetup(const std::wstring& message) {
    wchar_t temp[MAX_PATH + 1]{};
    DWORD n = GetTempPathW(MAX_PATH, temp);
    if (n == 0) return;
    std::wstring path = std::wstring(temp, n) + L"ByteHoundSetup.log";
    HANDLE file = CreateFileW(path.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                              OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return;
    SYSTEMTIME st{};
    GetLocalTime(&st);
    std::wstring line = FormatW(L"%04u-%02u-%02u %02u:%02u:%02u  %s\r\n", st.wYear, st.wMonth, st.wDay, st.wHour,
                                st.wMinute, st.wSecond, message.c_str());
    int bytes = WideCharToMultiByte(CP_UTF8, 0, line.data(), static_cast<int>(line.size()), nullptr, 0, nullptr,
                                    nullptr);
    if (bytes > 0) {
        std::string utf8(static_cast<size_t>(bytes), '\0');
        WideCharToMultiByte(CP_UTF8, 0, line.data(), static_cast<int>(line.size()), utf8.data(), bytes, nullptr,
                            nullptr);
        DWORD written = 0;
        WriteFile(file, utf8.data(), static_cast<DWORD>(utf8.size()), &written, nullptr);
    }
    CloseHandle(file);
}

bool GetResourceBytes(int id, const void*& data, DWORD& size) {
    HRSRC res = FindResourceW(g_instance, MAKEINTRESOURCEW(id), RT_RCDATA);
    if (!res) return false;
    HGLOBAL loaded = LoadResource(g_instance, res);
    if (!loaded) return false;
    data = LockResource(loaded);
    size = SizeofResource(g_instance, res);
    return data && size > 0;
}

bool WriteResourceToFile(int id, const std::wstring& path, const wchar_t* label, std::wstring& error) {
    const void* data = nullptr;
    DWORD size = 0;
    if (!GetResourceBytes(id, data, size)) {
        error = FormatW(L"The embedded %s resource is missing from setup.", label);
        return false;
    }
    HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        error = FormatW(L"Unable to write %s: %s", path.c_str(), WinErrorText(GetLastError()).c_str());
        return false;
    }
    const uint8_t* bytes = static_cast<const uint8_t*>(data);
    DWORD remaining = size;
    while (remaining > 0) {
        DWORD written = 0;
        DWORD chunk = std::min<DWORD>(remaining, 1u << 20);
        if (!WriteFile(file, bytes, chunk, &written, nullptr) || written == 0) {
            DWORD e = GetLastError();
            CloseHandle(file);
            DeleteFileW(path.c_str());
            error = FormatW(L"Unable to write %s: %s", path.c_str(), WinErrorText(e).c_str());
            return false;
        }
        bytes += written;
        remaining -= written;
    }
    FlushFileBuffers(file);
    CloseHandle(file);
    return true;
}

bool WriteTextFile(const std::wstring& path, const std::wstring& text, std::wstring& error) {
    HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        error = FormatW(L"Unable to write %s: %s", path.c_str(), WinErrorText(GetLastError()).c_str());
        return false;
    }
    int bytes = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
    std::string utf8(static_cast<size_t>(std::max(0, bytes)), '\0');
    if (bytes > 0) WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), utf8.data(), bytes, nullptr, nullptr);
    DWORD written = 0;
    BOOL ok = WriteFile(file, utf8.data(), static_cast<DWORD>(utf8.size()), &written, nullptr);
    CloseHandle(file);
    if (!ok) {
        error = FormatW(L"Unable to write %s.", path.c_str());
        return false;
    }
    return true;
}

bool ReplaceFileWithRetry(const std::wstring& source, const std::wstring& destination, std::wstring& error) {
    for (int attempt = 0; attempt < 40; ++attempt) {
        if (MoveFileExW(source.c_str(), destination.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) return true;
        if (attempt == 0) {
            // A previous ByteHound binary may still be releasing its image section.
        }
        Sleep(125);
    }
    error = FormatW(L"Unable to replace %s: %s", destination.c_str(), WinErrorText(GetLastError()).c_str());
    return false;
}

void ReportProgress(int percent, const wchar_t* status) {
    if (g_quiet || !g_hwnd) return;
    if (g_progress) SendMessageW(g_progress, PBM_SETPOS, static_cast<WPARAM>(percent), 0);
    if (g_status && status) SetWindowTextW(g_status, status);
    UpdateWindow(g_hwnd);
}

// ---------------------------------------------------------------------------
// Windows service helpers
// ---------------------------------------------------------------------------

bool StopCollectorService(std::wstring& error) {
    SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    if (!scm) {
        error = FormatW(L"Unable to open Service Control Manager: %s", WinErrorText(GetLastError()).c_str());
        return false;
    }
    SC_HANDLE service = OpenServiceW(scm, kServiceName, SERVICE_STOP | SERVICE_QUERY_STATUS);
    if (!service) {
        DWORD e = GetLastError();
        CloseServiceHandle(scm);
        if (e == ERROR_SERVICE_DOES_NOT_EXIST) return true;
        error = FormatW(L"Unable to open %s: %s", kServiceName, WinErrorText(e).c_str());
        return false;
    }
    bool ok = true;
    SERVICE_STATUS_PROCESS status{};
    DWORD needed = 0;
    if (QueryServiceStatusEx(service, SC_STATUS_PROCESS_INFO, reinterpret_cast<LPBYTE>(&status), sizeof(status), &needed)) {
        if (status.dwCurrentState != SERVICE_STOPPED) {
            if (status.dwCurrentState != SERVICE_STOP_PENDING) {
                SERVICE_STATUS ignored{};
                ControlService(service, SERVICE_CONTROL_STOP, &ignored);
            }
            ULONGLONG start = GetTickCount64();
            while (true) {
                Sleep(200);
                ZeroMemory(&status, sizeof(status));
                if (!QueryServiceStatusEx(service, SC_STATUS_PROCESS_INFO, reinterpret_cast<LPBYTE>(&status), sizeof(status), &needed)) break;
                if (status.dwCurrentState == SERVICE_STOPPED) break;
                if (GetTickCount64() - start > 25000) {
                    error = L"The ByteHound collector service did not stop within 25 seconds. Restart Windows and try again.";
                    ok = false;
                    break;
                }
            }
        }
    } else {
        error = FormatW(L"Unable to query %s: %s", kServiceName, WinErrorText(GetLastError()).c_str());
        ok = false;
    }
    CloseServiceHandle(service);
    CloseServiceHandle(scm);
    return ok;
}

bool StopUiProcesses(std::wstring& error) {
    for (int pass = 0; pass < 6; ++pass) {
        bool found = false;
        HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
        if (snapshot != INVALID_HANDLE_VALUE) {
            PROCESSENTRY32W entry{};
            entry.dwSize = sizeof(entry);
            if (Process32FirstW(snapshot, &entry)) {
                do {
                    if (_wcsicmp(entry.szExeFile, L"ByteHound.exe") != 0) continue;
                    if (entry.th32ProcessID == GetCurrentProcessId()) continue;
                    found = true;
                    HANDLE process = OpenProcess(PROCESS_TERMINATE | SYNCHRONIZE, FALSE, entry.th32ProcessID);
                    if (process) {
                        TerminateProcess(process, 0);
                        WaitForSingleObject(process, 1500);
                        CloseHandle(process);
                    }
                } while (Process32NextW(snapshot, &entry));
            }
            CloseHandle(snapshot);
        }
        if (!found) return true;
        Sleep(250);
    }
    error = L"ByteHound is still in use by a running window or tray icon. Close it and try again.";
    return false;
}

bool RegisterAndStartService(const std::wstring& exePath, std::wstring& error) {
    SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_ALL_ACCESS);
    if (!scm) {
        error = FormatW(L"Unable to open Service Control Manager: %s", WinErrorText(GetLastError()).c_str());
        return false;
    }
    const std::wstring binPath = Quote(exePath) + L" --service";
    SC_HANDLE service = OpenServiceW(scm, kServiceName, SERVICE_ALL_ACCESS);
    if (!service) {
        DWORD e = GetLastError();
        if (e != ERROR_SERVICE_DOES_NOT_EXIST) {
            CloseServiceHandle(scm);
            error = FormatW(L"Unable to open %s: %s", kServiceName, WinErrorText(e).c_str());
            return false;
        }
        service = CreateServiceW(scm, kServiceName, kServiceDisplay, SERVICE_ALL_ACCESS, SERVICE_WIN32_OWN_PROCESS,
                                 SERVICE_AUTO_START, SERVICE_ERROR_NORMAL, binPath.c_str(), nullptr, nullptr, nullptr,
                                 L"LocalSystem", nullptr);
        if (!service) {
            error = FormatW(L"Unable to create %s: %s", kServiceName, WinErrorText(GetLastError()).c_str());
            CloseServiceHandle(scm);
            return false;
        }
    } else {
        if (!ChangeServiceConfigW(service, SERVICE_WIN32_OWN_PROCESS, SERVICE_AUTO_START, SERVICE_ERROR_NORMAL,
                                  binPath.c_str(), nullptr, nullptr, nullptr, L"LocalSystem", nullptr, kServiceDisplay)) {
            error = FormatW(L"Unable to configure %s: %s", kServiceName, WinErrorText(GetLastError()).c_str());
            CloseServiceHandle(service);
            CloseServiceHandle(scm);
            return false;
        }
    }
    SERVICE_DESCRIPTIONW description{};
    description.lpDescription = const_cast<LPWSTR>(kServiceDescription);
    ChangeServiceConfig2W(service, SERVICE_CONFIG_DESCRIPTION, &description);
    SC_ACTION actions[3] = {{SC_ACTION_RESTART, 5000}, {SC_ACTION_RESTART, 10000}, {SC_ACTION_RESTART, 30000}};
    SERVICE_FAILURE_ACTIONSA failure{};
    failure.dwResetPeriod = 86400;
    failure.cActions = 3;
    failure.lpsaActions = actions;
    ChangeServiceConfig2W(service, SERVICE_CONFIG_FAILURE_ACTIONS, &failure);
    SERVICE_FAILURE_ACTIONS_FLAG flag{TRUE};
    ChangeServiceConfig2W(service, SERVICE_CONFIG_FAILURE_ACTIONS_FLAG, &flag);

    if (!StartServiceW(service, 0, nullptr)) {
        DWORD e = GetLastError();
        if (e != ERROR_SERVICE_ALREADY_RUNNING) {
            error = FormatW(L"Unable to start %s: %s. See %%ProgramData%%\\ByteHound\\logs\\collector.log.", kServiceName,
                            WinErrorText(e).c_str());
            CloseServiceHandle(service);
            CloseServiceHandle(scm);
            return false;
        }
    }
    bool running = false;
    DWORD lastState = 0;
    ULONGLONG start = GetTickCount64();
    while (GetTickCount64() - start < 20000) {
        Sleep(250);
        SERVICE_STATUS_PROCESS status{};
        DWORD needed = 0;
        if (QueryServiceStatusEx(service, SC_STATUS_PROCESS_INFO, reinterpret_cast<LPBYTE>(&status), sizeof(status), &needed)) {
            lastState = status.dwCurrentState;
            if (status.dwCurrentState == SERVICE_RUNNING) {
                running = true;
                break;
            }
            if (status.dwCurrentState == SERVICE_STOPPED) break;
        }
    }
    CloseServiceHandle(service);
    CloseServiceHandle(scm);
    if (!running) {
        error = FormatW(L"%s did not reach the Running state (last state %lu). See %%ProgramData%%\\ByteHound\\logs\\collector.log.",
                        kServiceName, lastState);
        return false;
    }
    return true;
}

bool DeleteServiceRegistration(std::wstring& error) {
    SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    if (!scm) {
        error = FormatW(L"Unable to open Service Control Manager: %s", WinErrorText(GetLastError()).c_str());
        return false;
    }
    SC_HANDLE service = OpenServiceW(scm, kServiceName, DELETE | SERVICE_QUERY_STATUS);
    if (!service) {
        DWORD e = GetLastError();
        CloseServiceHandle(scm);
        if (e == ERROR_SERVICE_DOES_NOT_EXIST) return true;
        error = FormatW(L"Unable to open %s for removal: %s", kServiceName, WinErrorText(e).c_str());
        return false;
    }
    BOOL ok = DeleteService(service);
    DWORD e = GetLastError();
    CloseServiceHandle(service);
    if (!ok && e != ERROR_SERVICE_MARKED_FOR_DELETE) {
        CloseServiceHandle(scm);
        error = FormatW(L"Unable to delete %s: %s", kServiceName, WinErrorText(e).c_str());
        return false;
    }
    for (int i = 0; i < 60; ++i) {
        SC_HANDLE check = OpenServiceW(scm, kServiceName, SERVICE_QUERY_STATUS);
        if (!check && GetLastError() == ERROR_SERVICE_DOES_NOT_EXIST) break;
        if (check) CloseServiceHandle(check);
        Sleep(250);
    }
    CloseServiceHandle(scm);
    return true;
}

// ---------------------------------------------------------------------------
// Per-user entries, shortcuts and Programs and Features registration
// ---------------------------------------------------------------------------

std::wstring StartMenuLinkPath() {
    wchar_t folder[MAX_PATH + 1]{};
    if (FAILED(SHGetFolderPathW(nullptr, CSIDL_PROGRAMS, nullptr, 0, folder))) return L"";
    return std::wstring(folder) + L"\\ByteHound.lnk";
}

bool CreateShortcut(const std::wstring& exePath, const std::wstring& installDir, std::wstring& error) {
    std::wstring linkPath = StartMenuLinkPath();
    if (linkPath.empty()) {
        error = L"Unable to locate the Start Menu Programs folder.";
        return false;
    }
    IShellLinkW* link = nullptr;
    HRESULT hr = CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_IShellLinkW,
                                  reinterpret_cast<void**>(&link));
    if (FAILED(hr) || !link) {
        error = L"Unable to create the Start Menu shortcut.";
        return false;
    }
    link->SetPath(exePath.c_str());
    link->SetWorkingDirectory(installDir.c_str());
    link->SetDescription(L"ByteHound internet usage monitor");
    link->SetIconLocation(exePath.c_str(), 0);
    IPersistFile* persist = nullptr;
    hr = link->QueryInterface(IID_IPersistFile, reinterpret_cast<void**>(&persist));
    if (SUCCEEDED(hr) && persist) {
        hr = persist->Save(linkPath.c_str(), TRUE);
        persist->Release();
    }
    link->Release();
    if (FAILED(hr)) {
        error = FormatW(L"Unable to save the Start Menu shortcut (%s).", WinErrorText(static_cast<DWORD>(hr)).c_str());
        return false;
    }
    return true;
}

bool SetRunEntry(const std::wstring& exePath, std::wstring& error) {
    HKEY key = nullptr;
    LSTATUS status = RegCreateKeyExW(HKEY_CURRENT_USER, kRunKey, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr);
    if (status != ERROR_SUCCESS) {
        error = FormatW(L"Unable to open the per-user startup registry key: %s", WinErrorText(status).c_str());
        return false;
    }
    std::wstring value = Quote(exePath) + L" --tray --startup";
    status = RegSetValueExW(key, kRunValue, 0, REG_SZ, reinterpret_cast<const BYTE*>(value.c_str()),
                            static_cast<DWORD>((value.size() + 1) * sizeof(wchar_t)));
    RegCloseKey(key);
    if (status != ERROR_SUCCESS) {
        error = FormatW(L"Unable to set the per-user startup entry: %s", WinErrorText(status).c_str());
        return false;
    }
    return true;
}

void RemovePerUserEntries() {
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kRunKey, 0, KEY_SET_VALUE, &key) == ERROR_SUCCESS) {
        RegDeleteValueW(key, kRunValue);
        RegCloseKey(key);
    }
    std::wstring link = StartMenuLinkPath();
    if (!link.empty()) DeleteFileW(link.c_str());
}

bool SetRegistryString(HKEY root, const wchar_t* subkey, const wchar_t* name, const std::wstring& value) {
    HKEY key = nullptr;
    if (RegCreateKeyExW(root, subkey, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr) != ERROR_SUCCESS) return false;
    LSTATUS status = RegSetValueExW(key, name, 0, REG_SZ, reinterpret_cast<const BYTE*>(value.c_str()),
                                    static_cast<DWORD>((value.size() + 1) * sizeof(wchar_t)));
    RegCloseKey(key);
    return status == ERROR_SUCCESS;
}

bool SetRegistryDword(HKEY root, const wchar_t* subkey, const wchar_t* name, DWORD value) {
    HKEY key = nullptr;
    if (RegCreateKeyExW(root, subkey, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr) != ERROR_SUCCESS) return false;
    LSTATUS status = RegSetValueExW(key, name, 0, REG_DWORD, reinterpret_cast<const BYTE*>(&value), sizeof(value));
    RegCloseKey(key);
    return status == ERROR_SUCCESS;
}

uint64_t FileSizeOf(const std::wstring& path) {
    WIN32_FILE_ATTRIBUTE_DATA data{};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data)) return 0;
    return (static_cast<uint64_t>(data.nFileSizeHigh) << 32) | data.nFileSizeLow;
}

bool RegisterProgramsAndFeatures(const std::wstring& installDir, std::wstring& error) {
    const std::wstring exe = installDir + L"\\ByteHound.exe";
    const std::wstring setup = installDir + L"\\ByteHoundSetup.exe";
    SYSTEMTIME now{};
    GetLocalTime(&now);
    const std::wstring date = FormatW(L"%04u%02u%02u", now.wYear, now.wMonth, now.wDay);
    uint64_t total = FileSizeOf(exe) + FileSizeOf(setup) + FileSizeOf(installDir + L"\\README.md") +
                     FileSizeOf(installDir + L"\\" + kMarkerName);
    DWORD estimatedKb = static_cast<DWORD>(std::max<uint64_t>(1, (total + 1023) / 1024));
    bool ok = true;
    ok = ok && SetRegistryString(HKEY_LOCAL_MACHINE, kUninstallKey, L"DisplayName", L"ByteHound");
    ok = ok && SetRegistryString(HKEY_LOCAL_MACHINE, kUninstallKey, L"DisplayVersion", kVersion);
    ok = ok && SetRegistryString(HKEY_LOCAL_MACHINE, kUninstallKey, L"Publisher", kPublisher);
    ok = ok && SetRegistryString(HKEY_LOCAL_MACHINE, kUninstallKey, L"DisplayIcon", exe + L",0");
    ok = ok && SetRegistryString(HKEY_LOCAL_MACHINE, kUninstallKey, L"InstallLocation", installDir + L"\\");
    ok = ok && SetRegistryString(HKEY_LOCAL_MACHINE, kUninstallKey, L"UninstallString", Quote(setup) + L" --uninstall");
    ok = ok && SetRegistryString(HKEY_LOCAL_MACHINE, kUninstallKey, L"QuietUninstallString",
                                 Quote(setup) + L" --uninstall --quiet");
    ok = ok && SetRegistryString(HKEY_LOCAL_MACHINE, kUninstallKey, L"InstallDate", date);
    ok = ok && SetRegistryString(HKEY_LOCAL_MACHINE, kUninstallKey, L"Comments",
                                 L"Lightweight internet usage tracker that exposes per-app and background data use.");
    ok = ok && SetRegistryString(HKEY_LOCAL_MACHINE, kUninstallKey, L"URLInfoAbout", kProjectUrl);
    ok = ok && SetRegistryString(HKEY_LOCAL_MACHINE, kUninstallKey, L"HelpLink", std::wstring(kProjectUrl) + L"/issues");
    ok = ok && SetRegistryDword(HKEY_LOCAL_MACHINE, kUninstallKey, L"EstimatedSize", estimatedKb);
    ok = ok && SetRegistryDword(HKEY_LOCAL_MACHINE, kUninstallKey, L"NoModify", 1);
    ok = ok && SetRegistryDword(HKEY_LOCAL_MACHINE, kUninstallKey, L"NoRepair", 1);
    if (!ok) {
        error = L"ByteHound was installed, but its Programs and Features entry could not be registered.";
        return false;
    }
    return true;
}

// Launch through the desktop shell so the tray starts with the user's normal token.
bool LaunchTray(const std::wstring& exePath, const std::wstring& installDir) {
    CLSID clsid{};
    IDispatch* dispatch = nullptr;
    if (SUCCEEDED(CLSIDFromProgID(L"Shell.Application", &clsid)) &&
        SUCCEEDED(CoCreateInstance(clsid, nullptr, CLSCTX_LOCAL_SERVER, IID_IDispatch,
                                   reinterpret_cast<void**>(&dispatch))) &&
        dispatch) {
        OLECHAR name[] = L"ShellExecute";
        DISPID dispid = 0;
        LPOLESTR namePointer = name;
        HRESULT hr = dispatch->GetIDsOfNames(IID_NULL, &namePointer, 1, LOCALE_USER_DEFAULT, &dispid);
        VARIANT args[5];
        for (VARIANT& v : args) VariantInit(&v);
        args[0].vt = VT_BSTR;
        args[0].bstrVal = SysAllocString(exePath.c_str());
        args[1].vt = VT_BSTR;
        args[1].bstrVal = SysAllocString(L"--tray --startup");
        args[2].vt = VT_BSTR;
        args[2].bstrVal = SysAllocString(installDir.c_str());
        args[3].vt = VT_BSTR;
        args[3].bstrVal = SysAllocString(L"open");
        args[4].vt = VT_I4;
        args[4].lVal = SW_SHOWNORMAL;
        DISPPARAMS params{args, nullptr, 5, 0};
        VARIANT result;
        VariantInit(&result);
        if (SUCCEEDED(hr)) hr = dispatch->Invoke(dispid, IID_NULL, LOCALE_USER_DEFAULT, DISPATCH_METHOD, &params, nullptr, nullptr, nullptr);
        for (VARIANT& v : args) VariantClear(&v);
        dispatch->Release();
        if (SUCCEEDED(hr)) return true;
    }
    HINSTANCE result = ShellExecuteW(nullptr, L"open", exePath.c_str(), L"--tray --startup", installDir.c_str(), SW_SHOWNORMAL);
    return reinterpret_cast<INT_PTR>(result) > 32;
}

bool IsValidInstallDir(const std::wstring& dir) {
    if (dir.empty()) return false;
    std::wstring trimmed = dir;
    while (trimmed.size() > 3 && (trimmed.back() == L'\\' || trimmed.back() == L'/')) trimmed.pop_back();
    if (_wcsicmp(FileName(trimmed).c_str(), L"ByteHound") != 0) return false;
    return trimmed.size() > 3 && trimmed[1] == L':';
}

// ---------------------------------------------------------------------------
// Install / uninstall engines
// ---------------------------------------------------------------------------

bool DoInstall(std::wstring& error) {
    const std::wstring installDir = DefaultInstallDir();
    const std::wstring exePath = installDir + L"\\ByteHound.exe";
    const std::wstring setupPath = installDir + L"\\ByteHoundSetup.exe";
    ReportProgress(6, L"Stopping any existing ByteHound service...");
    if (!StopCollectorService(error)) return false;
    ReportProgress(14, L"Closing running ByteHound windows...");
    if (!StopUiProcesses(error)) return false;
    ReportProgress(24, L"Installing program files...");
    if (!CreateDirectoryW(installDir.c_str(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS) {
        error = FormatW(L"Unable to create %s: %s", installDir.c_str(), WinErrorText(GetLastError()).c_str());
        return false;
    }
    if (!WriteTextFile(installDir + L"\\" + kMarkerName,
                       L"ByteHound " + std::wstring(kVersion) + L"\r\nInstalled by ByteHound Setup\r\n", error)) return false;
    const std::wstring stagedExe = installDir + L"\\ByteHound.exe.setup.tmp";
    if (!WriteResourceToFile(kPayloadResource, stagedExe, L"ByteHound application", error)) return false;
    if (!ReplaceFileWithRetry(stagedExe, exePath, error)) {
        DeleteFileW(stagedExe.c_str());
        return false;
    }
    if (!WriteResourceToFile(kReadmeResource, installDir + L"\\README.md", L"README", error)) return false;
    const std::wstring self = SelfPath();
    if (_wcsicmp(self.c_str(), setupPath.c_str()) != 0) {
        const std::wstring stagedSetup = installDir + L"\\ByteHoundSetup.exe.setup.tmp";
        if (!CopyFileW(self.c_str(), stagedSetup.c_str(), FALSE)) {
            error = FormatW(L"Unable to copy the setup program: %s", WinErrorText(GetLastError()).c_str());
            return false;
        }
        if (!ReplaceFileWithRetry(stagedSetup, setupPath, error)) {
            DeleteFileW(stagedSetup.c_str());
            return false;
        }
    }
    ReportProgress(46, L"Registering the background collector...");
    if (!RegisterAndStartService(exePath, error)) return false;
    ReportProgress(74, L"Adding Start Menu and startup entries...");
    if (!SetRunEntry(exePath, error)) return false;
    if (!CreateShortcut(exePath, installDir, error)) return false;
    ReportProgress(88, L"Registering ByteHound in Programs and Features...");
    if (!RegisterProgramsAndFeatures(installDir, error)) return false;
    ReportProgress(95, L"Finishing installation...");
    if (!g_quiet && !g_noLaunch) LaunchTray(exePath, installDir);
    LogSetup(L"Install completed: " + installDir);
    ReportProgress(100, L"Installation complete.");
    return true;
}

bool DeleteTree(const std::wstring& dir) {
    WIN32_FIND_DATAW data{};
    std::wstring pattern = dir + L"\\*";
    HANDLE find = FindFirstFileW(pattern.c_str(), &data);
    if (find == INVALID_HANDLE_VALUE) {
        DWORD e = GetLastError();
        return e == ERROR_FILE_NOT_FOUND || e == ERROR_PATH_NOT_FOUND;
    }
    bool ok = true;
    do {
        if (wcscmp(data.cFileName, L".") == 0 || wcscmp(data.cFileName, L"..") == 0) continue;
        std::wstring child = dir + L"\\" + data.cFileName;
        if (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            if (data.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) {
                if (!RemoveDirectoryW(child.c_str())) ok = false;
            } else if (!DeleteTree(child)) {
                ok = false;
            }
        } else {
            SetFileAttributesW(child.c_str(), FILE_ATTRIBUTE_NORMAL);
            if (!DeleteFileW(child.c_str()) && GetLastError() != ERROR_FILE_NOT_FOUND) ok = false;
        }
    } while (FindNextFileW(find, &data));
    FindClose(find);
    if (!RemoveDirectoryW(dir.c_str()) && GetLastError() != ERROR_FILE_NOT_FOUND) ok = false;
    return ok;
}

bool DoUninstall(const std::wstring& installDir, const std::wstring& originalSetup, bool removeData, std::wstring& error) {
    if (!IsValidInstallDir(installDir)) {
        error = L"Refusing to uninstall from an unrecognized folder.";
        return false;
    }
    std::wstring dir = installDir;
    while (dir.size() > 3 && (dir.back() == L'\\' || dir.back() == L'/')) dir.pop_back();
    const std::wstring marker = dir + L"\\" + kMarkerName;
    if (GetFileAttributesW(marker.c_str()) == INVALID_FILE_ATTRIBUTES) {
        error = L"The ByteHound installer marker was not found in the install folder. Refusing to remove files.";
        return false;
    }
    ReportProgress(8, L"Stopping the ByteHound collector service...");
    if (!StopCollectorService(error)) return false;
    ReportProgress(22, L"Closing ByteHound tray and windows...");
    if (!StopUiProcesses(error)) return false;
    ReportProgress(36, L"Removing startup entries and shortcuts...");
    RemovePerUserEntries();
    ReportProgress(48, L"Removing the service registration...");
    if (!DeleteServiceRegistration(error)) return false;
    ReportProgress(64, L"Removing ByteHound from Programs and Features...");
    RegDeleteTreeW(HKEY_LOCAL_MACHINE, kUninstallKey);
    ReportProgress(78, L"Removing program files...");
    const wchar_t* known[] = {L"ByteHound.exe", L"ByteHoundSetup.exe", L"README.md", L".bytehound-install",
                              L"ByteHound.exe.setup.tmp", L"ByteHoundSetup.exe.setup.tmp"};
    for (const wchar_t* file : known) DeleteFileW((dir + L"\\" + file).c_str());
    // Any interrupted staging files created by the installer are also ours.
    WIN32_FIND_DATAW found{};
    HANDLE search = FindFirstFileW((dir + L"\\ByteHound*setup.tmp").c_str(), &found);
    if (search != INVALID_HANDLE_VALUE) {
        do { DeleteFileW((dir + L"\\" + found.cFileName).c_str()); } while (FindNextFileW(search, &found));
        FindClose(search);
    }
    if (!RemoveDirectoryW(dir.c_str())) {
        error = FormatW(L"Program files were removed, but %s still contains other files. Review and remove it manually.",
                        dir.c_str());
        return false;
    }
    if (removeData) {
        ReportProgress(90, L"Removing usage history and logs...");
        const std::wstring dataRoot = ProgramDataRoot();
        if (GetFileAttributesW(dataRoot.c_str()) != INVALID_FILE_ATTRIBUTES && !DeleteTree(dataRoot)) {
            error = FormatW(L"ByteHound was uninstalled, but some files under %s could not be removed.", dataRoot.c_str());
            return false;
        }
    }
    LogSetup(L"Uninstall completed: " + dir + (removeData ? L" (history removed)" : L" (history kept)"));
    ReportProgress(100, L"Uninstall complete.");
    return true;
}

// ---------------------------------------------------------------------------
// Uninstall bootstrap: copy setup to TEMP, run from there, then delete self.
// ---------------------------------------------------------------------------

void ScheduleDeleteSelf() {
    const std::wstring self = SelfPath();
    const std::wstring leaf = FileName(self);
    if (leaf.rfind(L"ByteHoundUninstall-", 0) != 0) return;
    MoveFileExW(self.c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT);
    std::wstring cmdExe = Environment(L"ComSpec");
    if (cmdExe.empty()) cmdExe = L"C:\\Windows\\System32\\cmd.exe";
    std::wstring command = L"\"" + cmdExe + L"\" /d /s /c \"ping 127.0.0.1 -n 3 >nul & del /f /q \"" + self + L"\"\"";
    std::vector<wchar_t> mutableCommand(command.begin(), command.end());
    mutableCommand.push_back(L'\0');
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    if (CreateProcessW(cmdExe.c_str(), mutableCommand.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
}

bool SpawnUninstallWorker(bool quiet, bool removeData, std::wstring& error) {
    const std::wstring original = SelfPath();
    wchar_t temp[MAX_PATH + 1]{};
    if (GetTempPathW(MAX_PATH, temp) == 0) {
        error = L"Unable to locate the temporary folder.";
        return false;
    }
    const std::wstring worker = std::wstring(temp) + L"ByteHoundUninstall-" + std::to_wstring(GetCurrentProcessId()) + L".exe";
    if (!CopyFileW(original.c_str(), worker.c_str(), FALSE)) {
        error = FormatW(L"Unable to start the uninstaller: %s", WinErrorText(GetLastError()).c_str());
        return false;
    }
    std::wstring command = Quote(worker) + L" --uninstall-worker --from " + Quote(original);
    if (quiet) command += L" --quiet";
    if (removeData) command += L" --remove-data";
    std::vector<wchar_t> mutableCommand(command.begin(), command.end());
    mutableCommand.push_back(L'\0');
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(worker.c_str(), mutableCommand.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
        error = FormatW(L"Unable to start the uninstaller: %s", WinErrorText(GetLastError()).c_str());
        DeleteFileW(worker.c_str());
        return false;
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
}

// ---------------------------------------------------------------------------
// Native setup window
// ---------------------------------------------------------------------------

HFONT MakeFont(int height, int weight) {
    return CreateFontW(-height, 0, 0, 0, weight, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                       CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
}

void SetMode(Mode mode) {
    g_mode = mode;
    const std::wstring installDir = DefaultInstallDir();
    ShowWindow(g_progress, SW_HIDE);
    EnableWindow(g_primary, TRUE);
    EnableWindow(g_cancel, TRUE);
    SetWindowTextW(g_status, L"");
    if (mode == Mode::Install) {
        SetWindowTextW(g_heading, L"Install ByteHound on this PC");
        std::wstring body =
            L"ByteHound watches internet usage per application and Windows service, then shows you exactly what is using your data.\r\n\r\n"
            L"  \u2022  Installs to " + installDir + L"\r\n"
            L"  \u2022  Starts the collector at boot and restarts it on failure\r\n"
            L"  \u2022  Adds the ByteHound tray icon to start at sign-in\r\n"
            L"  \u2022  Creates a Start Menu shortcut and a Control Panel uninstall entry\r\n\r\n"
            L"Your usage history stays private on this PC.";
        SetWindowTextW(g_body, body.c_str());
        SetWindowTextW(g_check, L"Launch ByteHound after installation");
        SendMessageW(g_check, BM_SETCHECK, g_noLaunch ? BST_UNCHECKED : BST_CHECKED, 0);
        ShowWindow(g_check, SW_SHOW);
        SetWindowTextW(g_primary, L"Install");
    } else if (mode == Mode::Uninstall) {
        SetWindowTextW(g_heading, L"Uninstall ByteHound");
        SetWindowTextW(g_body,
                       L"This removes ByteHound, its background collector, startup entry, Start Menu shortcut, and Control Panel listing.\r\n\r\n"
                       L"Your usage history and logs are kept by default. Select the option below only if you also want them permanently deleted.");
        SetWindowTextW(g_check, L"Also delete my usage history and logs");
        SendMessageW(g_check, BM_SETCHECK, g_uninstallRemoveData ? BST_CHECKED : BST_UNCHECKED, 0);
        ShowWindow(g_check, SW_SHOW);
        SetWindowTextW(g_primary, L"Uninstall");
    } else if (mode == Mode::FinishedInstall) {
        SetWindowTextW(g_heading, L"ByteHound is installed.");
        SetWindowTextW(g_body,
                       L"The collector is running in the background and starts automatically with Windows.\r\n\r\n"
                       L"Open ByteHound from the notification area or the Start Menu. You can uninstall it any time from Settings > Apps or Control Panel > Programs and Features.\r\n\r\n"
                       L"Click Finish to close setup.");
        ShowWindow(g_check, SW_HIDE);
        ShowWindow(g_status, SW_HIDE);
        ShowWindow(g_cancel, SW_HIDE);
        SetWindowTextW(g_primary, L"Finish");
    } else {
        SetWindowTextW(g_heading, L"ByteHound has been removed.");
        std::wstring body = L"The collector, program files, startup entries, and Control Panel listing have been removed.\r\n\r\n";
        if (g_removeDataResult) {
            body += L"Your usage history and logs were also deleted.\r\n\r\n";
        } else {
            body += L"Your usage history and logs were kept in " + ProgramDataRoot() + L".\r\n\r\n";
        }
        body += L"Click Finish to close setup.";
        SetWindowTextW(g_body, body.c_str());
        ShowWindow(g_check, SW_HIDE);
        ShowWindow(g_status, SW_HIDE);
        ShowWindow(g_cancel, SW_HIDE);
        SetWindowTextW(g_primary, L"Finish");
    }
    InvalidateRect(g_hwnd, nullptr, TRUE);
}

void ShowError(const std::wstring& error) {
    LogSetup(L"ERROR: " + error);
    if (!g_quiet) MessageBoxW(g_hwnd, error.c_str(), L"ByteHound Setup", MB_OK | MB_ICONERROR);
}

void OnPrimary() {
    if (g_busy) return;
    if (g_mode == Mode::FinishedInstall || g_mode == Mode::FinishedUninstall) {
        DestroyWindow(g_hwnd);
        return;
    }
    g_busy = true;
    EnableWindow(g_primary, FALSE);
    EnableWindow(g_cancel, FALSE);
    EnableWindow(g_check, FALSE);
    ShowWindow(g_status, SW_SHOW);
    ShowWindow(g_progress, SW_SHOW);
    SendMessageW(g_progress, PBM_SETPOS, 0, 0);
    std::wstring error;
    bool ok = false;
    if (g_mode == Mode::Install) {
        g_noLaunch = SendMessageW(g_check, BM_GETCHECK, 0, 0) != BST_CHECKED;
        ok = DoInstall(error);
        g_busy = false;
        if (ok) {
            SetMode(Mode::FinishedInstall);
            SetFocus(g_primary);
        } else {
            ShowError(error);
            g_busy = false;
            EnableWindow(g_primary, TRUE);
            EnableWindow(g_cancel, TRUE);
            EnableWindow(g_check, TRUE);
            ShowWindow(g_progress, SW_HIDE);
        }
    } else {
        g_uninstallRemoveData = SendMessageW(g_check, BM_GETCHECK, 0, 0) == BST_CHECKED;
        ok = DoUninstall(g_uninstallDir, g_uninstallFrom, g_uninstallRemoveData, error);
        g_busy = false;
        if (ok) {
            g_removeDataResult = g_uninstallRemoveData;
            SetMode(Mode::FinishedUninstall);
            SetFocus(g_primary);
        } else {
            ShowError(error);
            g_busy = false;
            EnableWindow(g_primary, TRUE);
            EnableWindow(g_cancel, TRUE);
            EnableWindow(g_check, TRUE);
            ShowWindow(g_progress, SW_HIDE);
        }
    }
}

HWND Child(HWND parent, const wchar_t* cls, const wchar_t* text, DWORD style, int x, int y, int w, int h, int id) {
    return CreateWindowExW(0, cls, text, WS_CHILD | WS_VISIBLE | style, x, y, w, h, parent,
                           reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), g_instance, nullptr);
}

LRESULT CALLBACK SetupWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_CREATE: {
            g_hwnd = hwnd;
            g_heading = Child(hwnd, L"STATIC", L"", SS_LEFT, 32, 128, 536, 30, 0);
            g_body = Child(hwnd, L"STATIC", L"", SS_LEFT, 32, 166, 536, 122, 0);
            g_check = Child(hwnd, L"BUTTON", L"", BS_AUTOCHECKBOX | WS_TABSTOP, 32, 298, 536, 24, kIdCheck);
            g_status = Child(hwnd, L"STATIC", L"", SS_LEFT, 32, 328, 536, 20, kIdStatus);
            g_progress = Child(hwnd, PROGRESS_CLASSW, L"", 0, 32, 352, 536, 12, kIdProgress);
            SendMessageW(g_progress, PBM_SETRANGE32, 0, 100);
            g_primary = Child(hwnd, L"BUTTON", L"Install", BS_DEFPUSHBUTTON | WS_TABSTOP, 424, 378, 144, 34, IDOK);
            g_cancel = Child(hwnd, L"BUTTON", L"Cancel", BS_PUSHBUTTON | WS_TABSTOP, 310, 378, 104, 34, IDCANCEL);
            SendMessageW(g_heading, WM_SETFONT, reinterpret_cast<WPARAM>(g_fontBold), FALSE);
            SendMessageW(g_body, WM_SETFONT, reinterpret_cast<WPARAM>(g_font), FALSE);
            for (HWND control : {g_check, g_status, g_primary, g_cancel})
                SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(g_font), FALSE);
            g_whiteBrush = static_cast<HBRUSH>(GetStockObject(WHITE_BRUSH));
            SetMode(g_mode);
            SetFocus(g_primary);
            return 0;
        }
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC dc = BeginPaint(hwnd, &ps);
            RECT header{0, 0, 600, 110};
            HBRUSH navy = CreateSolidBrush(RGB(11, 18, 32));
            FillRect(dc, &header, navy);
            DeleteObject(navy);
            RECT glint{0, 0, 210, 3};
            HBRUSH blue = CreateSolidBrush(RGB(91, 141, 239));
            FillRect(dc, &glint, blue);
            DeleteObject(blue);
            RECT accent{0, 108, 600, 110};
            HBRUSH accentBrush = CreateSolidBrush(RGB(32, 52, 82));
            FillRect(dc, &accent, accentBrush);
            DeleteObject(accentBrush);
            if (g_icon) DrawIconEx(dc, 26, 32, g_icon, 44, 44, 0, nullptr, DI_NORMAL);
            HGDIOBJ old = SelectObject(dc, g_fontTitle);
            SetBkMode(dc, TRANSPARENT);
            SetTextColor(dc, RGB(243, 246, 252));
            RECT titleRect{86, 25, 570, 63};
            DrawTextW(dc, L"ByteHound Setup", -1, &titleRect, DT_LEFT | DT_SINGLELINE | DT_VCENTER);
            SelectObject(dc, g_fontSubtitle);
            SetTextColor(dc, RGB(142, 160, 188));
            RECT subRect{88, 60, 570, 86};
            DrawTextW(dc, L"Hunt down every megabyte.", -1, &subRect, DT_LEFT | DT_SINGLELINE | DT_VCENTER);
            SelectObject(dc, old);
            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_CTLCOLORSTATIC: {
            HDC dc = reinterpret_cast<HDC>(wParam);
            SetBkMode(dc, TRANSPARENT);
            SetBkColor(dc, RGB(255, 255, 255));
            SetTextColor(dc, reinterpret_cast<HWND>(lParam) == g_status ? RGB(96, 112, 134) : RGB(24, 34, 52));
            return reinterpret_cast<LRESULT>(g_whiteBrush);
        }
        case WM_COMMAND:
            if (LOWORD(wParam) == IDOK) {
                OnPrimary();
                return 0;
            }
            if (LOWORD(wParam) == IDCANCEL) {
                if (!g_busy) DestroyWindow(hwnd);
                return 0;
            }
            break;
        case WM_CLOSE:
            if (!g_busy) DestroyWindow(hwnd);
            return 0;
        case WM_DESTROY:
            g_hwnd = nullptr;
            PostQuitMessage(0);
            return 0;
        default:
            break;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

int ShowSetupWindow(Mode mode) {
    INITCOMMONCONTROLSEX icc{sizeof(icc), ICC_PROGRESS_CLASS | ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&icc);
    HDC dc = GetDC(nullptr);
    const int dpi = dc ? GetDeviceCaps(dc, LOGPIXELSY) : 96;
    if (dc) ReleaseDC(nullptr, dc);
    auto px = [dpi](int points) { return -MulDiv(points, dpi, 72); };
    g_font = MakeFont(px(10), FW_NORMAL);
    g_fontBold = MakeFont(px(15), FW_SEMIBOLD);
    g_fontTitle = MakeFont(px(22), FW_SEMIBOLD);
    g_fontSubtitle = MakeFont(px(10), FW_NORMAL);
    g_icon = static_cast<HICON>(LoadImageW(g_instance, MAKEINTRESOURCEW(kIconResource), IMAGE_ICON, 44, 44, LR_DEFAULTCOLOR));
    HICON bigIcon = static_cast<HICON>(LoadImageW(g_instance, MAKEINTRESOURCEW(kIconResource), IMAGE_ICON,
                                                   GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), LR_DEFAULTCOLOR));
    HICON smallIcon = static_cast<HICON>(LoadImageW(g_instance, MAKEINTRESOURCEW(kIconResource), IMAGE_ICON,
                                                    GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_DEFAULTCOLOR));
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = SetupWndProc;
    wc.hInstance = g_instance;
    wc.hIcon = bigIcon;
    wc.hIconSm = smallIcon;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = static_cast<HBRUSH>(GetStockObject(WHITE_BRUSH));
    wc.lpszClassName = L"ByteHoundSetupWindow";
    if (!RegisterClassExW(&wc)) return 1;
    const DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_CLIPCHILDREN;
    RECT rect{0, 0, 600, 430};
    AdjustWindowRectEx(&rect, style, FALSE, 0);
    const int w = rect.right - rect.left, h = rect.bottom - rect.top;
    RECT work{0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN)};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    const int x = work.left + ((work.right - work.left) - w) / 2;
    const int y = work.top + ((work.bottom - work.top) - h) / 2;
    g_mode = mode;
    HWND hwnd = CreateWindowExW(WS_EX_CONTROLPARENT | WS_EX_APPWINDOW, wc.lpszClassName, L"ByteHound Setup", style, x, y, w, h,
                                nullptr, nullptr, g_instance, nullptr);
    if (!hwnd) return 1;
    ShowWindow(hwnd, SW_SHOW);
    UpdateWindow(hwnd);
    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (!IsDialogMessageW(hwnd, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    for (HFONT f : {g_font, g_fontBold, g_fontTitle, g_fontSubtitle}) if (f) DeleteObject(f);
    if (g_icon) DestroyIcon(g_icon);
    if (bigIcon) DestroyIcon(bigIcon);
    if (smallIcon) DestroyIcon(smallIcon);
    return 0;
}

}  // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int) {
    g_instance = instance;
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    bool uninstallRequest = false;
    bool uninstallWorker = false;
    bool removeData = false;
    bool quiet = false;
    bool noLaunch = false;
    std::wstring fromPath;
    if (argv) {
        for (int i = 1; i < argc; ++i) {
            const std::wstring arg = argv[i];
            if (arg == L"--uninstall") uninstallRequest = true;
            else if (arg == L"--uninstall-worker") uninstallWorker = true;
            else if (arg == L"--remove-data") removeData = true;
            else if (arg == L"--quiet" || arg == L"/S") quiet = true;
            else if (arg == L"--no-launch") noLaunch = true;
            else if (arg == L"--from" && i + 1 < argc) fromPath = argv[++i];
        }
        LocalFree(argv);
    }
    g_quiet = quiet;
    g_noLaunch = noLaunch;
    g_uninstallRemoveData = removeData;
    HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    int result = 0;
    if (uninstallRequest && !uninstallWorker) {
        std::wstring error;
        if (!SpawnUninstallWorker(quiet, removeData, error)) {
            LogSetup(L"ERROR: " + error);
            if (!quiet) MessageBoxW(nullptr, error.c_str(), L"ByteHound Setup", MB_OK | MB_ICONERROR);
            result = 1;
        }
    } else if (uninstallWorker) {
        g_uninstallFrom = fromPath;
        g_uninstallDir = ParentDir(fromPath);
        if (quiet) {
            std::wstring error;
            result = DoUninstall(g_uninstallDir, g_uninstallFrom, removeData, error) ? 0 : 1;
            if (result != 0) LogSetup(L"ERROR: " + error);
        } else {
            result = ShowSetupWindow(Mode::Uninstall);
        }
        ScheduleDeleteSelf();
    } else {
        if (quiet) {
            std::wstring error;
            result = DoInstall(error) ? 0 : 1;
            if (result != 0) LogSetup(L"ERROR: " + error);
        } else {
            result = ShowSetupWindow(Mode::Install);
        }
    }
    if (SUCCEEDED(com)) CoUninitialize();
    return result;
}
