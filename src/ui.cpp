#include "ui.h"

#include "store.h"

#include <d2d1.h>
#include <dwrite.h>
#include <shellapi.h>
#include <winsvc.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <map>
#include <string>
#include <utility>
#include <vector>

// ByteHound dashboard: a self-contained, native Win32 + Direct2D + DirectWrite
// tray application. No third-party UI framework, no web runtime, no writes to
// the collector's data directory.

namespace bh {
namespace {

// ---------------------------------------------------------------------------
// Constants & palette
// ---------------------------------------------------------------------------

constexpr wchar_t kWindowClass[] = L"ByteHoundDashboardWindow";
constexpr wchar_t kMutexName[] = L"Local\\ByteHound.Ui.SingleInstance.v1";
constexpr UINT kMsgActivate = WM_APP + 0x41;
constexpr UINT kMsgTray = WM_APP + 0x42;
constexpr UINT kMsgInitTray = WM_APP + 0x43;
constexpr UINT_PTR kRefreshTimer = 1;
constexpr UINT kTrayId = 1;
constexpr UINT kCmdOpen = 0xE100;
constexpr UINT kCmdOpenData = 0xE101;
constexpr UINT kCmdExit = 0xE102;
constexpr UINT kCmdCloseTray = 0xE103;
constexpr UINT kCmdRange7 = 0xE110;
constexpr UINT kCmdRange14 = 0xE111;
constexpr UINT kCmdRange30 = 0xE112;
constexpr UINT kCmdToday = 0xE113;
constexpr UINT kCmdRefresh = 0xE114;
constexpr UINT kCmdAbout = 0xE115;
constexpr UINT kRefreshIntervalMs = 800;
constexpr ULONGLONG kServiceQueryIntervalMs = 3500;

constexpr uint32_t kPalette[] = {
    0x5B8DEF,  // blue
    0xFFB020,  // amber
    0x2DD4BF,  // teal
    0xFB7185,  // rose
    0xA78BFA,  // violet
    0xA3E635,  // lime
    0x38BDF8,  // sky
    0xFF8A4C,  // orange
    0x34D399,  // emerald
    0xF472B6,  // pink
    0xFFD166,  // gold
    0xE879F9,  // fuchsia
};
constexpr int kPaletteCount = static_cast<int>(sizeof(kPalette) / sizeof(kPalette[0]));

// Core colours are also used by the drawing helpers below.
constexpr uint32_t kColText = 0xF3F6FC;
constexpr uint32_t kColMuted = 0x8EA0BC;
constexpr uint32_t kColDim = 0x7085A4;
constexpr uint32_t kColAccent = 0x5B8DEF;
constexpr uint32_t kColTeal = 0x2DD4BF;
constexpr uint32_t kColAmber = 0xFFB020;
constexpr uint32_t kColViolet = 0xA78BFA;

// Logical design metrics in DIPs.
constexpr float kDefaultClientW = 1080.0f;
constexpr float kDefaultClientH = 680.0f;
constexpr float kMinClientW = 920.0f;
constexpr float kMinClientH = 620.0f;
constexpr float kSessionHeaderH = 54.0f;
constexpr float kAppRowH = 44.0f;
constexpr float kRowGap = 6.0f;
constexpr float kSelectedAppsOffset = 24.0f;
constexpr float kSelectedBottomPad = 6.0f;

// ---------------------------------------------------------------------------
// Small Win32 / COM / geometry helpers
// ---------------------------------------------------------------------------

template <typename T>
class ComPtr {
public:
    ComPtr() = default;
    ~ComPtr() { Reset(); }
    ComPtr(const ComPtr&) = delete;
    ComPtr& operator=(const ComPtr&) = delete;
    ComPtr(ComPtr&& other) noexcept : ptr_(other.ptr_) { other.ptr_ = nullptr; }
    ComPtr& operator=(ComPtr&& other) noexcept {
        if (this != &other) {
            Reset();
            ptr_ = other.ptr_;
            other.ptr_ = nullptr;
        }
        return *this;
    }

    T* Get() const { return ptr_; }
    T** Put() {
        Reset();
        return &ptr_;
    }
    T* operator->() const { return ptr_; }
    explicit operator bool() const { return ptr_ != nullptr; }
    void Reset() {
        if (ptr_) {
            ptr_->Release();
            ptr_ = nullptr;
        }
    }

private:
    T* ptr_ = nullptr;
};

struct RectF {
    float l = 0.0f;
    float t = 0.0f;
    float r = 0.0f;
    float b = 0.0f;
    float w() const { return r - l; }
    float h() const { return b - t; }
};

inline RectF MakeRect(float x, float y, float w, float h) {
    return RectF{x, y, x + w, y + h};
}

inline RectF Inset(const RectF& r, float d) {
    return RectF{r.l + d, r.t + d, r.r - d, r.b - d};
}

inline bool Contains(const RectF& r, float x, float y) {
    return x >= r.l && x <= r.r && y >= r.t && y <= r.b;
}

inline D2D1_RECT_F ToD2D(const RectF& r) {
    return D2D1::RectF(r.l, r.t, r.r, r.b);
}

inline float ClampF(float v, float lo, float hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}

inline D2D1_COLOR_F Col(uint32_t rgb, float alpha = 1.0f) {
    return D2D1::ColorF(static_cast<float>((rgb >> 16) & 0xff) / 255.0f,
                        static_cast<float>((rgb >> 8) & 0xff) / 255.0f,
                        static_cast<float>(rgb & 0xff) / 255.0f, alpha);
}

inline D2D1_COLOR_F WithAlpha(uint32_t rgb, float alpha) {
    return Col(rgb, alpha);
}

inline uint32_t SessionColorAt(int index) {
    if (index < 0) index = 0;
    return kPalette[index % kPaletteCount];
}

template <typename Fn>
Fn User32Proc(const char* name) {
    static HMODULE user32 = GetModuleHandleW(L"user32.dll");
    if (!user32) return nullptr;
    return reinterpret_cast<Fn>(reinterpret_cast<void*>(GetProcAddress(user32, name)));
}

using GetDpiForWindowFn = UINT(WINAPI*)(HWND);
using GetDpiForSystemFn = UINT(WINAPI*)();
using AdjustWindowRectExForDpiFn = BOOL(WINAPI*)(LPRECT, DWORD, BOOL, DWORD, UINT);
using SetProcessDpiAwarenessContextFn = BOOL(WINAPI*)(HANDLE);

UINT WindowDpi(HWND hwnd, UINT fallback) {
    if (hwnd) {
        auto fn = User32Proc<GetDpiForWindowFn>("GetDpiForWindow");
        if (fn) {
            UINT dpi = fn(hwnd);
            if (dpi >= 72 && dpi <= 960) return dpi;
        }
    }
    return fallback ? fallback : 96;
}

UINT SystemDpi() {
    auto fn = User32Proc<GetDpiForSystemFn>("GetDpiForSystem");
    if (fn) {
        UINT dpi = fn();
        if (dpi >= 72 && dpi <= 960) return dpi;
    }
    HDC dc = GetDC(nullptr);
    UINT dpi = dc ? static_cast<UINT>(GetDeviceCaps(dc, LOGPIXELSX)) : 96;
    if (dc) ReleaseDC(nullptr, dc);
    return (dpi >= 72 && dpi <= 960) ? dpi : 96;
}

void EnableBestDpiAwareness() {
    auto fn = User32Proc<SetProcessDpiAwarenessContextFn>("SetProcessDpiAwarenessContext");
    if (fn) {
        // DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2 == (HANDLE)-4.
        if (fn(reinterpret_cast<HANDLE>(static_cast<intptr_t>(-4)))) return;
        if (fn(reinterpret_cast<HANDLE>(static_cast<intptr_t>(-3)))) return;
    }
    SetProcessDPIAware();
}

void AdjustWindowForDpi(RECT& rect, DWORD style, DWORD exStyle, UINT dpi, BOOL hasMenu) {
    auto fn = User32Proc<AdjustWindowRectExForDpiFn>("AdjustWindowRectExForDpi");
    if (fn) {
        fn(&rect, style, hasMenu, exStyle, dpi);
    } else {
        AdjustWindowRectEx(&rect, style, hasMenu, exStyle);
    }
}

void ApplyDarkTitleBar(HWND hwnd) {
    HMODULE dwm = LoadLibraryW(L"dwmapi.dll");
    if (!dwm) return;
    using DwmSetWindowAttributeFn = HRESULT(WINAPI*)(HWND, DWORD, LPCVOID, DWORD);
    auto fn = reinterpret_cast<DwmSetWindowAttributeFn>(
        reinterpret_cast<void*>(GetProcAddress(dwm, "DwmSetWindowAttribute")));
    if (fn) {
        BOOL dark = TRUE;
        // 20 = DWMWA_USE_IMMERSIVE_DARK_MODE (Win10 2004+), 19 = pre-2004.
        if (FAILED(fn(hwnd, 20, &dark, sizeof(dark)))) fn(hwnd, 19, &dark, sizeof(dark));
    }
    FreeLibrary(dwm);
}

// ---------------------------------------------------------------------------
// Read-only data snapshots
// ---------------------------------------------------------------------------

struct AppUi {
    uint16_t appId = 0;
    std::wstring name;
    uint64_t up = 0;
    uint64_t down = 0;
    uint64_t total = 0;
};

struct SessionUi {
    uint32_t id = 0;
    uint64_t up = 0;
    uint64_t down = 0;
    uint64_t total = 0;
    uint64_t startFt = 0;
    uint64_t lastFt = 0;
    std::wstring timeRange;
    int colorIndex = 0;
    std::vector<AppUi> apps;
};

struct DayUi {
    uint32_t dayKey = 0;
    bool exists = false;
    uint64_t up = 0;
    uint64_t down = 0;
    uint64_t total = 0;
    uint64_t count = 0;
    uint32_t largestId = 0;
    std::wstring topApp;
    std::vector<SessionUi> sessions;
};

DayUi BuildDayUi(const LoadedDay& raw) {
    DayUi day;
    day.dayKey = raw.dayKey;
    day.exists = raw.exists;
    day.up = raw.up();
    day.down = raw.down();
    day.total = raw.total();
    day.count = raw.sessionCount();

    std::map<std::wstring, uint64_t> appTotals;
    uint64_t largestTotal = 0;
    int previousColor = -1;
    for (const auto& entry : raw.sessions) {
        const LoadedSession& rawSession = entry.second;
        if (rawSession.total() == 0) continue;  // ignore idle/empty sessions

        SessionUi session;
        session.id = rawSession.id ? rawSession.id : entry.first;
        session.up = rawSession.up();
        session.down = rawSession.down();
        session.total = rawSession.total();
        session.startFt = rawSession.startFt;
        session.lastFt = rawSession.lastFt;
        std::wstring start = FormatFileTimeLocal(rawSession.startFt, false);
        std::wstring finish = FormatFileTimeLocal(rawSession.lastFt, false);
        session.timeRange = (start == finish) ? start : (start + L" \u2013 " + finish);

        // Deterministic palette slot from the session id, with a tiny guard so
        // even unusual id gaps can never place the same colour on two
        // neighbouring segments.
        uint32_t zeroBased = session.id > 0 ? session.id - 1 : 0;
        int color = static_cast<int>(zeroBased % static_cast<uint32_t>(kPaletteCount));
        if (color == previousColor) color = (color + 1) % kPaletteCount;
        session.colorIndex = color;
        previousColor = color;

        for (const auto& usage : rawSession.usage) {
            AppUi app;
            app.appId = usage.first;
            auto nameIt = raw.appNames.find(usage.first);
            if (nameIt != raw.appNames.end() && !nameIt->second.empty()) {
                app.name = Utf8ToWide(nameIt->second);
            } else {
                app.name = FormatW(L"Unknown app (%u)", static_cast<unsigned>(usage.first));
            }
            app.up = usage.second.up;
            app.down = usage.second.down;
            app.total = app.up + app.down;
            appTotals[app.name] += app.total;
            session.apps.push_back(std::move(app));
        }
        std::sort(session.apps.begin(), session.apps.end(), [](const AppUi& a, const AppUi& b) {
            if (a.total != b.total) return a.total > b.total;
            int cmp = _wcsicmp(a.name.c_str(), b.name.c_str());
            if (cmp != 0) return cmp < 0;
            return a.appId < b.appId;
        });

        if (session.total > largestTotal) {
            largestTotal = session.total;
            day.largestId = session.id;
        }
        day.sessions.push_back(std::move(session));
    }

    uint64_t bestTotal = 0;
    for (const auto& item : appTotals) {
        if (item.second > bestTotal) {
            bestTotal = item.second;
            day.topApp = item.first;
        }
    }
    return day;
}

// Rounded, display-friendly y-axis maximum: 1, 2, 2.5, 5 or 10 times a power
// of ten in the largest binary unit (KB/MB/GB/...) of the busiest day.
double NiceAxisMax(uint64_t rawMax) {
    if (rawMax == 0) return 4.0 * 1024.0 * 1024.0;
    double unit = 1.0;
    const double maxUnit = 1024.0 * 1024.0 * 1024.0 * 1024.0;
    while (rawMax >= unit * 1024.0 && unit < maxUnit) unit *= 1024.0;
    double value = static_cast<double>(rawMax) / unit;
    double magnitude = std::pow(10.0, std::floor(std::log10(std::max(value, 1.0))));
    double fraction = value / magnitude;
    double nice;
    if (fraction <= 1.0) nice = 1.0;
    else if (fraction <= 2.0) nice = 2.0;
    else if (fraction <= 2.5) nice = 2.5;
    else if (fraction <= 5.0) nice = 5.0;
    else nice = 10.0;
    return nice * magnitude * unit;
}

std::wstring TickBytes(double bytes) {
    if (bytes <= 0.0) return FormatBytes(0);
    std::wstring text = FormatBytes(static_cast<uint64_t>(std::llround(bytes)));
    // Axis ticks read cleaner without a forced ".0" (500 MB rather than 500.0 MB).
    const size_t trailingZero = text.find(L".0 ");
    if (trailingZero != std::wstring::npos) text.erase(trailingZero, 2);
    return text;
}

std::wstring ShortDayLabel(uint32_t dayKey, uint32_t today) {
    if (dayKey == today) return L"Today";
    int y;
    unsigned m, d;
    CivilFromDays(DaysFromDayKey(dayKey), y, m, d);
    static const wchar_t* const kMonths[] = {
        L"", L"Jan", L"Feb", L"Mar", L"Apr", L"May", L"Jun",
        L"Jul", L"Aug", L"Sep", L"Oct", L"Nov", L"Dec"};
    return FormatW(L"%u %s", d, kMonths[m >= 1 && m <= 12 ? m : 0]);
}

struct FileMark {
    bool exists = false;
    uint64_t size = 0;
    uint64_t writeTime = 0;
    bool operator==(const FileMark& o) const {
        return exists == o.exists && size == o.size && writeTime == o.writeTime;
    }
    bool operator!=(const FileMark& o) const { return !(*this == o); }
};

FileMark QueryFileMark(const std::wstring& path) {
    FileMark mark;
    WIN32_FILE_ATTRIBUTE_DATA data{};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data)) return mark;
    mark.exists = true;
    mark.size = (static_cast<uint64_t>(data.nFileSizeHigh) << 32) | data.nFileSizeLow;
    mark.writeTime = (static_cast<uint64_t>(data.ftLastWriteTime.dwHighDateTime) << 32) |
                     data.ftLastWriteTime.dwLowDateTime;
    return mark;
}

bool QueryCollectorRunning() {
    SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    if (!scm) return false;
    bool running = false;
    SC_HANDLE service = OpenServiceW(scm, kServiceName, SERVICE_QUERY_STATUS);
    if (service) {
        SERVICE_STATUS_PROCESS status{};
        DWORD needed = 0;
        if (QueryServiceStatusEx(service, SC_STATUS_PROCESS_INFO,
                                 reinterpret_cast<LPBYTE>(&status), sizeof(status), &needed)) {
            running = status.dwCurrentState == SERVICE_RUNNING;
        }
        CloseServiceHandle(service);
    }
    CloseServiceHandle(scm);
    return running;
}

bool HasArg(int argc, wchar_t** argv, const wchar_t* flag) {
    for (int i = 0; i < argc; ++i) {
        if (argv[i] && _wcsicmp(argv[i], flag) == 0) return true;
    }
    return false;
}

// ---------------------------------------------------------------------------
// Layout & interaction model
// ---------------------------------------------------------------------------

struct SegLayout {
    uint32_t sessionId = 0;
    float top = 0.0f;
    float bottom = 0.0f;
    int colorIndex = 0;
};

struct ColLayout {
    uint32_t dayKey = 0;
    RectF colRect;
    RectF barRect;
    float barRadius = 0.0f;
    bool hasBar = false;
    std::vector<SegLayout> segs;
};

struct RowLayout {
    uint32_t id = 0;
    float contentTop = 0.0f;
    float height = 0.0f;
    float headerH = kSessionHeaderH;
};

struct Layout {
    float W = 0.0f;
    float H = 0.0f;
    float outer = 28.0f;
    float padTop = 24.0f;
    float footerY = 0.0f;
    float mainBottom = 0.0f;
    RectF brand;
    RectF titleRect;
    RectF subtitleRect;
    RectF summary[4];
    RectF chartCard;
    RectF sessionsCard;
    RectF prevBtn;
    RectF nextBtn;
    RectF todayBtn;
    RectF rangeRect;
    RectF rangeTabs[3];
    int rangeDays = 14;
    bool showToday = false;
    bool nextEnabled = false;

    int selectedIndex = -1;
    float plotL = 0.0f;
    float plotR = 0.0f;
    float plotT = 0.0f;
    float plotB = 0.0f;
    float plotW = 0.0f;
    float plotH = 0.0f;
    float pitch = 0.0f;
    float barW = 0.0f;
    double axisMax = 1.0;
    float colTop = 0.0f;
    float colBottom = 0.0f;
    bool hasAnyData = false;
    uint64_t rangeTotal = 0;
    uint32_t activeDays = 0;
    uint32_t peakDayKey = 0;
    uint64_t peakTotal = 0;
    std::vector<ColLayout> cols;

    float listX = 0.0f;
    float listW = 0.0f;
    float listTop = 0.0f;
    float listBottom = 0.0f;
    float viewportH = 0.0f;
    float contentH = 0.0f;
    float maxScroll = 0.0f;
    float scroll = 0.0f;
    std::vector<RowLayout> rows;
    bool hasScrollbar = false;
    RectF scrollTrack;
    RectF scrollThumb;
};

enum class Target {
    None,
    Prev,
    Next,
    Today,
    RangeTab,
    Column,
    SessionHeader,
    Scrollbar,
};

struct Hit {
    Target target = Target::None;
    int column = -1;
    bool segment = false;
    uint32_t sessionId = 0;

    bool operator==(const Hit& o) const {
        return target == o.target && column == o.column && segment == o.segment &&
               sessionId == o.sessionId;
    }
    bool operator!=(const Hit& o) const { return !(*this == o); }
    bool IsClickable() const {
        return target == Target::Prev || target == Target::Next || target == Target::Today ||
               target == Target::RangeTab || target == Target::Column || target == Target::SessionHeader;
    }
};

struct Formats {
    ComPtr<IDWriteTextFormat> brand;
    ComPtr<IDWriteTextFormat> subtitle;
    ComPtr<IDWriteTextFormat> status;
    ComPtr<IDWriteTextFormat> cardLabel;
    ComPtr<IDWriteTextFormat> cardValue;
    ComPtr<IDWriteTextFormat> cardValueMd;
    ComPtr<IDWriteTextFormat> cardValueSm;
    ComPtr<IDWriteTextFormat> cardSub;
    ComPtr<IDWriteTextFormat> activityUnit;
    ComPtr<IDWriteTextFormat> sectionTitle;
    ComPtr<IDWriteTextFormat> rangeLabel;
    ComPtr<IDWriteTextFormat> chartMeta;
    ComPtr<IDWriteTextFormat> smallButton;
    ComPtr<IDWriteTextFormat> countPill;
    ComPtr<IDWriteTextFormat> axisLabel;
    ComPtr<IDWriteTextFormat> xLabel;
    ComPtr<IDWriteTextFormat> xLabelSelected;
    ComPtr<IDWriteTextFormat> sessTitle;
    ComPtr<IDWriteTextFormat> sessTime;
    ComPtr<IDWriteTextFormat> sessTotal;
    ComPtr<IDWriteTextFormat> appsLabel;
    ComPtr<IDWriteTextFormat> appName;
    ComPtr<IDWriteTextFormat> appMeta;
    ComPtr<IDWriteTextFormat> appTotal;
    ComPtr<IDWriteTextFormat> emptyTitle;
    ComPtr<IDWriteTextFormat> emptyHint;
    ComPtr<IDWriteTextFormat> footer;
    ComPtr<IDWriteTextFormat> tipDate;
    ComPtr<IDWriteTextFormat> tipLabel;
    ComPtr<IDWriteTextFormat> tipValue;
    ComPtr<IDWriteTextFormat> tipSession;
};

class UiApp {
public:
    int Execute(HINSTANCE instance, bool startHidden);
    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);

private:
    bool CreateMainWindow(HINSTANCE instance);
    void DestroyGraphicsAndData();
    void AddTrayIcon();
    void RemoveTrayIcon();
    void ShowTrayMenu();
    void DispatchCommand(UINT command);
    void OpenDataFolder();
    void CloseTrayKeepMonitoring();
    void QuitByteHound();
    void ShowAbout();
    void SyncMenuChecks();

    void ShowDashboard();
    void HideDashboard();
    void OnTimer();
    void RefreshData();
    void RefreshServiceState(bool force);
    void RecomputeHover();

    const DayUi* FindDay(uint32_t dayKey) const;
    uint32_t LargestSessionId(uint32_t dayKey) const;
    Layout BuildLayout() const;
    Hit HitTest(const Layout& layout, float x, float y) const;
    void EnsureSelectedVisible();
    void ChangePage(uint32_t newEndDayKey);
    void GoPrevPage();
    void GoNextPage();
    void GoToday();
    void SetRangeDays(int days);
    void SelectDayByKey(uint32_t dayKey);
    void SelectFromChart(const Hit& hit);
    void SelectSession(uint32_t sessionId);

    void OnMouseMove(float x, float y, bool inside);
    void OnMouseLeave();
    void OnLButtonDown(float x, float y);
    void OnLButtonUp();
    void OnMouseWheel(float x, float y, int delta);
    void OnKeyDown(UINT vk);
    bool OnSetCursor();
    float LogicalX(int px) const { return static_cast<float>(px) * 96.0f / static_cast<float>(dpi_); }
    float LogicalY(int py) const { return static_cast<float>(py) * 96.0f / static_cast<float>(dpi_); }
    void ClientPointPx(LPARAM lParam, int& px, int& py) const;

    // Rendering (all resources created lazily on first visible paint).
    bool EnsureGraphics();
    bool EnsureRenderTarget();
    void ReleaseRenderTarget();
    void ReleaseGraphics();
    HRESULT CreateFormat(ComPtr<IDWriteTextFormat>& out, float size, DWRITE_FONT_WEIGHT weight);
    bool Render();
    void DrawBackground(const Layout& L);
    void DrawHeader(const Layout& L);
    void DrawBrandMark(const RectF& r);
    void DrawSummaryCards(const Layout& L);
    void DrawSummaryIcon(int card, float cx, float cy, uint32_t accent);
    void DrawChartCard(const Layout& L);
    void DrawBars(const Layout& L);
    void DrawChartCallout(const Layout& L);
    void DrawSessionsCard(const Layout& L);
    void DrawFooter(const Layout& L);
    void DrawTooltip(const Layout& L);

    void FillRect(const RectF& r, const D2D1_COLOR_F& color);
    void FillRound(const RectF& r, float radius, const D2D1_COLOR_F& color);
    void StrokeRound(const RectF& r, float radius, const D2D1_COLOR_F& color, float width = 1.0f);
    void StrokeRoundInside(const RectF& r, float radius, const D2D1_COLOR_F& color, float width = 1.0f);
    void DrawLine(float x1, float y1, float x2, float y2, const D2D1_COLOR_F& color, float width = 1.0f);
    void DrawCircle(float cx, float cy, float radius, const D2D1_COLOR_F& color);
    void DrawRing(float cx, float cy, float radius, const D2D1_COLOR_F& color, float width = 1.0f);
    void DrawPolyline(const D2D1_POINT_2F* pts, int count, const D2D1_COLOR_F& color, float width);
    void FillRoundedPath(float l, float t, float r, float b, float radTop, float radBottom,
                         const D2D1_COLOR_F& color);
    bool FillBarSegment(float l, float t, float r, float b, float radTop, float radBottom,
                        const D2D1_COLOR_F& color);
    void DrawTextIn(const std::wstring& text, IDWriteTextFormat* fmt, const RectF& rect,
                    const D2D1_COLOR_F& color,
                    DWRITE_TEXT_ALIGNMENT align = DWRITE_TEXT_ALIGNMENT_LEADING);
    float MeasureText(IDWriteTextFormat* fmt, const std::wstring& text);
    void DrawChevron(float cx, float cy, bool pointLeft, const D2D1_COLOR_F& color, float size = 4.5f,
                     float width = 1.8f);
    void DrawSessionsEmpty(const Layout& L);

    HINSTANCE instance_ = nullptr;
    HWND hwnd_ = nullptr;
    HICON icon_ = nullptr;
    HICON iconSmall_ = nullptr;
    HMENU menu_ = nullptr;
    bool trayAdded_ = false;
    UINT taskbarCreatedMsg_ = 0;
    UINT dpi_ = 96;
    bool visible_ = false;
    bool selectionInitialized_ = false;
    uint32_t knownToday_ = 0;
    uint32_t pageEnd_ = 0;
    uint32_t selectedDay_ = 0;
    uint32_t selectedSessionId_ = 0;
    int rangeDays_ = 14;
    std::map<uint32_t, DayUi> days_;
    FileMark todayMark_;
    float scroll_ = 0.0f;
    bool serviceRunning_ = false;
    ULONGLONG lastServiceQuery_ = 0;

    Hit hover_;
    float mouseX_ = 0.0f;
    float mouseY_ = 0.0f;
    bool mouseInside_ = false;
    bool trackingMouse_ = false;
    bool draggingScrollbar_ = false;
    float dragStartY_ = 0.0f;
    float dragStartScroll_ = 0.0f;
    bool renderNeedsRetry_ = false;

    ComPtr<ID2D1Factory> d2d_;
    ComPtr<IDWriteFactory> dwrite_;
    ComPtr<ID2D1HwndRenderTarget> rt_;
    ComPtr<ID2D1SolidColorBrush> brush_;
    ComPtr<ID2D1StrokeStyle> roundStroke_;
    Formats fmt_;
    std::vector<ComPtr<IDWriteInlineObject>> trims_;
};

const DayUi* UiApp::FindDay(uint32_t dayKey) const {
    auto it = days_.find(dayKey);
    return it == days_.end() ? nullptr : &it->second;
}

uint32_t UiApp::LargestSessionId(uint32_t dayKey) const {
    const DayUi* day = FindDay(dayKey);
    return day ? day->largestId : 0;
}

Layout UiApp::BuildLayout() const {
    Layout L;
    RECT client{};
    if (hwnd_) GetClientRect(hwnd_, &client);
    const float pixelW = static_cast<float>(std::max<LONG>(1, client.right - client.left));
    const float pixelH = static_cast<float>(std::max<LONG>(1, client.bottom - client.top));
    const float scale = 96.0f / static_cast<float>(dpi_ ? dpi_ : 96);
    L.W = pixelW * scale;
    L.H = pixelH * scale;
    const int rangeDays = (rangeDays_ == 7 || rangeDays_ == 30) ? rangeDays_ : 14;
    L.rangeDays = rangeDays;
    L.outer = L.W < 980.0f ? 22.0f : 28.0f;
    L.padTop = L.H < 650.0f ? 20.0f : 24.0f;

    const uint32_t todayKey = knownToday_ ? knownToday_ : TodayDayKey();
    const float innerW = std::max(200.0f, L.W - 2.0f * L.outer);
    L.brand = MakeRect(L.outer, L.padTop + 4.0f, 38.0f, 38.0f);
    L.titleRect = MakeRect(L.outer + 50.0f, L.padTop - 3.0f, std::min(340.0f, innerW - 180.0f), 38.0f);
    L.subtitleRect = MakeRect(L.outer + 50.0f, L.padTop + 27.0f, std::min(460.0f, innerW - 180.0f), 20.0f);

    const float summaryTop = L.padTop + 46.0f + 16.0f;
    const float summaryH = 102.0f;
    const float cardGap = 12.0f;
    const float cardW = (innerW - 3.0f * cardGap) / 4.0f;
    for (int i = 0; i < 4; ++i) {
        L.summary[i] = MakeRect(L.outer + static_cast<float>(i) * (cardW + cardGap), summaryTop, cardW, summaryH);
    }
    const float mainTop = summaryTop + summaryH + 16.0f;
    const float bottomGap = L.H < 650.0f ? 10.0f : 12.0f;
    L.footerY = L.H - bottomGap - 16.0f;
    L.mainBottom = L.footerY - 8.0f;
    const float mainH = std::max(120.0f, L.mainBottom - mainTop);
    const float columnGap = L.W < 960.0f ? 14.0f : 16.0f;
    const float leftW = std::round((innerW - columnGap) * 0.625f);
    const float rightW = innerW - columnGap - leftW;
    L.chartCard = MakeRect(L.outer, mainTop, leftW, mainH);
    L.sessionsCard = MakeRect(L.outer + leftW + columnGap, mainTop, rightW, mainH);

    // Chart card header controls.
    const float chartTop = L.chartCard.t;
    L.nextBtn = MakeRect(L.chartCard.r - 20.0f - 30.0f, chartTop + 15.0f, 30.0f, 30.0f);
    L.prevBtn = MakeRect(L.nextBtn.l - 6.0f - 30.0f, chartTop + 15.0f, 30.0f, 30.0f);
    L.showToday = pageEnd_ != todayKey;
    L.nextEnabled = pageEnd_ < todayKey;
    if (L.showToday) L.todayBtn = MakeRect(L.prevBtn.l - 10.0f - 58.0f, chartTop + 16.0f, 58.0f, 28.0f);
    const float tabW = 32.0f;
    const float tabGap = 4.0f;
    const float tabsLeft = L.chartCard.r - 20.0f - (3.0f * tabW + 2.0f * tabGap);
    for (int i = 0; i < 3; ++i) {
        L.rangeTabs[i] = MakeRect(tabsLeft + static_cast<float>(i) * (tabW + tabGap), chartTop + 44.0f, tabW, 24.0f);
    }
    const float rangeRight = (L.showToday ? L.todayBtn.l : L.prevBtn.l) - 10.0f;
    L.rangeRect = MakeRect(rangeRight - 184.0f, chartTop + 17.0f, 184.0f, 26.0f);

    // Plot area.
    L.plotL = L.chartCard.l + 74.0f;
    L.plotR = L.chartCard.r - 16.0f;
    L.plotT = L.chartCard.t + 106.0f;
    L.plotB = L.chartCard.b - 54.0f;
    if (L.plotB - L.plotT < 80.0f) L.plotT = std::max(L.chartCard.t + 78.0f, L.plotB - 80.0f);
    L.plotW = std::max(40.0f, L.plotR - L.plotL);
    L.plotH = std::max(20.0f, L.plotB - L.plotT);
    L.pitch = L.plotW / static_cast<float>(rangeDays);
    const float maxBar = rangeDays <= 7 ? 44.0f : (rangeDays <= 14 ? 36.0f : 22.0f);
    L.barW = ClampF(L.pitch - (rangeDays >= 30 ? 4.0f : 5.0f), 6.0f, maxBar);
    if (L.barW > L.pitch - 2.0f) L.barW = std::max(4.0f, L.pitch - 2.0f);
    L.colTop = L.plotT - 7.0f;
    L.colBottom = L.plotB + 30.0f;

    const int endDays = DaysFromDayKey(pageEnd_ ? pageEnd_ : todayKey);
    const int startDays = endDays - (rangeDays - 1);
    uint64_t rawMax = 0;
    L.rangeTotal = 0;
    L.activeDays = 0;
    L.peakDayKey = 0;
    L.peakTotal = 0;
    for (int i = 0; i < rangeDays; ++i) {
        const uint32_t key = DayKeyFromDays(startDays + i);
        if (const DayUi* day = FindDay(key)) {
            rawMax = std::max(rawMax, day->total);
            if (day->total > 0) {
                L.rangeTotal += day->total;
                ++L.activeDays;
                if (day->total > L.peakTotal) {
                    L.peakTotal = day->total;
                    L.peakDayKey = key;
                }
            }
        }
    }
    L.hasAnyData = rawMax > 0;
    L.axisMax = NiceAxisMax(rawMax);
    L.cols.reserve(rangeDays);
    for (int i = 0; i < rangeDays; ++i) {
        ColLayout col;
        col.dayKey = DayKeyFromDays(startDays + i);
        const float colX = L.plotL + static_cast<float>(i) * L.pitch;
        const float center = colX + L.pitch * 0.5f;
        col.colRect = MakeRect(colX + 1.0f, L.colTop, L.pitch - 2.0f, L.colBottom - L.colTop);
        if (col.dayKey == selectedDay_) L.selectedIndex = i;
        const DayUi* day = FindDay(col.dayKey);
        if (day && day->total > 0) {
            double ratio = static_cast<double>(day->total) / L.axisMax;
            float barH = static_cast<float>(ratio * static_cast<double>(L.plotH));
            barH = ClampF(barH, 2.0f, L.plotH);
            const float barTop = L.plotB - barH;
            const float barLeft = center - L.barW * 0.5f;
            const float barRight = center + L.barW * 0.5f;
            col.hasBar = true;
            col.barRect = MakeRect(barLeft, barTop, barRight - barLeft, barH);
            col.barRadius = std::min(5.5f, std::min(L.barW * 0.5f, barH * 0.5f));
            double consumed = 0.0;
            const double total = static_cast<double>(day->total);
            col.segs.reserve(day->sessions.size());
            for (size_t j = 0; j < day->sessions.size(); ++j) {
                const SessionUi& session = day->sessions[j];
                const double before = consumed;
                consumed += total > 0.0 ? (static_cast<double>(session.total) / total) * static_cast<double>(barH)
                                        : 0.0;
                if (j + 1 == day->sessions.size()) consumed = static_cast<double>(barH);
                SegLayout seg;
                seg.sessionId = session.id;
                seg.colorIndex = session.colorIndex;
                seg.bottom = L.plotB - static_cast<float>(before);
                seg.top = L.plotB - static_cast<float>(consumed);
                col.segs.push_back(seg);
            }
        }
        L.cols.push_back(std::move(col));
    }

    // Right-hand session list.
    L.listX = L.sessionsCard.l + 12.0f;
    L.listW = std::max(40.0f, L.sessionsCard.w() - 24.0f);
    L.listTop = L.sessionsCard.t + 82.0f;
    L.listBottom = std::max(L.listTop + 20.0f, L.sessionsCard.b - 10.0f);
    L.viewportH = L.listBottom - L.listTop;
    const DayUi* selectedDay = FindDay(selectedDay_);
    if (selectedDay && !selectedDay->sessions.empty()) {
        float y = 0.0f;
        L.rows.reserve(selectedDay->sessions.size());
        for (const SessionUi& session : selectedDay->sessions) {
            const bool isSelected = session.id == selectedSessionId_;
            RowLayout row;
            row.id = session.id;
            row.contentTop = y;
            row.headerH = kSessionHeaderH;
            row.height = kSessionHeaderH;
            if (isSelected) {
                row.height += kSelectedAppsOffset + kAppRowH * static_cast<float>(session.apps.size()) +
                              kSelectedBottomPad;
            }
            y += row.height + kRowGap;
            L.rows.push_back(row);
        }
        L.contentH = std::max(0.0f, y - kRowGap);
    }
    L.maxScroll = std::max(0.0f, L.contentH - L.viewportH);
    L.scroll = ClampF(scroll_, 0.0f, L.maxScroll);
    if (L.maxScroll > 0.5f && L.contentH > 0.0f) {
        L.hasScrollbar = true;
        const float thumbW = 5.0f;
        const float trackX = L.sessionsCard.r - 10.0f;
        L.scrollTrack = MakeRect(trackX, L.listTop, thumbW, L.viewportH);
        float thumbH = (L.viewportH * L.viewportH) / L.contentH;
        thumbH = ClampF(thumbH, std::min(28.0f, L.viewportH), L.viewportH);
        const float thumbY = L.listTop + (L.maxScroll > 0.0f ? (L.scroll / L.maxScroll) * (L.viewportH - thumbH) : 0.0f);
        L.scrollThumb = MakeRect(trackX, thumbY, thumbW, thumbH);
    }
    return L;
}

Hit UiApp::HitTest(const Layout& L, float x, float y) const {
    Hit hit;
    if (!visible_ || L.W <= 0.0f || L.H <= 0.0f) return hit;

    if (Contains(L.prevBtn, x, y)) {
        hit.target = Target::Prev;
        return hit;
    }
    if (L.nextEnabled && Contains(L.nextBtn, x, y)) {
        hit.target = Target::Next;
        return hit;
    }
    if (L.showToday && Contains(L.todayBtn, x, y)) {
        hit.target = Target::Today;
        return hit;
    }
    for (int i = 0; i < 3; ++i) {
        if (Contains(L.rangeTabs[i], x, y)) {
            hit.target = Target::RangeTab;
            hit.column = i;
            return hit;
        }
    }

    if (L.hasScrollbar) {
        RectF grab = L.scrollThumb;
        grab.l -= 4.0f;
        grab.r += 4.0f;
        grab.t -= 2.0f;
        grab.b += 2.0f;
        if (Contains(grab, x, y)) {
            hit.target = Target::Scrollbar;
            return hit;
        }
    }

    // Chart columns (including their labels and translucent backdrop).
    for (size_t i = 0; i < L.cols.size(); ++i) {
        const ColLayout& col = L.cols[i];
        if (!Contains(col.colRect, x, y)) continue;
        hit.target = Target::Column;
        hit.column = static_cast<int>(i);
        hit.segment = false;
        hit.sessionId = 0;
        if (col.hasBar) {
            const RectF& bar = col.barRect;
            const float radius = col.barRadius;
            bool inside = x >= bar.l && x <= bar.r && y >= bar.t - 0.5f && y <= bar.b + 0.5f;
            if (inside && radius > 0.0f) {
                // Respect the rounded outer corners of the bar so clicks in the
                // transparent corner pixels fall through to "day only".
                const float cxL = bar.l + radius;
                const float cxR = bar.r - radius;
                const float cyT = bar.t + radius;
                const float cyB = bar.b - radius;
                if (x < cxL && y < cyT && (x - cxL) * (x - cxL) + (y - cyT) * (y - cyT) > radius * radius) inside = false;
                if (x > cxR && y < cyT && (x - cxR) * (x - cxR) + (y - cyT) * (y - cyT) > radius * radius) inside = false;
                if (x < cxL && y > cyB && (x - cxL) * (x - cxL) + (y - cyB) * (y - cyB) > radius * radius) inside = false;
                if (x > cxR && y > cyB && (x - cxR) * (x - cxR) + (y - cyB) * (y - cyB) > radius * radius) inside = false;
            }
            if (inside) {
                for (const SegLayout& seg : col.segs) {
                    if (y + 0.001f >= seg.top && y <= seg.bottom + 0.001f) {
                        hit.segment = true;
                        hit.sessionId = seg.sessionId;
                        break;
                    }
                }
            }
        }
        return hit;
    }

    // Session headers, clipped to the scroll viewport.
    if (x >= L.listX && x <= L.listX + L.listW && y >= L.listTop && y < L.listBottom) {
        for (const RowLayout& row : L.rows) {
            const float top = L.listTop + row.contentTop - L.scroll;
            if (y >= top && y < top + row.headerH) {
                hit.target = Target::SessionHeader;
                hit.sessionId = row.id;
                return hit;
            }
        }
    }
    return hit;
}

void UiApp::EnsureSelectedVisible() {
    Layout L = BuildLayout();
    if (selectedSessionId_ == 0) {
        scroll_ = 0.0f;
        return;
    }
    for (const RowLayout& row : L.rows) {
        if (row.id != selectedSessionId_) continue;
        const float vh = L.viewportH;
        float s = L.scroll;
        if (row.height >= vh - 2.0f) {
            s = row.contentTop - 2.0f;
        } else if (row.contentTop < s + 2.0f) {
            s = row.contentTop - 2.0f;
        } else if (row.contentTop + row.height > s + vh - 2.0f) {
            s = row.contentTop + row.height - vh + 2.0f;
        }
        scroll_ = ClampF(s, 0.0f, L.maxScroll);
        return;
    }
    scroll_ = L.scroll;
}

// ---------------------------------------------------------------------------
// Drawing helpers
// ---------------------------------------------------------------------------

void UiApp::FillRect(const RectF& r, const D2D1_COLOR_F& color) {
    if (!rt_ || !brush_) return;
    brush_->SetColor(color);
    rt_->FillRectangle(ToD2D(r), brush_.Get());
}

void UiApp::FillRound(const RectF& r, float radius, const D2D1_COLOR_F& color) {
    if (!rt_ || !brush_ || r.r <= r.l || r.b <= r.t) return;
    radius = std::max(0.0f, std::min(radius, std::min(r.w(), r.h()) * 0.5f));
    D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(ToD2D(r), radius, radius);
    brush_->SetColor(color);
    rt_->FillRoundedRectangle(rr, brush_.Get());
}

void UiApp::StrokeRound(const RectF& r, float radius, const D2D1_COLOR_F& color, float width) {
    if (!rt_ || !brush_ || r.r <= r.l || r.b <= r.t) return;
    radius = std::max(0.0f, std::min(radius, std::min(r.w(), r.h()) * 0.5f));
    D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(ToD2D(r), radius, radius);
    brush_->SetColor(color);
    rt_->DrawRoundedRectangle(rr, brush_.Get(), width, roundStroke_.Get());
}

void UiApp::StrokeRoundInside(const RectF& r, float radius, const D2D1_COLOR_F& color, float width) {
    const float half = width * 0.5f;
    RectF inner = Inset(r, half);
    if (inner.r <= inner.l || inner.b <= inner.t) return;
    D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(ToD2D(inner), std::max(0.0f, radius - half),
                                            std::max(0.0f, radius - half));
    if (!rt_ || !brush_) return;
    brush_->SetColor(color);
    rt_->DrawRoundedRectangle(rr, brush_.Get(), width, roundStroke_.Get());
}

void UiApp::DrawLine(float x1, float y1, float x2, float y2, const D2D1_COLOR_F& color, float width) {
    if (!rt_ || !brush_) return;
    brush_->SetColor(color);
    rt_->DrawLine(D2D1::Point2F(x1, y1), D2D1::Point2F(x2, y2), brush_.Get(), width, roundStroke_.Get());
}

void UiApp::DrawCircle(float cx, float cy, float radius, const D2D1_COLOR_F& color) {
    if (!rt_ || !brush_ || radius <= 0.0f) return;
    brush_->SetColor(color);
    rt_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), radius, radius), brush_.Get());
}

void UiApp::DrawRing(float cx, float cy, float radius, const D2D1_COLOR_F& color, float width) {
    if (!rt_ || !brush_ || radius <= 0.0f) return;
    brush_->SetColor(color);
    rt_->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), radius, radius), brush_.Get(), width,
                     roundStroke_.Get());
}

void UiApp::DrawPolyline(const D2D1_POINT_2F* pts, int count, const D2D1_COLOR_F& color, float width) {
    if (!rt_ || !brush_ || !d2d_ || !pts || count < 2) return;
    ComPtr<ID2D1PathGeometry> path;
    if (SUCCEEDED(d2d_->CreatePathGeometry(path.Put()))) {
        ComPtr<ID2D1GeometrySink> sink;
        if (SUCCEEDED(path->Open(sink.Put()))) {
            sink->BeginFigure(pts[0], D2D1_FIGURE_BEGIN_FILLED);
            sink->AddLines(pts + 1, static_cast<UINT32>(count - 1));
            sink->EndFigure(D2D1_FIGURE_END_OPEN);
            if (SUCCEEDED(sink->Close())) {
                brush_->SetColor(color);
                rt_->DrawGeometry(path.Get(), brush_.Get(), width, roundStroke_.Get());
                return;
            }
        }
    }
    brush_->SetColor(color);
    for (int i = 1; i < count; ++i) {
        rt_->DrawLine(pts[i - 1], pts[i], brush_.Get(), width, roundStroke_.Get());
    }
}

bool UiApp::FillBarSegment(float l, float t, float r, float b, float radTop, float radBottom,
                           const D2D1_COLOR_F& color) {
    if (!rt_ || !brush_ || !d2d_ || r <= l || b <= t) return false;
    ComPtr<ID2D1PathGeometry> path;
    if (FAILED(d2d_->CreatePathGeometry(path.Put()))) return false;
    ComPtr<ID2D1GeometrySink> sink;
    if (FAILED(path->Open(sink.Put()))) return false;
    const float halfW = (r - l) * 0.5f;
    const float height = b - t;
    const float rt = std::min(std::max(radTop, 0.0f), std::min(halfW, height));
    const float rb = std::min(std::max(radBottom, 0.0f), std::min(halfW, height));
    sink->BeginFigure(D2D1::Point2F(l, t + rt), D2D1_FIGURE_BEGIN_FILLED);
    if (rt > 0.01f) {
        sink->AddArc(D2D1::ArcSegment(D2D1::Point2F(l + rt, t), D2D1::SizeF(rt, rt), 0.0f,
                                      D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
    }
    sink->AddLine(D2D1::Point2F(r - rt, t));
    if (rt > 0.01f) {
        sink->AddArc(D2D1::ArcSegment(D2D1::Point2F(r, t + rt), D2D1::SizeF(rt, rt), 0.0f,
                                      D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
    }
    sink->AddLine(D2D1::Point2F(r, b - rb));
    if (rb > 0.01f) {
        sink->AddArc(D2D1::ArcSegment(D2D1::Point2F(r - rb, b), D2D1::SizeF(rb, rb), 0.0f,
                                      D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
    }
    sink->AddLine(D2D1::Point2F(l + rb, b));
    if (rb > 0.01f) {
        sink->AddArc(D2D1::ArcSegment(D2D1::Point2F(l, b - rb), D2D1::SizeF(rb, rb), 0.0f,
                                      D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
    }
    sink->EndFigure(D2D1_FIGURE_END_CLOSED);
    if (FAILED(sink->Close())) return false;
    brush_->SetColor(color);
    rt_->FillGeometry(path.Get(), brush_.Get());
    return true;
}

void UiApp::FillRoundedPath(float l, float t, float r, float b, float radTop, float radBottom,
                            const D2D1_COLOR_F& color) {
    FillBarSegment(l, t, r, b, radTop, radBottom, color);
}

void UiApp::DrawTextIn(const std::wstring& text, IDWriteTextFormat* fmt, const RectF& rect,
                       const D2D1_COLOR_F& color, DWRITE_TEXT_ALIGNMENT align) {
    if (!rt_ || !brush_ || !fmt || text.empty() || rect.r <= rect.l || rect.b <= rect.t) return;
    fmt->SetTextAlignment(align);
    brush_->SetColor(color);
    rt_->DrawText(text.c_str(), static_cast<UINT32>(text.size()), fmt, ToD2D(rect), brush_.Get(),
                  D2D1_DRAW_TEXT_OPTIONS_CLIP);
}

float UiApp::MeasureText(IDWriteTextFormat* fmt, const std::wstring& text) {
    if (!fmt || text.empty() || !dwrite_) return 0.0f;
    ComPtr<IDWriteTextLayout> layout;
    if (FAILED(dwrite_->CreateTextLayout(text.c_str(), static_cast<UINT32>(text.size()), fmt, 4096.0f,
                                         256.0f, layout.Put()))) {
        return 0.0f;
    }
    DWRITE_TEXT_METRICS metrics{};
    if (FAILED(layout->GetMetrics(&metrics))) return 0.0f;
    return metrics.widthIncludingTrailingWhitespace;
}

void UiApp::DrawChevron(float cx, float cy, bool pointLeft, const D2D1_COLOR_F& color, float size,
                        float width) {
    const float dir = pointLeft ? 1.0f : -1.0f;
    const D2D1_POINT_2F pts[3] = {
        D2D1::Point2F(cx + dir * size * 0.52f, cy - size),
        D2D1::Point2F(cx - dir * size * 0.48f, cy),
        D2D1::Point2F(cx + dir * size * 0.52f, cy + size),
    };
    DrawPolyline(pts, 3, color, width);
}

// ---------------------------------------------------------------------------
// Graphics resource lifecycle
// ---------------------------------------------------------------------------

HRESULT UiApp::CreateFormat(ComPtr<IDWriteTextFormat>& out, float size, DWRITE_FONT_WEIGHT weight) {
    if (!dwrite_) return E_FAIL;
    HRESULT hr = dwrite_->CreateTextFormat(L"Segoe UI", nullptr, weight, DWRITE_FONT_STYLE_NORMAL,
                                            DWRITE_FONT_STRETCH_NORMAL, size, L"en-us", out.Put());
    if (FAILED(hr)) return hr;
    out->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    out->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    out->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
    DWRITE_TRIMMING trimming{};
    trimming.granularity = DWRITE_TRIMMING_GRANULARITY_CHARACTER;
    trimming.delimiter = 0;
    trimming.delimiterCount = 0;
    ComPtr<IDWriteInlineObject> ellipsis;
    if (SUCCEEDED(dwrite_->CreateEllipsisTrimmingSign(out.Get(), ellipsis.Put()))) {
        out->SetTrimming(&trimming, ellipsis.Get());
        trims_.push_back(std::move(ellipsis));
    } else {
        out->SetTrimming(&trimming, nullptr);
    }
    return S_OK;
}

void UiApp::ReleaseRenderTarget() {
    brush_.Reset();
    rt_.Reset();
}

void UiApp::ReleaseGraphics() {
    ReleaseRenderTarget();
    trims_.clear();
    fmt_ = Formats{};
    roundStroke_.Reset();
    d2d_.Reset();
    dwrite_.Reset();
}

bool UiApp::EnsureGraphics() {
    if (fmt_.brand && d2d_ && dwrite_ && roundStroke_) return true;
    ReleaseGraphics();
    HRESULT hr = D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory), nullptr,
                                   reinterpret_cast<void**>(d2d_.Put()));
    if (FAILED(hr) || !d2d_) return false;
    hr = DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                             reinterpret_cast<IUnknown**>(dwrite_.Put()));
    if (FAILED(hr) || !dwrite_) {
        ReleaseGraphics();
        return false;
    }
    D2D1_STROKE_STYLE_PROPERTIES sp{};
    sp.startCap = D2D1_CAP_STYLE_ROUND;
    sp.endCap = D2D1_CAP_STYLE_ROUND;
    sp.dashCap = D2D1_CAP_STYLE_FLAT;
    sp.lineJoin = D2D1_LINE_JOIN_ROUND;
    sp.miterLimit = 10.0f;
    sp.dashStyle = D2D1_DASH_STYLE_SOLID;
    hr = d2d_->CreateStrokeStyle(&sp, nullptr, 0, roundStroke_.Put());
    if (FAILED(hr)) {
        ReleaseGraphics();
        return false;
    }

    const DWRITE_FONT_WEIGHT n = DWRITE_FONT_WEIGHT_NORMAL;
    const DWRITE_FONT_WEIGHT m = DWRITE_FONT_WEIGHT_MEDIUM;
    const DWRITE_FONT_WEIGHT s = DWRITE_FONT_WEIGHT_SEMI_BOLD;
    hr = S_OK;
#define BH_FMT(field, size, weight) \
    if (SUCCEEDED(hr)) hr = CreateFormat(fmt_.field, size, weight)
    BH_FMT(brand, 25.5f, s);
    BH_FMT(subtitle, 12.5f, n);
    BH_FMT(status, 12.5f, s);
    BH_FMT(cardLabel, 12.5f, s);
    BH_FMT(cardValue, 29.0f, s);
    BH_FMT(cardValueMd, 24.0f, s);
    BH_FMT(cardValueSm, 20.0f, s);
    BH_FMT(cardSub, 11.4f, n);
    BH_FMT(activityUnit, 13.0f, m);
    BH_FMT(sectionTitle, 17.0f, s);
    BH_FMT(rangeLabel, 12.5f, m);
    BH_FMT(chartMeta, 11.2f, m);
    BH_FMT(smallButton, 11.5f, s);
    BH_FMT(countPill, 11.0f, s);
    BH_FMT(axisLabel, 10.4f, n);
    BH_FMT(xLabel, 10.6f, n);
    BH_FMT(xLabelSelected, 10.6f, s);
    BH_FMT(sessTitle, 13.5f, s);
    BH_FMT(sessTime, 11.0f, n);
    BH_FMT(sessTotal, 13.5f, s);
    BH_FMT(appsLabel, 10.5f, s);
    BH_FMT(appName, 12.25f, s);
    BH_FMT(appMeta, 10.5f, n);
    BH_FMT(appTotal, 12.25f, s);
    BH_FMT(emptyTitle, 12.75f, m);
    BH_FMT(emptyHint, 11.25f, n);
    BH_FMT(footer, 10.75f, n);
    BH_FMT(tipDate, 12.5f, s);
    BH_FMT(tipLabel, 11.25f, m);
    BH_FMT(tipValue, 12.25f, s);
    BH_FMT(tipSession, 11.75f, m);
#undef BH_FMT
    if (FAILED(hr)) {
        ReleaseGraphics();
        return false;
    }
    return true;
}

bool UiApp::EnsureRenderTarget() {
    if (rt_ && brush_) return true;
    if (!hwnd_ || !EnsureGraphics()) return false;
    RECT rc{};
    if (!GetClientRect(hwnd_, &rc)) return false;
    const UINT pw = static_cast<UINT>(std::max<LONG>(1, rc.right - rc.left));
    const UINT ph = static_cast<UINT>(std::max<LONG>(1, rc.bottom - rc.top));
    const float dpi = static_cast<float>(dpi_ ? dpi_ : 96);
    D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_DEFAULT,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE), dpi, dpi,
        D2D1_RENDER_TARGET_USAGE_NONE, D2D1_FEATURE_LEVEL_DEFAULT);
    D2D1_HWND_RENDER_TARGET_PROPERTIES hwndProps =
        D2D1::HwndRenderTargetProperties(hwnd_, D2D1::SizeU(pw, ph), D2D1_PRESENT_OPTIONS_NONE);
    HRESULT hr = d2d_->CreateHwndRenderTarget(props, hwndProps, rt_.Put());
    if (FAILED(hr) || !rt_) {
        ReleaseRenderTarget();
        return false;
    }
    rt_->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    rt_->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    hr = rt_->CreateSolidColorBrush(D2D1::ColorF(D2D1::ColorF::White), brush_.Put());
    if (FAILED(hr)) {
        ReleaseRenderTarget();
        return false;
    }
    return true;
}

bool UiApp::Render() {
    renderNeedsRetry_ = false;
    if (!EnsureRenderTarget()) return false;
    Layout L = BuildLayout();
    rt_->BeginDraw();
    rt_->SetTransform(D2D1::Matrix3x2F::Identity());
    rt_->Clear(Col(0x0B1220));
    DrawBackground(L);
    DrawHeader(L);
    DrawSummaryCards(L);
    DrawChartCard(L);
    DrawSessionsCard(L);
    DrawFooter(L);
    DrawTooltip(L);
    HRESULT hr = rt_->EndDraw();
    if (hr == D2DERR_RECREATE_TARGET) {
        ReleaseRenderTarget();
        renderNeedsRetry_ = true;
        return false;
    }
    return SUCCEEDED(hr);
}

// ---------------------------------------------------------------------------
// Painting
// ---------------------------------------------------------------------------

void UiApp::DrawBackground(const Layout& L) {
    FillRect(MakeRect(0.0f, 0.0f, L.W, L.H), Col(0x0B1220));
    auto glow = [&](float cx, float cy, float radius, uint32_t rgb, float alpha) {
        D2D1_GRADIENT_STOP stops[3] = {
            {0.0f, Col(rgb, alpha)},
            {0.48f, Col(rgb, alpha * 0.38f)},
            {1.0f, Col(rgb, 0.0f)},
        };
        ComPtr<ID2D1GradientStopCollection> collection;
        if (FAILED(rt_->CreateGradientStopCollection(stops, 3, D2D1_GAMMA_2_2, D2D1_EXTEND_MODE_CLAMP,
                                                      collection.Put()))) {
            return;
        }
        D2D1_RADIAL_GRADIENT_BRUSH_PROPERTIES rp =
            D2D1::RadialGradientBrushProperties(D2D1::Point2F(cx, cy), D2D1::Point2F(0.0f, 0.0f), radius, radius);
        ComPtr<ID2D1RadialGradientBrush> brush;
        if (FAILED(rt_->CreateRadialGradientBrush(rp, collection.Get(), brush.Put()))) return;
        rt_->FillRectangle(ToD2D(MakeRect(0.0f, 0.0f, L.W, L.H)), brush.Get());
    };
    glow(L.W * 0.87f, -L.H * 0.08f, L.W * 0.62f, 0x2D76FF, 0.13f);
    glow(L.W * 0.02f, L.H * 1.02f, L.W * 0.48f, 0x18B8A6, 0.050f);
    // A faint vertical gradient adds depth without brightening the cards.
    D2D1_GRADIENT_STOP stops[2] = {
        {0.0f, Col(0xFFFFFF, 0.016f)},
        {0.55f, Col(0xFFFFFF, 0.0f)},
    };
    ComPtr<ID2D1GradientStopCollection> collection;
    if (SUCCEEDED(rt_->CreateGradientStopCollection(stops, 2, D2D1_GAMMA_2_2, D2D1_EXTEND_MODE_CLAMP,
                                                    collection.Put()))) {
        D2D1_LINEAR_GRADIENT_BRUSH_PROPERTIES lp =
            D2D1::LinearGradientBrushProperties(D2D1::Point2F(0.0f, 0.0f), D2D1::Point2F(0.0f, L.H));
        ComPtr<ID2D1LinearGradientBrush> brush;
        if (SUCCEEDED(rt_->CreateLinearGradientBrush(lp, collection.Get(), brush.Put()))) {
            rt_->FillRectangle(ToD2D(MakeRect(0.0f, 0.0f, L.W, L.H)), brush.Get());
        }
    }
}

void UiApp::DrawBrandMark(const RectF& r) {
    const float cx = r.l + r.w() * 0.5f;
    const float cy = r.t + r.h() * 0.5f;
    DrawCircle(cx, cy + 2.0f, 31.0f, Col(0x3E8CFF, 0.055f));
    DrawCircle(cx, cy + 2.0f, 24.0f, Col(0x4D8DFF, 0.075f));
    D2D1_GRADIENT_STOP stops[3] = {
        {0.0f, Col(0x47A2FF)},
        {0.55f, Col(0x4F83FF)},
        {1.0f, Col(0x5C4FE3)},
    };
    ComPtr<ID2D1GradientStopCollection> collection;
    if (SUCCEEDED(rt_->CreateGradientStopCollection(stops, 3, D2D1_GAMMA_2_2, D2D1_EXTEND_MODE_CLAMP,
                                                    collection.Put()))) {
        D2D1_LINEAR_GRADIENT_BRUSH_PROPERTIES lp =
            D2D1::LinearGradientBrushProperties(D2D1::Point2F(r.l, r.t), D2D1::Point2F(r.r, r.b));
        ComPtr<ID2D1LinearGradientBrush> brush;
        if (SUCCEEDED(rt_->CreateLinearGradientBrush(lp, collection.Get(), brush.Put()))) {
            D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(ToD2D(r), 11.5f, 11.5f);
            rt_->FillRoundedRectangle(rr, brush.Get());
        } else {
            FillRound(r, 11.5f, Col(0x4B82F2));
        }
    } else {
        FillRound(r, 11.5f, Col(0x4B82F2));
    }
    // Soft top highlight and a darker lower edge give the tile some depth.
    FillRound(MakeRect(r.l + 5.0f, r.t + 2.0f, r.w() - 10.0f, 2.0f), 1.0f, Col(0xFFFFFF, 0.22f));
    StrokeRoundInside(r, 11.5f, Col(0xFFFFFF, 0.16f), 1.0f);
    // Three ascending rounded bars.
    const float barW = 5.0f;
    const float gap = 3.2f;
    const float total = 3.0f * barW + 2.0f * gap;
    const float left = r.l + (r.w() - total) * 0.5f;
    const float bottom = r.t + 29.2f;
    const float heights[3] = {8.8f, 14.4f, 20.0f};
    const float alpha[3] = {0.94f, 0.97f, 1.0f};
    for (int i = 0; i < 3; ++i) {
        const float x = left + static_cast<float>(i) * (barW + gap);
        FillRound(MakeRect(x, bottom - heights[i], barW, heights[i]), barW * 0.5f, Col(0xFFFFFF, alpha[i]));
    }
}

void UiApp::DrawHeader(const Layout& L) {
    DrawBrandMark(L.brand);
    DrawTextIn(L"ByteHound", fmt_.brand.Get(), L.titleRect, Col(kColText));
    DrawTextIn(L"Internet usage by session & app", fmt_.subtitle.Get(), L.subtitleRect, Col(kColMuted));

    const std::wstring status = serviceRunning_ ? L"Monitoring active" : L"Collector not running";
    const float textW = MeasureText(fmt_.status.Get(), status);
    const float pillW = 27.0f + textW + 15.0f;
    const float pillH = 34.0f;
    const RectF pill = MakeRect(L.W - L.outer - pillW, L.padTop + 6.0f, pillW, pillH);
    const uint32_t accent = serviceRunning_ ? kColTeal : kColAmber;
    FillRound(pill, pillH * 0.5f, Col(accent, 0.105f));
    StrokeRoundInside(pill, pillH * 0.5f, Col(accent, 0.34f), 1.0f);
    DrawCircle(pill.l + 16.0f, pill.t + pillH * 0.5f, 6.3f, Col(accent, 0.16f));
    DrawCircle(pill.l + 16.0f, pill.t + pillH * 0.5f, 3.35f, Col(accent, 1.0f));
    const D2D1_COLOR_F statusText = serviceRunning_ ? Col(0xB8F6E9) : Col(0xFDE1A0);
    DrawTextIn(status, fmt_.status.Get(), MakeRect(pill.l + 27.0f, pill.t, pillW - 40.0f, pillH), statusText);
}

void UiApp::DrawSummaryIcon(int card, float cx, float cy, uint32_t accent) {
    const D2D1_COLOR_F c = Col(accent);
    if (card == 0) {
        const float widths[3] = {3.1f, 3.1f, 3.1f};
        const float heights[3] = {7.0f, 11.5f, 16.0f};
        const float xs[3] = {-7.2f, -1.55f, 4.1f};
        const float bottom = cy + 5.6f;
        for (int i = 0; i < 3; ++i) {
            FillRound(MakeRect(cx + xs[i], bottom - heights[i], widths[i], heights[i]), 1.55f,
                      Col(accent, 0.92f));
        }
    } else if (card == 1) {
        DrawLine(cx, cy - 6.0f, cx, cy + 1.4f, c, 1.8f);
        const D2D1_POINT_2F head[3] = {D2D1::Point2F(cx - 3.6f, cy - 2.0f), D2D1::Point2F(cx, cy + 1.6f),
                                       D2D1::Point2F(cx + 3.6f, cy - 2.0f)};
        DrawPolyline(head, 3, c, 1.8f);
        const D2D1_POINT_2F tray[4] = {D2D1::Point2F(cx - 6.6f, cy + 3.4f), D2D1::Point2F(cx - 6.6f, cy + 6.3f),
                                       D2D1::Point2F(cx + 6.6f, cy + 6.3f), D2D1::Point2F(cx + 6.6f, cy + 3.4f)};
        DrawPolyline(tray, 4, Col(accent, 0.62f), 1.55f);
    } else if (card == 2) {
        DrawLine(cx, cy + 1.8f, cx, cy - 6.0f, c, 1.8f);
        const D2D1_POINT_2F head[3] = {D2D1::Point2F(cx - 3.7f, cy - 2.2f), D2D1::Point2F(cx, cy - 6.1f),
                                       D2D1::Point2F(cx + 3.7f, cy - 2.2f)};
        DrawPolyline(head, 3, c, 1.8f);
        const D2D1_POINT_2F tray[4] = {D2D1::Point2F(cx - 6.6f, cy + 3.4f), D2D1::Point2F(cx - 6.6f, cy + 6.4f),
                                       D2D1::Point2F(cx + 6.6f, cy + 6.4f), D2D1::Point2F(cx + 6.6f, cy + 3.4f)};
        DrawPolyline(tray, 4, Col(accent, 0.62f), 1.55f);
    } else {
        DrawRing(cx, cy, 6.8f, Col(accent, 0.95f), 1.7f);
        DrawLine(cx, cy, cx, cy - 4.3f, c, 1.7f);
        DrawLine(cx, cy, cx + 3.1f, cy + 1.8f, c, 1.7f);
        DrawCircle(cx, cy, 1.25f, c);
    }
}

void UiApp::DrawSummaryCards(const Layout& L) {
    const DayUi* day = FindDay(selectedDay_);
    const uint64_t total = day ? day->total : 0;
    const uint64_t down = day ? day->down : 0;
    const uint64_t up = day ? day->up : 0;
    const uint64_t count = day ? day->count : 0;
    const uint32_t accents[4] = {0x76A5FF, kColTeal, kColAmber, kColViolet};
    const std::wstring labels[4] = {L"Data used", L"Downloaded", L"Uploaded", L"Activity"};
    const std::wstring values[3] = {FormatBytes(total), FormatBytes(down), FormatBytes(up)};
    std::wstring sublabels[4];
    sublabels[0] = selectedDay_ ? FormatDayCompact(selectedDay_) : L"";
    sublabels[1] = L"\u2193 Incoming traffic";
    sublabels[2] = L"\u2191 Outgoing traffic";
    if (day && !day->topApp.empty()) {
        sublabels[3] = L"Top: " + day->topApp;
    } else {
        sublabels[3] = L"No sessions recorded";
    }

    for (int i = 0; i < 4; ++i) {
        const RectF& card = L.summary[i];
        const uint32_t accent = accents[i];
        FillRound(card, 12.0f, Col(0x111B2E));
        StrokeRoundInside(card, 12.0f, Col(0x22314A), 1.0f);
        // Very soft accent sheen along the top-left of each card.
        FillRound(MakeRect(card.l + 1.0f, card.t + 1.0f, 64.0f, 2.0f), 1.0f, Col(accent, 0.28f));
        DrawTextIn(labels[i], fmt_.cardLabel.Get(),
                   MakeRect(card.l + 18.0f, card.t + 12.0f, card.w() - 36.0f - 36.0f, 19.0f),
                   Col(0x9BAEC9));
        const RectF tile = MakeRect(card.r - 16.0f - 30.0f, card.t + 11.0f, 30.0f, 30.0f);
        FillRound(tile, 9.0f, Col(accent, 0.14f));
        StrokeRoundInside(tile, 9.0f, Col(accent, 0.23f), 1.0f);
        DrawSummaryIcon(i, tile.l + 15.0f, tile.t + 15.0f, accent);

        const float valueLeft = card.l + 18.0f;
        const float valueAvail = std::max(40.0f, card.w() - 72.0f);
        const float valueTop = card.t + 33.0f;
        if (i < 3) {
            IDWriteTextFormat* vf = fmt_.cardValue.Get();
            if (MeasureText(vf, values[i]) > valueAvail) vf = fmt_.cardValueMd.Get();
            if (MeasureText(vf, values[i]) > valueAvail) vf = fmt_.cardValueSm.Get();
            DrawTextIn(values[i], vf, MakeRect(valueLeft, valueTop, valueAvail + 1.0f, 40.0f), Col(kColText));
        } else {
            const std::wstring number = FormatCount(count);
            const std::wstring suffix = count == 1 ? L" session" : L" sessions";
            IDWriteTextFormat* nf = fmt_.cardValue.Get();
            float nsize = 29.0f;
            float numW = MeasureText(nf, number);
            float suffixW = MeasureText(fmt_.activityUnit.Get(), suffix);
            if (numW + 5.0f + suffixW > valueAvail) {
                nf = fmt_.cardValueMd.Get();
                nsize = 24.0f;
                numW = MeasureText(nf, number);
                if (numW + 5.0f + suffixW > valueAvail) {
                    nf = fmt_.cardValueSm.Get();
                    nsize = 20.0f;
                    numW = MeasureText(nf, number);
                }
            }
            DrawTextIn(number, nf, MakeRect(valueLeft, valueTop, numW + 4.0f, 40.0f), Col(kColText));
            const float centerY = valueTop + 20.0f + 0.414f * (nsize - 13.0f);
            DrawTextIn(suffix, fmt_.activityUnit.Get(),
                       MakeRect(valueLeft + numW + 5.0f, centerY - 11.0f, suffixW + 6.0f, 22.0f),
                       Col(0x92A7C4));
        }
        DrawTextIn(sublabels[i], fmt_.cardSub.Get(),
                   MakeRect(card.l + 18.0f, card.t + 75.0f, card.w() - 36.0f, 18.0f), Col(0x8195B3));
    }
}

void UiApp::DrawChartCard(const Layout& L) {
    const RectF& card = L.chartCard;
    FillRound(card, 14.0f, Col(0x111B2E));
    StrokeRoundInside(card, 14.0f, Col(0x22314A), 1.0f);
    FillRound(MakeRect(card.l + 1.0f, card.t + 1.0f, 96.0f, 2.0f), 1.0f, Col(0x5B8DEF, 0.24f));

    const float titleX = card.l + 22.0f;
    DrawTextIn(L"Daily usage", fmt_.sectionTitle.Get(), MakeRect(titleX, card.t + 16.0f, 170.0f, 28.0f),
               Col(kColText));
    DrawTextIn(L"Each color is one session  \u00B7  click a block to inspect", fmt_.subtitle.Get(),
               MakeRect(titleX, card.t + 45.0f, std::max(120.0f, card.w() - 44.0f), 20.0f), Col(kColMuted));

    // Range label and pager controls.
    if (!L.cols.empty()) {
        const uint32_t firstKey = L.cols.front().dayKey;
        const uint32_t lastKey = L.cols.back().dayKey;
        DrawTextIn(FormatRangeShort(firstKey, lastKey), fmt_.rangeLabel.Get(), L.rangeRect, Col(0xB8C9E1),
                   DWRITE_TEXT_ALIGNMENT_TRAILING);
    }
    auto navButton = [&](const RectF& r, bool enabled, bool hovered, bool left) {
        D2D1_COLOR_F bg;
        D2D1_COLOR_F border;
        D2D1_COLOR_F glyph;
        if (!enabled) {
            bg = Col(0x101A2B, 0.75f);
            border = Col(0x1B2A40, 0.9f);
            glyph = Col(0x5A6E8A, 0.50f);
        } else if (hovered) {
            bg = Col(0x1D304B);
            border = Col(0x36557C);
            glyph = Col(0xF1F6FF);
        } else {
            bg = Col(0x16243A);
            border = Col(0x263A56);
            glyph = Col(0xC7D5E8);
        }
        FillRound(r, 9.0f, bg);
        StrokeRoundInside(r, 9.0f, border, 1.0f);
        DrawChevron(r.l + r.w() * 0.5f, r.t + r.h() * 0.5f, left, glyph, 4.3f, 1.75f);
    };
    navButton(L.prevBtn, true, hover_.target == Target::Prev, true);
    navButton(L.nextBtn, L.nextEnabled, hover_.target == Target::Next, false);
    if (L.showToday) {
        const bool hot = hover_.target == Target::Today;
        FillRound(L.todayBtn, L.todayBtn.h() * 0.5f, Col(0x5B8DEF, hot ? 0.25f : 0.16f));
        StrokeRoundInside(L.todayBtn, L.todayBtn.h() * 0.5f, Col(0x7EA9FF, hot ? 0.66f : 0.38f), 1.0f);
        DrawTextIn(L"Today", fmt_.smallButton.Get(), L.todayBtn, hot ? Col(0xF2F7FF) : Col(0xD9E5FB),
                   DWRITE_TEXT_ALIGNMENT_CENTER);
    }
    // Time-range switch: 7, 14 or 30 daily columns ending at the page anchor.
    static const wchar_t* const kRangeLabels[3] = {L"7D", L"14D", L"30D"};
    static const int kRangeValues[3] = {7, 14, 30};
    for (int i = 0; i < 3; ++i) {
        const RectF& tab = L.rangeTabs[i];
        const bool active = L.rangeDays == kRangeValues[i];
        const bool hot = hover_.target == Target::RangeTab && hover_.column == i;
        if (active) {
            FillRound(tab, 7.5f, Col(0x5B8DEF, hot ? 0.34f : 0.25f));
            StrokeRoundInside(tab, 7.5f, Col(0x8CB4FF, hot ? 0.82f : 0.64f), 1.0f);
        } else {
            FillRound(tab, 7.5f, Col(hot ? 0x1B2C45 : 0x121E31));
            StrokeRoundInside(tab, 7.5f, Col(hot ? 0x36557C : 0x22344D), 1.0f);
        }
        DrawTextIn(kRangeLabels[i], fmt_.smallButton.Get(), tab,
                   active ? Col(0xF2F7FF) : (hot ? Col(0xD9E6F8) : Col(0x8DA2BF)),
                   DWRITE_TEXT_ALIGNMENT_CENTER);
    }
    DrawLine(titleX, card.t + 76.5f, card.r - 22.0f, card.t + 76.5f, Col(0x1D2C44), 1.0f);

    // Column backdrops go under the grid so the chart stays calm and legible.
    for (size_t i = 0; i < L.cols.size(); ++i) {
        const bool selected = static_cast<int>(i) == L.selectedIndex;
        const bool hovered = hover_.target == Target::Column && hover_.column == static_cast<int>(i);
        if (!selected && !hovered) continue;
        D2D1_COLOR_F fill;
        D2D1_COLOR_F border;
        if (selected) {
            fill = Col(0x4D8DFF, hovered ? 0.14f : 0.085f);
            border = Col(0x82AEFF, hovered ? 0.52f : 0.31f);
        } else {
            fill = Col(0xFFFFFF, 0.038f);
            border = Col(0xFFFFFF, 0.075f);
        }
        FillRound(L.cols[i].colRect, 10.0f, fill);
        StrokeRoundInside(L.cols[i].colRect, 10.0f, border, 1.0f);
    }

    // Horizontal gridlines: four stepped lines plus a slightly brighter baseline.
    for (int i = 0; i <= 4; ++i) {
        const double value = L.axisMax * static_cast<double>(i) / 4.0;
        const float y = L.plotB - static_cast<float>(static_cast<double>(L.plotH) * static_cast<double>(i) / 4.0);
        const float ly = std::round(y) + 0.5f;
        DrawLine(L.plotL, ly, L.plotR, ly, i == 0 ? Col(0x2A3D59) : Col(0x1D2C43), 1.0f);
        const float tickRight = L.plotL - 10.0f;
        DrawTextIn(TickBytes(value), fmt_.axisLabel.Get(),
                   MakeRect(card.l + 2.0f, y - 9.0f, std::max(20.0f, tickRight - (card.l + 2.0f)), 18.0f),
                   i == 0 ? Col(0x7489A7) : Col(0x7E92AF), DWRITE_TEXT_ALIGNMENT_TRAILING);
    }

    if (!L.hasAnyData) {
        const float cy = L.plotT + L.plotH * 0.5f;
        DrawTextIn(FormatW(L"No usage recorded in this %d-day range yet.", L.rangeDays), fmt_.emptyTitle.Get(),
                   MakeRect(L.plotL, cy - 12.0f, L.plotW, 24.0f), Col(0x7E93B1), DWRITE_TEXT_ALIGNMENT_CENTER);
    }

    DrawBars(L);
    DrawChartCallout(L);

    if (L.hasAnyData) {
        const float metaY = card.b - 23.0f;
        const std::wstring totalText = L"Range total  " + FormatBytes(L.rangeTotal) + L"   \u00B7   " +
                                       FormatCount(L.activeDays) +
                                       (L.activeDays == 1 ? L" active day" : L" active days");
        DrawTextIn(totalText, fmt_.chartMeta.Get(), MakeRect(titleX, metaY, card.w() * 0.54f, 16.0f),
                   Col(0x8298B6));
        const std::wstring peakText = L"Peak  " + ShortDayLabel(L.peakDayKey, knownToday_) + L"  \u00B7  " +
                                      FormatBytes(L.peakTotal);
        DrawTextIn(peakText, fmt_.chartMeta.Get(),
                   MakeRect(card.l + card.w() * 0.5f, metaY, card.w() * 0.5f - 22.0f, 16.0f), Col(0x91A8C7),
                   DWRITE_TEXT_ALIGNMENT_TRAILING);
    }

    // X axis labels.
    for (size_t i = 0; i < L.cols.size(); ++i) {
        const ColLayout& col = L.cols[i];
        const bool selected = static_cast<int>(i) == L.selectedIndex;
        const bool today = col.dayKey == knownToday_;
        const bool useTodayWord = today && L.pitch >= 30.0f;
        std::wstring label = useTodayWord ? L"Today" : FormatW(L"%u", col.dayKey % 100u);
        const float center = L.plotL + (static_cast<float>(i) + 0.5f) * L.pitch;
        D2D1_COLOR_F color = selected ? Col(0xEDF4FF) : (today ? Col(0xB1C4DF) : Col(0x7F93B0));
        IDWriteTextFormat* font = selected ? fmt_.xLabelSelected.Get() : fmt_.xLabel.Get();
        DrawTextIn(label, font, MakeRect(center - L.pitch * 0.5f - 5.0f, L.plotB + 8.0f, L.pitch + 10.0f, 18.0f),
                   color, DWRITE_TEXT_ALIGNMENT_CENTER);
    }
}

void UiApp::DrawBars(const Layout& L) {
    for (size_t ci = 0; ci < L.cols.size(); ++ci) {
        const ColLayout& col = L.cols[ci];
        if (!col.hasBar) continue;
        const bool selectedDay = col.dayKey == selectedDay_;
        const bool hoveredDay = hover_.target == Target::Column && hover_.column == static_cast<int>(ci);
        const int segCount = static_cast<int>(col.segs.size());
        for (int j = 0; j < segCount; ++j) {
            const SegLayout& seg = col.segs[j];
            const bool top = j + 1 == segCount;
            const bool bottom = j == 0;
            const float segH = std::max(0.0f, seg.bottom - seg.top);
            float segBottom = seg.bottom;
            if (!bottom) segBottom += 0.45f;  // hairline overlap prevents AA seams
            const float radTop = top ? std::min(col.barRadius, segH) : 0.0f;
            const float radBottom = bottom ? std::min(col.barRadius, segH) : 0.0f;
            FillBarSegment(col.barRect.l, seg.top, col.barRect.r, segBottom, radTop, radBottom,
                           Col(SessionColorAt(seg.colorIndex)));
        }
        // Gently emphasize the session that is open in the right-hand panel,
        // and the segment directly under the pointer.
        for (int j = 0; j < segCount; ++j) {
            const SegLayout& seg = col.segs[j];
            const bool top = j + 1 == segCount;
            const bool bottom = j == 0;
            const float segH = std::max(0.0f, seg.bottom - seg.top);
            const bool chosen = selectedDay && seg.sessionId == selectedSessionId_;
            const bool hot = hoveredDay && hover_.segment && hover_.sessionId == seg.sessionId;
            if (!chosen && !hot) continue;
            const float radTop = top ? std::min(col.barRadius, segH) : 0.0f;
            const float radBottom = bottom ? std::min(col.barRadius, segH) : 0.0f;
            FillBarSegment(col.barRect.l, seg.top, col.barRect.r, seg.bottom + (bottom ? 0.0f : 0.45f),
                           radTop, radBottom, Col(0xFFFFFF, hot ? 0.18f : 0.115f));
        }
        // A soft vertical light-to-shadow wash gives each stacked column depth
        // while preserving the exact proportional heights of its sessions.
        if (rt_ && brush_ && col.barRadius > 0.0f) {
            D2D1_GRADIENT_STOP stops[3] = {
                {0.0f, Col(0xFFFFFF, 0.16f)},
                {0.44f, Col(0xFFFFFF, 0.015f)},
                {1.0f, Col(0x020617, 0.18f)},
            };
            ComPtr<ID2D1GradientStopCollection> collection;
            ComPtr<ID2D1LinearGradientBrush> gloss;
            if (SUCCEEDED(rt_->CreateGradientStopCollection(stops, 3, D2D1_GAMMA_2_2, D2D1_EXTEND_MODE_CLAMP,
                                                            collection.Put()))) {
                const float cx = col.barRect.l + col.barRect.w() * 0.5f;
                D2D1_LINEAR_GRADIENT_BRUSH_PROPERTIES lp = D2D1::LinearGradientBrushProperties(
                    D2D1::Point2F(cx, col.barRect.t), D2D1::Point2F(cx, col.barRect.b));
                if (SUCCEEDED(rt_->CreateLinearGradientBrush(lp, collection.Get(), gloss.Put()))) {
                    D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(ToD2D(col.barRect), col.barRadius, col.barRadius);
                    rt_->FillRoundedRectangle(rr, gloss.Get());
                }
            }
        }
    }
}

void UiApp::DrawChartCallout(const Layout& L) {
    if (L.selectedIndex < 0 || L.selectedIndex >= static_cast<int>(L.cols.size())) return;
    const DayUi* day = FindDay(selectedDay_);
    if (!day || day->total == 0) return;
    const std::wstring value = FormatBytes(day->total);
    const float textW = MeasureText(fmt_.tipValue.Get(), value);
    const float w = textW + 35.0f;
    const float h = 21.0f;
    const ColLayout& col = L.cols[L.selectedIndex];
    const float center = col.barRect.l + col.barRect.w() * 0.5f;
    const float x = ClampF(center - w * 0.5f, L.chartCard.l + 12.0f, L.chartCard.r - 12.0f - w);
    const float y = L.plotT - 23.5f;
    uint32_t accent = kColAccent;
    for (const SessionUi& session : day->sessions) {
        if (session.id == selectedSessionId_) {
            accent = SessionColorAt(session.colorIndex);
            break;
        }
    }
    const RectF pill = MakeRect(x, y, w, h);
    FillRound(MakeRect(x + 0.5f, y + 2.0f, w, h), h * 0.5f, Col(0x000000, 0.20f));
    FillRound(pill, h * 0.5f, Col(0x15263D));
    StrokeRoundInside(pill, h * 0.5f, Col(accent, 0.58f), 1.0f);
    const float dotX = x + 12.5f;
    const float dotY = y + h * 0.5f;
    DrawCircle(dotX, dotY, 4.7f, Col(accent, 0.19f));
    DrawCircle(dotX, dotY, 2.7f, Col(accent));
    DrawTextIn(value, fmt_.tipValue.Get(), MakeRect(x + 21.0f, y, textW + 6.0f, h), Col(0xF4F8FE));
}

void UiApp::DrawSessionsEmpty(const Layout& L) {
    const float cx = L.sessionsCard.l + L.sessionsCard.w() * 0.5f;
    const float cy = (L.listTop + L.listBottom) * 0.5f;
    const RectF tile = MakeRect(cx - 23.0f, cy - 72.0f, 46.0f, 46.0f);
    FillRound(tile, 14.0f, Col(0xFFFFFF, 0.035f));
    StrokeRoundInside(tile, 14.0f, Col(0xFFFFFF, 0.065f), 1.0f);
    const float barW = 5.0f;
    const float gap = 3.4f;
    const float totalW = 3.0f * barW + 2.0f * gap;
    const float left = cx - totalW * 0.5f;
    const float bottom = cy - 72.0f + 31.0f;
    const float heights[3] = {8.0f, 14.0f, 21.0f};
    const float alphas[3] = {0.30f, 0.48f, 0.72f};
    for (int i = 0; i < 3; ++i) {
        FillRound(MakeRect(left + static_cast<float>(i) * (barW + gap), bottom - heights[i], barW, heights[i]),
                  barW * 0.5f, Col(i == 2 ? 0x7FA8FF : 0x5B8DEF, alphas[i]));
    }
    DrawTextIn(L"No internet activity recorded for this day.", fmt_.emptyTitle.Get(),
               MakeRect(L.sessionsCard.l + 18.0f, cy - 5.0f, L.sessionsCard.w() - 36.0f, 22.0f), Col(0xA8B9D1),
               DWRITE_TEXT_ALIGNMENT_CENTER);
    DrawTextIn(L"New sessions will appear here automatically.", fmt_.emptyHint.Get(),
               MakeRect(L.sessionsCard.l + 18.0f, cy + 20.0f, L.sessionsCard.w() - 36.0f, 18.0f), Col(0x7287A5),
               DWRITE_TEXT_ALIGNMENT_CENTER);
}

void UiApp::DrawSessionsCard(const Layout& L) {
    const RectF& card = L.sessionsCard;
    FillRound(card, 14.0f, Col(0x111B2E));
    StrokeRoundInside(card, 14.0f, Col(0x22314A), 1.0f);
    FillRound(MakeRect(card.l + 1.0f, card.t + 1.0f, 84.0f, 2.0f), 1.0f, Col(0xA78BFA, 0.22f));
    const float titleX = card.l + 22.0f;
    const DayUi* day = FindDay(selectedDay_);
    const uint64_t count = day ? day->count : 0;
    DrawTextIn(L"Sessions", fmt_.sectionTitle.Get(), MakeRect(titleX, card.t + 16.0f, 110.0f, 28.0f),
               Col(kColText));
    const float titleW = MeasureText(fmt_.sectionTitle.Get(), L"Sessions");
    const std::wstring countText = FormatCount(count);
    const float countW = MeasureText(fmt_.countPill.Get(), countText);
    const RectF pill = MakeRect(titleX + titleW + 9.0f, card.t + 19.0f, std::max(24.0f, countW + 16.0f), 22.0f);
    FillRound(pill, 11.0f, Col(0x5B8DEF, 0.16f));
    StrokeRoundInside(pill, 11.0f, Col(0x6FA0FF, 0.28f), 1.0f);
    DrawTextIn(countText, fmt_.countPill.Get(), pill, Col(0xCBDEFF), DWRITE_TEXT_ALIGNMENT_CENTER);
    DrawTextIn(FormatDayCompact(selectedDay_), fmt_.subtitle.Get(),
               MakeRect(card.l + 130.0f, card.t + 19.0f, std::max(40.0f, card.w() - 152.0f), 22.0f), Col(kColMuted),
               DWRITE_TEXT_ALIGNMENT_TRAILING);
    DrawLine(titleX, card.t + 76.5f, card.r - 22.0f, card.t + 76.5f, Col(0x1D2C44), 1.0f);

    if (!day || day->sessions.empty() || L.rows.empty()) {
        DrawSessionsEmpty(L);
        return;
    }

    rt_->PushAxisAlignedClip(ToD2D(MakeRect(L.listX, L.listTop, L.listW + 1.5f, L.viewportH)),
                             D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    for (size_t i = 0; i < day->sessions.size() && i < L.rows.size(); ++i) {
        const SessionUi& session = day->sessions[i];
        const RowLayout& row = L.rows[i];
        const float drawnTop = L.listTop + row.contentTop - L.scroll;
        if (drawnTop > L.listBottom + 2.0f) continue;
        if (drawnTop + row.height < L.listTop - 2.0f) continue;
        const bool selected = session.id == selectedSessionId_;
        const bool hovered = hover_.target == Target::SessionHeader && hover_.sessionId == session.id;
        const uint32_t accent = SessionColorAt(session.colorIndex);
        const RectF item = MakeRect(L.listX, drawnTop, L.listW, row.height);
        const float headerBottom = drawnTop + kSessionHeaderH;
        const float right = item.r - 14.0f;
        const float labelX = item.l + 38.0f;

        if (selected) {
            FillRound(item, 12.0f, Col(0x14243A));
            FillRound(item, 12.0f, Col(accent, 0.10f));
            StrokeRoundInside(item, 12.0f, Col(accent, hovered ? 0.62f : 0.46f), 1.0f);
        } else {
            FillRound(item, 11.0f, Col(hovered ? 0x182840 : 0x0E1829));
            StrokeRoundInside(item, 11.0f, hovered ? Col(0x2D4464) : Col(0x1A283D, 0.9f), 1.0f);
        }

        // Colour swatch (matching the chart segment).
        const float swatchX = item.l + 22.0f;
        const float swatchY = drawnTop + 27.0f;
        FillRound(MakeRect(swatchX - 7.0f, swatchY - 7.0f, 14.0f, 14.0f), 4.6f, Col(accent, selected ? 0.24f : 0.16f));
        FillRound(MakeRect(swatchX - 4.0f, swatchY - 4.0f, 8.0f, 8.0f), 2.6f, Col(accent));

        // Two-line header: Session N / time range, right-aligned total.
        const float headerTextW = std::max(30.0f, right - 100.0f - labelX);
        DrawTextIn(FormatW(L"Session %u", session.id), fmt_.sessTitle.Get(),
                   MakeRect(labelX, drawnTop + 8.0f, headerTextW, 21.0f), selected ? Col(kColText) : Col(0xE7EEF9));
        DrawTextIn(session.timeRange, fmt_.sessTime.Get(),
                   MakeRect(labelX, drawnTop + 29.0f, headerTextW, 18.0f), selected ? Col(0x9CB3D1) : Col(0x8196B4));
        DrawTextIn(FormatBytes(session.total), fmt_.sessTotal.Get(),
                   MakeRect(right - 98.0f, drawnTop + 10.0f, 98.0f, 34.0f), selected ? Col(kColText) : Col(0xE9F0FA),
                   DWRITE_TEXT_ALIGNMENT_TRAILING);

        if (!selected) continue;

        // Expanded detail for the selected session.
        DrawLine(labelX, headerBottom + 0.5f, right, headerBottom + 0.5f, Col(accent, 0.20f), 1.0f);
        DrawTextIn(L"Apps in this session", fmt_.appsLabel.Get(),
                   MakeRect(labelX, headerBottom + 6.0f, std::max(40.0f, right - labelX), 16.0f), Col(0x94A9C6));

        const uint64_t topTotal = session.apps.empty() ? 0 : session.apps.front().total;
        const float contentW = std::max(40.0f, right - labelX);
        for (size_t a = 0; a < session.apps.size(); ++a) {
            const AppUi& app = session.apps[a];
            const float rowTop = headerBottom + kSelectedAppsOffset + static_cast<float>(a) * kAppRowH;
            // Keep rendering inside a small halo past the clip so text never bleeds.
            const float nameW = std::max(20.0f, contentW - 90.0f);
            DrawTextIn(app.name, fmt_.appName.Get(), MakeRect(labelX, rowTop + 1.0f, nameW, 20.0f), Col(0xE9F0FB));
            DrawTextIn(FormatBytes(app.total), fmt_.appTotal.Get(),
                       MakeRect(right - 88.0f, rowTop + 1.0f, 88.0f, 20.0f), Col(kColText),
                       DWRITE_TEXT_ALIGNMENT_TRAILING);
            const std::wstring meta = L"\u2193 " + FormatBytes(app.down) + L"   \u2191 " + FormatBytes(app.up);
            DrawTextIn(meta, fmt_.appMeta.Get(), MakeRect(labelX, rowTop + 20.0f, std::max(20.0f, contentW - 46.0f), 18.0f),
                       Col(0x8297B4));
            double pct = session.total > 0 ? 100.0 * static_cast<double>(app.total) / static_cast<double>(session.total) : 0.0;
            std::wstring pctText;
            if (app.total == 0) pctText = L"0%";
            else if (pct < 1.0) pctText = L"<1%";
            else if (pct < 10.0) pctText = FormatW(L"%.1f%%", pct);
            else pctText = FormatW(L"%.0f%%", pct);
            DrawTextIn(pctText, fmt_.appMeta.Get(), MakeRect(right - 42.0f, rowTop + 20.0f, 42.0f, 18.0f),
                       Col(0x98AECA), DWRITE_TEXT_ALIGNMENT_TRAILING);
            const RectF track = MakeRect(labelX, rowTop + 39.0f, contentW, 3.0f);
            FillRound(track, 1.5f, Col(0xFFFFFF, 0.065f));
            if (app.total > 0 && topTotal > 0) {
                double share = static_cast<double>(app.total) / static_cast<double>(topTotal);
                float fillW = ClampF(static_cast<float>(share) * contentW, 3.0f, contentW);
                FillRound(MakeRect(labelX, rowTop + 39.0f, fillW, 3.0f), 1.5f, Col(accent, 0.94f));
            }
        }
    }
    rt_->PopAxisAlignedClip();

    if (L.hasScrollbar) {
        FillRound(L.scrollTrack, 2.5f, Col(0xFFFFFF, 0.032f));
        const bool hot = hover_.target == Target::Scrollbar || draggingScrollbar_;
        FillRound(L.scrollThumb, 2.5f, hot ? Col(0x9BB1CF, 0.78f) : Col(0x8EA0BC, 0.40f));
    }
}

void UiApp::DrawFooter(const Layout& L) {
    const float innerW = L.W - 2.0f * L.outer;
    DrawTextIn(L"Local-only logs  \u00B7  Internet traffic  \u00B7  15-min idle sessions", fmt_.footer.Get(),
               MakeRect(L.outer, L.footerY, innerW * 0.62f, 16.0f), Col(0x637997));
    DrawTextIn(L"\u2190 \u2192  Select day   \u00B7   Home  Today", fmt_.footer.Get(),
               MakeRect(L.outer + innerW * 0.55f, L.footerY, innerW * 0.45f, 16.0f), Col(0x637997),
               DWRITE_TEXT_ALIGNMENT_TRAILING);
}

void UiApp::DrawTooltip(const Layout& L) {
    if (!mouseInside_ || draggingScrollbar_ || hover_.target != Target::Column) return;
    if (hover_.column < 0 || hover_.column >= static_cast<int>(L.cols.size())) return;
    const ColLayout& col = L.cols[hover_.column];
    const DayUi* day = FindDay(col.dayKey);
    if (!day) return;
    const SessionUi* session = nullptr;
    if (hover_.segment) {
        for (const SessionUi& s : day->sessions) {
            if (s.id == hover_.sessionId) {
                session = &s;
                break;
            }
        }
    }
    const float tw = 244.0f;
    const float th = session ? 118.0f : 64.0f;
    float tx = mouseX_ + 16.0f;
    if (tx + tw > L.W - 8.0f) tx = mouseX_ - 16.0f - tw;
    tx = ClampF(tx, 8.0f, std::max(8.0f, L.W - tw - 8.0f));
    float ty = mouseY_ + 18.0f;
    if (ty + th > L.H - 8.0f) ty = mouseY_ - 12.0f - th;
    ty = ClampF(ty, 8.0f, std::max(8.0f, L.H - th - 8.0f));
    const RectF tip = MakeRect(tx, ty, tw, th);
    const float pad = 13.0f;

    // Layered soft shadow, then the dark glass card.
    FillRound(MakeRect(tx + 1.0f, ty + 6.0f, tw + 2.0f, th), 13.0f, Col(0x000000, 0.16f));
    FillRound(MakeRect(tx, ty + 4.0f, tw, th), 12.0f, Col(0x000000, 0.24f));
    FillRound(tip, 10.0f, Col(0x0D1728));
    StrokeRoundInside(tip, 10.0f, Col(0x30496A), 1.0f);
    FillRound(MakeRect(tx + 12.0f, ty + 1.0f, 54.0f, 1.5f), 0.75f, Col(0xFFFFFF, 0.10f));

    DrawTextIn(FormatDayLong(day->dayKey), fmt_.tipDate.Get(), MakeRect(tx + pad, ty + 10.0f, tw - 2.0f * pad, 20.0f),
               Col(0xF0F5FD));
    DrawTextIn(L"Total", fmt_.tipLabel.Get(), MakeRect(tx + pad, ty + 32.0f, 100.0f, 18.0f), Col(0x91A5C2));
    DrawTextIn(FormatBytes(day->total), fmt_.tipValue.Get(),
               MakeRect(tx + pad, ty + 32.0f, tw - 2.0f * pad, 18.0f), Col(0xF4F8FE),
               DWRITE_TEXT_ALIGNMENT_TRAILING);
    if (session) {
        DrawLine(tx + pad, ty + 57.5f, tx + tw - pad, ty + 57.5f, Col(0xFFFFFF, 0.085f), 1.0f);
        const uint32_t accent = SessionColorAt(session->colorIndex);
        const float rowCenter = ty + 64.0f + 9.0f;
        FillRound(MakeRect(tx + pad, rowCenter - 3.5f, 7.0f, 7.0f), 2.2f, Col(accent));
        DrawTextIn(FormatW(L"Session %u \u00B7 ", session->id) + session->timeRange, fmt_.tipSession.Get(),
                   MakeRect(tx + pad + 13.0f, ty + 64.0f, tw - 2.0f * pad - 13.0f, 18.0f), Col(0xDFEAF8));
        DrawTextIn(L"Session traffic", fmt_.tipLabel.Get(), MakeRect(tx + pad, ty + 85.0f, 120.0f, 18.0f),
                   Col(0x91A5C2));
        DrawTextIn(FormatBytes(session->total), fmt_.tipValue.Get(),
                   MakeRect(tx + pad, ty + 85.0f, tw - 2.0f * pad, 18.0f), Col(0xF4F8FE),
                   DWRITE_TEXT_ALIGNMENT_TRAILING);
    }
}

// ---------------------------------------------------------------------------
// Data refresh, selection & timers
// ---------------------------------------------------------------------------

void UiApp::RefreshData() {
    if (!hwnd_) return;
    const uint32_t today = TodayDayKey();
    bool dayChanged = false;
    if (knownToday_ == 0) {
        knownToday_ = today;
        if (pageEnd_ == 0) pageEnd_ = today;
        if (selectedDay_ == 0) selectedDay_ = today;
    } else if (today != knownToday_) {
        const uint32_t oldToday = knownToday_;
        const bool followingLatest = pageEnd_ == oldToday;
        if (followingLatest) {
            pageEnd_ = today;
            const uint32_t newStart = DayKeyFromDays(DaysFromDayKey(today) - (rangeDays_ - 1));
            if (selectedDay_ == oldToday) {
                selectedDay_ = today;
                dayChanged = true;
            } else if (DaysFromDayKey(selectedDay_) < DaysFromDayKey(newStart) ||
                       DaysFromDayKey(selectedDay_) > DaysFromDayKey(today)) {
                selectedDay_ = today;
                dayChanged = true;
            }
        }
        knownToday_ = today;
    }
    if (pageEnd_ > knownToday_) pageEnd_ = knownToday_;

    const std::wstring dataDir = DataDirectory();
    const FileMark before = QueryFileMark(DayFilePath(dataDir, knownToday_));
    std::map<uint32_t, DayUi> fresh;
    const int endDays = DaysFromDayKey(pageEnd_);
    for (int i = 0; i < rangeDays_; ++i) {
        const uint32_t key = DayKeyFromDays(endDays - (rangeDays_ - 1) + i);
        LoadedDay raw;
        LoadDayFile(DayFilePath(dataDir, key), key, raw);
        fresh.emplace(key, BuildDayUi(raw));
    }
    if (fresh.find(selectedDay_) == fresh.end()) {
        selectedDay_ = pageEnd_;
        selectedSessionId_ = 0;
        scroll_ = 0.0f;
        dayChanged = true;
    }
    days_.swap(fresh);

    bool ensureSelected = false;
    if (dayChanged) {
        selectedSessionId_ = 0;
        scroll_ = 0.0f;
    }
    if (selectedSessionId_ != 0) {
        bool stillThere = false;
        if (const DayUi* day = FindDay(selectedDay_)) {
            for (const SessionUi& session : day->sessions) {
                if (session.id == selectedSessionId_ && session.total > 0) {
                    stillThere = true;
                    break;
                }
            }
        }
        if (!stillThere) selectedSessionId_ = 0;
    }
    if (selectedSessionId_ == 0) {
        const uint32_t largest = LargestSessionId(selectedDay_);
        if (largest != 0) {
            selectedSessionId_ = largest;
            ensureSelected = true;
        }
    }
    Layout L = BuildLayout();
    scroll_ = L.scroll;
    if (ensureSelected || dayChanged) {
        if (selectedSessionId_ != 0) {
            EnsureSelectedVisible();
        } else {
            scroll_ = 0.0f;
        }
    }
    // Record the mark captured *before* reading, so an append that raced with
    // this refresh is picked up on the very next timer tick.
    todayMark_ = before;
    InvalidateRect(hwnd_, nullptr, FALSE);
    if (mouseInside_ && visible_) RecomputeHover();
}

void UiApp::RefreshServiceState(bool force) {
    const ULONGLONG now = GetTickCount64();
    if (!force && lastServiceQuery_ != 0 && now - lastServiceQuery_ < kServiceQueryIntervalMs) return;
    lastServiceQuery_ = now;
    const bool running = QueryCollectorRunning();
    if (running != serviceRunning_) {
        serviceRunning_ = running;
        if (visible_) InvalidateRect(hwnd_, nullptr, FALSE);
    }
}

void UiApp::OnTimer() {
    if (!visible_) return;
    const uint32_t today = TodayDayKey();
    bool reload = today != knownToday_;
    if (!reload) {
        const std::wstring path = DayFilePath(DataDirectory(), today);
        if (QueryFileMark(path) != todayMark_) reload = true;
    }
    if (reload) RefreshData();
    RefreshServiceState(false);
}

void UiApp::RecomputeHover() {
    if (!visible_) return;
    Hit next;
    if (draggingScrollbar_) {
        next.target = Target::Scrollbar;
    } else if (mouseInside_) {
        next = HitTest(BuildLayout(), mouseX_, mouseY_);
    }
    if (next != hover_) {
        hover_ = next;
        InvalidateRect(hwnd_, nullptr, FALSE);
    }
}

void UiApp::ChangePage(uint32_t newEndDayKey) {
    const uint32_t today = TodayDayKey();
    if (newEndDayKey > today) newEndDayKey = today;
    pageEnd_ = newEndDayKey;
    selectedDay_ = newEndDayKey;
    selectedSessionId_ = 0;
    scroll_ = 0.0f;
    RefreshData();
    if (selectedSessionId_ != 0) EnsureSelectedVisible();
    RecomputeHover();
    SyncMenuChecks();
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void UiApp::GoPrevPage() {
    ChangePage(DayKeyFromDays(DaysFromDayKey(pageEnd_) - rangeDays_));
}

void UiApp::GoNextPage() {
    const uint32_t today = TodayDayKey();
    if (pageEnd_ >= today) return;
    uint32_t next = DayKeyFromDays(DaysFromDayKey(pageEnd_) + rangeDays_);
    if (next > today) next = today;
    ChangePage(next);
}

void UiApp::GoToday() {
    ChangePage(TodayDayKey());
}

void UiApp::SetRangeDays(int days) {
    if (days != 7 && days != 14 && days != 30) return;
    if (rangeDays_ == days) return;
    rangeDays_ = days;
    const uint32_t anchor = pageEnd_ ? pageEnd_ : TodayDayKey();
    const int startDays = DaysFromDayKey(anchor) - (rangeDays_ - 1);
    if (selectedDay_ == 0 || DaysFromDayKey(selectedDay_) < startDays) {
        selectedDay_ = anchor;
        selectedSessionId_ = 0;
        scroll_ = 0.0f;
    }
    RefreshData();
    if (selectedSessionId_ != 0) EnsureSelectedVisible();
    RecomputeHover();
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void UiApp::SelectDayByKey(uint32_t dayKey) {
    if (dayKey == selectedDay_) return;
    selectedDay_ = dayKey;
    selectedSessionId_ = 0;
    scroll_ = 0.0f;
    const uint32_t largest = LargestSessionId(selectedDay_);
    if (largest != 0) {
        selectedSessionId_ = largest;
        EnsureSelectedVisible();
    } else {
        Layout L = BuildLayout();
        scroll_ = L.scroll;
    }
    RecomputeHover();
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void UiApp::SelectFromChart(const Hit& hit) {
    Layout L = BuildLayout();
    if (hit.column < 0 || hit.column >= static_cast<int>(L.cols.size())) return;
    const uint32_t dayKey = L.cols[hit.column].dayKey;
    const bool dayChanged = dayKey != selectedDay_;
    if (dayChanged) {
        selectedDay_ = dayKey;
        selectedSessionId_ = 0;
        scroll_ = 0.0f;
    }
    uint32_t newId = hit.segment ? hit.sessionId : LargestSessionId(selectedDay_);
    if (newId == 0) newId = LargestSessionId(selectedDay_);
    selectedSessionId_ = newId;
    if (selectedSessionId_ != 0) {
        EnsureSelectedVisible();
    } else {
        Layout updated = BuildLayout();
        scroll_ = updated.scroll;
    }
    RecomputeHover();
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void UiApp::SelectSession(uint32_t sessionId) {
    if (sessionId == 0) return;
    const DayUi* day = FindDay(selectedDay_);
    if (!day) return;
    bool found = false;
    for (const SessionUi& session : day->sessions) {
        if (session.id == sessionId) {
            found = true;
            break;
        }
    }
    if (!found) return;
    selectedSessionId_ = sessionId;
    EnsureSelectedVisible();
    RecomputeHover();
    InvalidateRect(hwnd_, nullptr, FALSE);
}

// ---------------------------------------------------------------------------
// Mouse & keyboard
// ---------------------------------------------------------------------------

void UiApp::ClientPointPx(LPARAM lParam, int& px, int& py) const {
    px = static_cast<int>(static_cast<short>(LOWORD(lParam)));
    py = static_cast<int>(static_cast<short>(HIWORD(lParam)));
}

void UiApp::OnMouseMove(float x, float y, bool inside) {
    if (!visible_) return;
    mouseX_ = x;
    mouseY_ = y;
    mouseInside_ = inside;
    if (inside && !trackingMouse_) {
        TRACKMOUSEEVENT tme{};
        tme.cbSize = sizeof(tme);
        tme.dwFlags = TME_LEAVE;
        tme.hwndTrack = hwnd_;
        if (TrackMouseEvent(&tme)) trackingMouse_ = true;
    }
    if (draggingScrollbar_) {
        Layout L = BuildLayout();
        const float trackLen = L.viewportH - L.scrollThumb.h();
        if (L.maxScroll > 0.0f && trackLen > 0.5f) {
            const float delta = ((y - dragStartY_) / trackLen) * L.maxScroll;
            scroll_ = ClampF(dragStartScroll_ + delta, 0.0f, L.maxScroll);
        }
        hover_.target = Target::Scrollbar;
        hover_.column = -1;
        hover_.segment = false;
        hover_.sessionId = 0;
        InvalidateRect(hwnd_, nullptr, FALSE);
        return;
    }
    const Hit hit = HitTest(BuildLayout(), x, y);
    if (hit != hover_) {
        hover_ = hit;
        InvalidateRect(hwnd_, nullptr, FALSE);
    }
}

void UiApp::OnMouseLeave() {
    trackingMouse_ = false;
    mouseInside_ = false;
    if (draggingScrollbar_) return;
    if (hover_.target != Target::None || hover_.column != -1 || hover_.segment || hover_.sessionId != 0) {
        hover_ = Hit{};
        InvalidateRect(hwnd_, nullptr, FALSE);
    }
}

void UiApp::OnLButtonDown(float x, float y) {
    if (!visible_) return;
    mouseX_ = x;
    mouseY_ = y;
    mouseInside_ = true;
    SetFocus(hwnd_);
    Layout L = BuildLayout();
    const Hit hit = HitTest(L, x, y);
    if (hit.target == Target::Scrollbar) {
        draggingScrollbar_ = true;
        dragStartY_ = y;
        dragStartScroll_ = L.scroll;
        hover_ = Hit{};
        hover_.target = Target::Scrollbar;
        SetCapture(hwnd_);
        InvalidateRect(hwnd_, nullptr, FALSE);
        return;
    }
    switch (hit.target) {
        case Target::Prev:
            GoPrevPage();
            break;
        case Target::Next:
            if (L.nextEnabled) GoNextPage();
            break;
        case Target::Today:
            if (L.showToday) GoToday();
            break;
        case Target::RangeTab:
            if (hit.column == 0) SetRangeDays(7);
            else if (hit.column == 1) SetRangeDays(14);
            else if (hit.column == 2) SetRangeDays(30);
            break;
        case Target::Column:
            SelectFromChart(hit);
            break;
        case Target::SessionHeader:
            SelectSession(hit.sessionId);
            break;
        default:
            break;
    }
}

void UiApp::OnLButtonUp() {
    if (!draggingScrollbar_) return;
    draggingScrollbar_ = false;
    if (GetCapture() == hwnd_) ReleaseCapture();
    RecomputeHover();
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void UiApp::OnMouseWheel(float x, float y, int delta) {
    if (!visible_ || delta == 0) return;
    Layout L = BuildLayout();
    if (!Contains(L.sessionsCard, x, y) || L.maxScroll <= 0.0f) return;
    const float step = (static_cast<float>(delta) / static_cast<float>(WHEEL_DELTA)) * 72.0f;
    scroll_ = ClampF(L.scroll - step, 0.0f, L.maxScroll);
    mouseX_ = x;
    mouseY_ = y;
    mouseInside_ = x >= 0.0f && y >= 0.0f && x <= L.W && y <= L.H;
    RecomputeHover();
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void UiApp::OnKeyDown(UINT vk) {
    if (!visible_) return;
    if ((GetKeyState(VK_CONTROL) & 0x8000) || (GetKeyState(VK_MENU) & 0x8000)) return;
    if (vk == VK_HOME) {
        GoToday();
        return;
    }
    if (vk != VK_LEFT && vk != VK_RIGHT) return;
    Layout L = BuildLayout();
    int index = -1;
    for (size_t i = 0; i < L.cols.size(); ++i) {
        if (L.cols[i].dayKey == selectedDay_) {
            index = static_cast<int>(i);
            break;
        }
    }
    if (index < 0) return;
    const int next = index + (vk == VK_RIGHT ? 1 : -1);
    if (next < 0 || next >= static_cast<int>(L.cols.size())) return;
    SelectDayByKey(L.cols[next].dayKey);
}

bool UiApp::OnSetCursor() {
    if (!visible_ || !hwnd_) return false;
    POINT pt{};
    if (GetCursorPos(&pt)) ScreenToClient(hwnd_, &pt);
    const Hit hit = HitTest(BuildLayout(), LogicalX(pt.x), LogicalY(pt.y));
    HCURSOR cursor = hit.IsClickable() ? LoadCursorW(nullptr, IDC_HAND) : LoadCursorW(nullptr, IDC_ARROW);
    if (!cursor) cursor = LoadCursorW(nullptr, IDC_ARROW);
    SetCursor(cursor);
    return true;
}

// ---------------------------------------------------------------------------
// Tray icon, application lifecycle & window procedure
// ---------------------------------------------------------------------------

void UiApp::AddTrayIcon() {
    if (!hwnd_) return;
    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = hwnd_;
    nid.uID = kTrayId;
    nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    nid.uCallbackMessage = kMsgTray;
    nid.hIcon = iconSmall_ ? iconSmall_ : icon_;
    lstrcpynW(nid.szTip, L"ByteHound \u2014 Internet usage monitor", static_cast<int>(_countof(nid.szTip)));
    trayAdded_ = Shell_NotifyIconW(NIM_ADD, &nid) != FALSE;
    if (!trayAdded_) {
        LogMessage(FormatW(L"ByteHound UI: could not add the notification-area icon (err=%lu).", GetLastError()));
    }
}

void UiApp::RemoveTrayIcon() {
    if (!trayAdded_ || !hwnd_) return;
    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = hwnd_;
    nid.uID = kTrayId;
    Shell_NotifyIconW(NIM_DELETE, &nid);
    trayAdded_ = false;
}

void UiApp::ShowTrayMenu() {
    if (!hwnd_) return;
    uint64_t todayTotal = 0;
    LoadedDay today;
    if (LoadDay(DataDirectory(), TodayDayKey(), today)) todayTotal = today.total();
    HMENU menu = CreatePopupMenu();
    if (!menu) return;
    AppendMenuW(menu, MF_STRING, kCmdOpen, L"Open ByteHound");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    const std::wstring summary = L"Today: " + FormatBytes(todayTotal);
    AppendMenuW(menu, MF_STRING | MF_DISABLED | MF_GRAYED, 0, summary.c_str());
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kCmdOpenData, L"Open data folder");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kCmdCloseTray, L"Close tray (keep monitoring)");
    AppendMenuW(menu, MF_STRING, kCmdExit, L"Quit ByteHound (stop monitoring)");
    SetMenuDefaultItem(menu, kCmdOpen, MF_BYCOMMAND);
    POINT pt{};
    GetCursorPos(&pt);
    SetForegroundWindow(hwnd_);
    const UINT command = TrackPopupMenuEx(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_NONOTIFY, pt.x, pt.y, hwnd_,
                                          nullptr);
    PostMessageW(hwnd_, WM_NULL, 0, 0);
    DestroyMenu(menu);
    if (command) DispatchCommand(command);
}

void UiApp::DispatchCommand(UINT command) {
    switch (command) {
        case kCmdOpen:
            ShowDashboard();
            break;
        case kCmdOpenData:
            OpenDataFolder();
            break;
        case kCmdCloseTray:
            CloseTrayKeepMonitoring();
            break;
        case kCmdExit:
            QuitByteHound();
            break;
        case kCmdRange7:
            SetRangeDays(7);
            break;
        case kCmdRange14:
            SetRangeDays(14);
            break;
        case kCmdRange30:
            SetRangeDays(30);
            break;
        case kCmdToday:
            GoToday();
            break;
        case kCmdRefresh:
            RefreshData();
            RefreshServiceState(true);
            InvalidateRect(hwnd_, nullptr, FALSE);
            break;
        case kCmdAbout:
            ShowAbout();
            break;
        default:
            break;
    }
}

void UiApp::SyncMenuChecks() {
    if (!menu_) return;
    const UINT id = rangeDays_ == 7 ? kCmdRange7 : (rangeDays_ == 30 ? kCmdRange30 : kCmdRange14);
    CheckMenuRadioItem(menu_, kCmdRange7, kCmdRange30, id, MF_BYCOMMAND);
}

void UiApp::CloseTrayKeepMonitoring() {
    if (!hwnd_) return;
    RemoveTrayIcon();
    DestroyWindow(hwnd_);
}

void UiApp::ShowAbout() {
    const std::wstring text =
        L"ByteHound 1.0.0\nHunt down every megabyte.\n\n"
        L"Native Windows 10 internet usage tracker that shows which applications and Windows services are using your data.\n\n"
        L"Collector: ByteHoundSvc\nData folder: " + DataDirectory() + L"\n\n"
        L"Lightweight. Local-only. Free.";
    MessageBoxW(hwnd_, text.c_str(), L"About ByteHound", MB_OK | MB_ICONINFORMATION);
}

void UiApp::QuitByteHound() {
    if (!hwnd_) return;
    const bool running = QueryCollectorRunning();
    const wchar_t* message =
        running ? L"Quit ByteHound and stop monitoring completely?\n\n"
                  L"The dashboard and tray icon will close, and the background collector service will stop. "
                  L"ByteHound will start again the next time Windows starts, or when you open it again.\n\n"
                  L"Tip: clicking the window's X only hides it to the tray and keeps monitoring."
                : L"Quit ByteHound?\n\nThe tray icon and dashboard will close. The collector service is not running.";
    if (MessageBoxW(hwnd_, message, L"Quit ByteHound", MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) != IDYES) return;
    if (running) {
        HANDLE quitEvent = OpenEventW(EVENT_MODIFY_STATE, FALSE, kCollectorQuitEvent);
        if (quitEvent) {
            SetEvent(quitEvent);
            CloseHandle(quitEvent);
            // Let the service finish flushing its journal and report STOPPED.
            for (int i = 0; i < 30; ++i) {
                Sleep(100);
                if (!QueryCollectorRunning()) break;
            }
        }
    }
    RemoveTrayIcon();
    DestroyWindow(hwnd_);
}

void UiApp::OpenDataFolder() {
    const std::wstring dir = DataDirectory();
    const DWORD attrs = GetFileAttributesW(dir.c_str());
    if (attrs == INVALID_FILE_ATTRIBUTES || (attrs & FILE_ATTRIBUTE_DIRECTORY) == 0) {
        MessageBoxW(hwnd_,
                    L"ByteHound hasn't created its data folder yet.\n\n"
                    L"The folder appears automatically once the collector service starts recording traffic.",
                    L"ByteHound", MB_OK | MB_ICONINFORMATION);
        return;
    }
    const HINSTANCE result = ShellExecuteW(hwnd_, L"open", dir.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    if (reinterpret_cast<INT_PTR>(result) <= 32) {
        MessageBoxW(hwnd_, L"Windows could not open the ByteHound data folder.", L"ByteHound",
                    MB_OK | MB_ICONWARNING);
    }
}

void UiApp::ShowDashboard() {
    if (!hwnd_) return;
    dpi_ = WindowDpi(hwnd_, dpi_);
    if (visible_) {
        if (IsIconic(hwnd_)) ShowWindow(hwnd_, SW_RESTORE);
        else ShowWindow(hwnd_, SW_SHOW);
        SetForegroundWindow(hwnd_);
        InvalidateRect(hwnd_, nullptr, FALSE);
        return;
    }
    visible_ = true;
    if (!selectionInitialized_) {
        const uint32_t today = TodayDayKey();
        knownToday_ = today;
        pageEnd_ = today;
        selectedDay_ = today;
        selectedSessionId_ = 0;
        scroll_ = 0.0f;
        selectionInitialized_ = true;
    }
    RefreshData();
    if (selectedSessionId_ != 0) EnsureSelectedVisible();
    RefreshServiceState(true);
    ShowWindow(hwnd_, SW_SHOWNORMAL);
    SetForegroundWindow(hwnd_);
    SetTimer(hwnd_, kRefreshTimer, kRefreshIntervalMs, nullptr);
    InvalidateRect(hwnd_, nullptr, FALSE);
    UpdateWindow(hwnd_);
}

void UiApp::HideDashboard() {
    if (!hwnd_ || !visible_) return;
    if (draggingScrollbar_) {
        draggingScrollbar_ = false;
        if (GetCapture() == hwnd_) ReleaseCapture();
    }
    visible_ = false;
    KillTimer(hwnd_, kRefreshTimer);
    hover_ = Hit{};
    mouseInside_ = false;
    trackingMouse_ = false;
    ShowWindow(hwnd_, SW_HIDE);
    ReleaseGraphics();
    days_.clear();
    // The tray is meant to be nearly invisible when idle. Ask Windows to trim
    // the pages used for the dashboard's Direct2D surfaces until it is reopened.
    SetProcessWorkingSetSize(GetCurrentProcess(), static_cast<SIZE_T>(-1), static_cast<SIZE_T>(-1));
}

void UiApp::DestroyGraphicsAndData() {
    ReleaseGraphics();
    days_.clear();
}

bool UiApp::CreateMainWindow(HINSTANCE instance) {
    instance_ = instance;
    const UINT dpi = SystemDpi();
    dpi_ = dpi;
    auto loadIcon = [&](int cx, int cy) -> HICON {
        HICON h = static_cast<HICON>(
            LoadImageW(instance_, MAKEINTRESOURCEW(1), IMAGE_ICON, cx, cy, LR_DEFAULTCOLOR));
        if (!h) h = static_cast<HICON>(LoadImageW(nullptr, IDI_APPLICATION, IMAGE_ICON, cx, cy, LR_SHARED));
        return h;
    };
    icon_ = loadIcon(GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON));
    iconSmall_ = loadIcon(GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON));

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = &UiApp::WndProc;
    wc.hInstance = instance_;
    wc.hIcon = icon_;
    wc.hIconSm = iconSmall_;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = nullptr;
    wc.lpszClassName = kWindowClass;
    if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        return false;
    }

    // Native Windows menu bar. The window's X button still hides to tray;
    // File > Quit ByteHound (Ctrl+Q) stops both the UI and the collector.
    HMENU menuBar = CreateMenu();
    HMENU fileMenu = CreatePopupMenu();
    HMENU viewMenu = CreatePopupMenu();
    HMENU helpMenu = CreatePopupMenu();
    if (menuBar && fileMenu && viewMenu && helpMenu) {
        AppendMenuW(fileMenu, MF_STRING, kCmdOpenData, L"Open &data folder");
        AppendMenuW(fileMenu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(fileMenu, MF_STRING, kCmdExit, L"&Quit ByteHound\tCtrl+Q");
        AppendMenuW(viewMenu, MF_STRING, kCmdRange7, L"7 days\tCtrl+1");
        AppendMenuW(viewMenu, MF_STRING, kCmdRange14, L"14 days\tCtrl+2");
        AppendMenuW(viewMenu, MF_STRING, kCmdRange30, L"30 days\tCtrl+3");
        AppendMenuW(viewMenu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(viewMenu, MF_STRING, kCmdToday, L"&Today\tHome");
        AppendMenuW(viewMenu, MF_STRING, kCmdRefresh, L"&Refresh now\tF5");
        AppendMenuW(helpMenu, MF_STRING, kCmdAbout, L"&About ByteHound");
        AppendMenuW(menuBar, MF_POPUP, reinterpret_cast<UINT_PTR>(fileMenu), L"&File");
        AppendMenuW(menuBar, MF_POPUP, reinterpret_cast<UINT_PTR>(viewMenu), L"&View");
        AppendMenuW(menuBar, MF_POPUP, reinterpret_cast<UINT_PTR>(helpMenu), L"&Help");
        menu_ = menuBar;
    } else {
        if (menuBar) DestroyMenu(menuBar);
        if (fileMenu) DestroyMenu(fileMenu);
        if (viewMenu) DestroyMenu(viewMenu);
        if (helpMenu) DestroyMenu(helpMenu);
    }

    const DWORD style = WS_OVERLAPPEDWINDOW;
    const DWORD exStyle = WS_EX_APPWINDOW;
    const LONG desiredClientW = static_cast<LONG>(std::lround(kDefaultClientW * static_cast<double>(dpi) / 96.0));
    const LONG desiredClientH = static_cast<LONG>(std::lround(kDefaultClientH * static_cast<double>(dpi) / 96.0));
    RECT frame{0, 0, desiredClientW, desiredClientH};
    AdjustWindowForDpi(frame, style, exStyle, dpi, TRUE);
    int outerW = frame.right - frame.left;
    int outerH = frame.bottom - frame.top;
    int workLeft = 0, workTop = 0, workW = GetSystemMetrics(SM_CXSCREEN), workH = GetSystemMetrics(SM_CYSCREEN);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    if (GetMonitorInfoW(MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY), &mi)) {
        workLeft = mi.rcWork.left;
        workTop = mi.rcWork.top;
        workW = mi.rcWork.right - mi.rcWork.left;
        workH = mi.rcWork.bottom - mi.rcWork.top;
    }
    if (outerW > workW) outerW = workW;
    if (outerH > workH) outerH = workH;
    const int x = workLeft + (workW - outerW) / 2;
    const int y = workTop + (workH - outerH) / 2;
    hwnd_ = CreateWindowExW(exStyle, kWindowClass, kAppName, style, x, y, outerW, outerH, nullptr, menu_, instance_,
                            this);
    if (!hwnd_) {
        menu_ = nullptr;
        return false;
    }
    SyncMenuChecks();
    dpi_ = WindowDpi(hwnd_, dpi);
    ApplyDarkTitleBar(hwnd_);
    return true;
}

int UiApp::Execute(HINSTANCE instance, bool startHidden) {
    taskbarCreatedMsg_ = RegisterWindowMessageW(L"TaskbarCreated");
    if (!CreateMainWindow(instance)) return 1;
    AddTrayIcon();
    if (!startHidden) ShowDashboard();
    // Shell_NotifyIcon may query the owner window synchronously; retry once the
    // message pump is active (the pre-pump attempt is kept as a fast path).
    if (!trayAdded_) PostMessageW(hwnd_, kMsgInitTray, 0, 0);
    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    DestroyGraphicsAndData();
    if (hwnd_ && IsWindow(hwnd_)) DestroyWindow(hwnd_);
    if (icon_) {
        DestroyIcon(icon_);
        icon_ = nullptr;
    }
    if (iconSmall_) {
        DestroyIcon(iconSmall_);
        iconSmall_ = nullptr;
    }
    return static_cast<int>(msg.wParam);
}

LRESULT CALLBACK UiApp::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    UiApp* app = reinterpret_cast<UiApp*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        app = static_cast<UiApp*>(cs->lpCreateParams);
        if (app) {
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(app));
            app->hwnd_ = hwnd;
        }
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
    if (!app) return DefWindowProcW(hwnd, msg, wParam, lParam);

    if (app->taskbarCreatedMsg_ != 0 && msg == app->taskbarCreatedMsg_) {
        // Explorer restarted: re-register the tray icon.
        app->trayAdded_ = false;
        app->AddTrayIcon();
        return 0;
    }

    switch (msg) {
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC dc = BeginPaint(hwnd, &ps);
            (void)dc;
            if (app->visible_) {
                const bool ok = app->Render();
                if (!ok && app->renderNeedsRetry_) InvalidateRect(hwnd, nullptr, FALSE);
            }
            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_SIZE: {
            if (wParam == SIZE_MINIMIZED) return 0;
            if (app->visible_) {
                const UINT w = static_cast<UINT>(LOWORD(lParam));
                const UINT h = static_cast<UINT>(HIWORD(lParam));
                if (app->rt_ && w > 0 && h > 0) {
                    app->rt_->Resize(D2D1::SizeU(w, h));
                }
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        }
        case WM_DPICHANGED: {
            app->dpi_ = static_cast<UINT>(LOWORD(wParam));
            if (app->dpi_ < 72) app->dpi_ = 96;
            app->ReleaseRenderTarget();
            const RECT* suggested = reinterpret_cast<const RECT*>(lParam);
            if (suggested) {
                SetWindowPos(hwnd, nullptr, suggested->left, suggested->top, suggested->right - suggested->left,
                             suggested->bottom - suggested->top, SWP_NOZORDER | SWP_NOACTIVATE);
            }
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }
        case WM_GETMINMAXINFO: {
            auto* mmi = reinterpret_cast<MINMAXINFO*>(lParam);
            if (!mmi) return 0;
            const UINT dpi = WindowDpi(hwnd, app->dpi_);
            RECT r{0, 0, static_cast<LONG>(std::lround(kMinClientW * static_cast<double>(dpi) / 96.0)),
                   static_cast<LONG>(std::lround(kMinClientH * static_cast<double>(dpi) / 96.0))};
            AdjustWindowForDpi(r, WS_OVERLAPPEDWINDOW, WS_EX_APPWINDOW, dpi, TRUE);
            LONG minW = r.right - r.left;
            LONG minH = r.bottom - r.top;
            MONITORINFO mi{};
            mi.cbSize = sizeof(mi);
            if (GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &mi)) {
                minW = std::min<LONG>(minW, mi.rcWork.right - mi.rcWork.left);
                minH = std::min<LONG>(minH, mi.rcWork.bottom - mi.rcWork.top);
            }
            mmi->ptMinTrackSize.x = std::max<LONG>(360, minW);
            mmi->ptMinTrackSize.y = std::max<LONG>(300, minH);
            return 0;
        }
        case WM_SETCURSOR:
            if (LOWORD(lParam) == HTCLIENT && app->OnSetCursor()) return TRUE;
            break;
        case WM_MOUSEMOVE: {
            int px = 0, py = 0;
            app->ClientPointPx(lParam, px, py);
            RECT rc{};
            GetClientRect(hwnd, &rc);
            const bool inside = px >= 0 && py >= 0 && px < rc.right && py < rc.bottom;
            app->OnMouseMove(app->LogicalX(px), app->LogicalY(py), inside);
            return 0;
        }
        case WM_MOUSELEAVE:
            app->OnMouseLeave();
            return 0;
        case WM_LBUTTONDOWN: {
            int px = 0, py = 0;
            app->ClientPointPx(lParam, px, py);
            app->OnLButtonDown(app->LogicalX(px), app->LogicalY(py));
            return 0;
        }
        case WM_LBUTTONUP:
            app->OnLButtonUp();
            return 0;
        case WM_CAPTURECHANGED:
            if (app->draggingScrollbar_) {
                app->draggingScrollbar_ = false;
                app->RecomputeHover();
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        case WM_MOUSEWHEEL: {
            POINT pt{};
            pt.x = static_cast<int>(static_cast<short>(LOWORD(lParam)));
            pt.y = static_cast<int>(static_cast<short>(HIWORD(lParam)));
            ScreenToClient(hwnd, &pt);
            app->OnMouseWheel(app->LogicalX(pt.x), app->LogicalY(pt.y), static_cast<int>(static_cast<short>(HIWORD(wParam))));
            return 0;
        }
        case WM_KEYDOWN:
            if (GetKeyState(VK_CONTROL) & 0x8000) {
                if (wParam == 'Q') {
                    app->QuitByteHound();
                    return 0;
                }
                if (wParam == '1') { app->SetRangeDays(7); return 0; }
                if (wParam == '2') { app->SetRangeDays(14); return 0; }
                if (wParam == '3') { app->SetRangeDays(30); return 0; }
            }
            if (wParam == VK_F5) {
                app->DispatchCommand(kCmdRefresh);
                return 0;
            }
            if (wParam == VK_LEFT || wParam == VK_RIGHT || wParam == VK_HOME) {
                app->OnKeyDown(static_cast<UINT>(wParam));
                return 0;
            }
            break;
        case WM_INITMENUPOPUP:
            app->SyncMenuChecks();
            return 0;
        case WM_TIMER:
            if (wParam == kRefreshTimer) app->OnTimer();
            return 0;
        case WM_CLOSE:
            app->HideDashboard();
            return 0;
        case kMsgActivate:
            app->ShowDashboard();
            return 0;
        case kMsgInitTray:
            if (!app->trayAdded_) app->AddTrayIcon();
            return 0;
        case kMsgTray: {
            const UINT event = static_cast<UINT>(LOWORD(lParam));
            if (event == WM_LBUTTONDBLCLK) {
                app->ShowDashboard();
            } else if (event == WM_RBUTTONUP || event == WM_CONTEXTMENU) {
                app->ShowTrayMenu();
            }
            return 0;
        }
        case WM_COMMAND: {
            const UINT command = static_cast<UINT>(LOWORD(wParam));
            if (command >= 0xE100 && command < 0xE200) {
                app->DispatchCommand(command);
                return 0;
            }
            break;
        }
        case WM_DESTROY:
            app->visible_ = false;
            KillTimer(hwnd, kRefreshTimer);
            app->RemoveTrayIcon();
            app->DestroyGraphicsAndData();
            app->hwnd_ = nullptr;
            app->menu_ = nullptr;
            PostQuitMessage(0);
            return 0;
        case WM_NCDESTROY:
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
            return DefWindowProcW(hwnd, msg, wParam, lParam);
        default:
            break;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

}  // namespace

int RunUiApp(HINSTANCE instance, int argc, wchar_t** argv) {
    EnableBestDpiAwareness();
    // Both flags request the quiet, tray-resident launch. --startup is the
    // HKCU Run flag; --tray is accepted as an equivalent tray-only flag.
    const bool startHidden = HasArg(argc, argv, L"--startup") || HasArg(argc, argv, L"--tray");

    HANDLE mutex = CreateMutexW(nullptr, TRUE, kMutexName);
    const DWORD mutexError = GetLastError();
    if (mutex && mutexError == ERROR_ALREADY_EXISTS) {
        if (!startHidden) {
            HWND existing = nullptr;
            for (int attempt = 0; attempt < 30 && !existing; ++attempt) {
                existing = FindWindowW(kWindowClass, nullptr);
                if (!existing) Sleep(35);
            }
            if (existing) {
                DWORD pid = 0;
                GetWindowThreadProcessId(existing, &pid);
                if (pid) AllowSetForegroundWindow(pid);
                PostMessageW(existing, kMsgActivate, 0, 0);
            }
        }
        if (mutex) CloseHandle(mutex);
        return 0;
    }

    const HRESULT comHr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const bool comInitialized = SUCCEEDED(comHr);
    int result = 0;
    {
        UiApp app;
        result = app.Execute(instance, startHidden);
    }
    if (comInitialized) CoUninitialize();
    if (mutex) CloseHandle(mutex);
    return result;
}

}  // namespace bh
