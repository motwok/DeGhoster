// Copyright (c) Emmo Emminghaus. SPDX-License-Identifier: AGPL-3.0-or-later
#include "support.h"

#include <shellscalingapi.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <optional>
#include <set>
#include <string>
#include <vector>

// The AnyDesk cursor overlay (Specification.md section 10) against CursorSim, a
// window of AnyDesk's session class that sets its own cursors. The cursor-driven
// tests move the real mouse cursor, so they are in the suite CursorOverlayInteractive:
// the build server has no visible cursor and filters them out (ctest runs them as the
// test "interactive"). Anywhere else without a visible cursor they are skipped.

namespace {

using itest::BinDir;
using itest::Bin;
using itest::Process;

constexpr wchar_t kOverlayClass[] = L"DeGhosterCursorOverlay";
constexpr wchar_t kHostClass[] = L"DeGhosterMainWindow";
constexpr wchar_t kSettingsClass[] = L"DeGhosterSettingsWindow";
constexpr UINT kWmCommand = 0x0111, kWmKeyDown = 0x0100, kWmNull = 0x0000;
constexpr UINT kWmWtsSessionChange = 0x02B1;
constexpr WPARAM kWtsSessionLock = 7, kWtsSessionUnlock = 8;
constexpr int kIdcPower = 1002, kIdcSettings = 1005;
constexpr int kIdcCursorAuto = 1101, kIdcCursorZoom = 1102, kIdCancel = 2, kIdcList = 1001;
constexpr UINT kWmEyeToggle = 0x8041 /* WM_APP+0x41 */, kLvmGetItemCount = 0x1004;
constexpr WPARAM kVkSpace = 0x20, kVkEnd = 0x23, kVkHome = 0x24;
constexpr int kSimX = 200, kSimY = 200, kSimW = 480, kSimH = 360, kBand = 40;
constexpr DWORD kCursorShowing = 1;

constexpr wchar_t kXorClass[] = L"DeGhosterCursorOverlayXor";
constexpr DWORD kWdaNone = 0x0, kWdaExcludeFromCapture = 0x11;

constexpr UINT kLvmGetNextItem = 0x100C;
constexpr LPARAM kLvniSelected = 0x0002;

// ---- RDP control (mstsc, WSLg, connection managers) ---------------------------

constexpr wchar_t kRdpHostClass[] = L"RdpHostSim";
constexpr wchar_t kRdpChain[] = L"default"; // UIMainClass > UIContainerClass > IHWindowClass

// ---- RemoteApp windows (WSLg) ---------------------------------------------------

// In RemoteApp mode the control shows each window of the remote program as a
// top-level window of this class, with no input window below it: the remote
// cursor is set on the RAIL window itself. The simulator's AnyDesk mode (one
// window that sets its own cursors) plays that with this class.
constexpr wchar_t kRailClass[] = L"RAIL_WINDOW";

constexpr char kNoCursor[] = "no visible mouse cursor on this desktop (no mouse attached)";

struct Pt {
    int x;
    int y;
};

// WaitUntil with the 100 ms poll the tests were tuned with.
bool Until(const std::function<bool()>& cond, DWORD timeoutMs)
{
    return itest::WaitUntil(cond, timeoutMs, 100);
}

RECT Rect(HWND h)
{
    RECT r{};
    GetWindowRect(h, &r);
    return r;
}

// The whole virtual screen: the window for inverting pixels covers it and never
// moves with the cursor (a window moved many times a second could leave stale
// black copies of itself on screen).
bool CoversVirtualScreen(HWND h)
{
    const RECT r = Rect(h);
    return r.left == GetSystemMetrics(SM_XVIRTUALSCREEN) && r.top == GetSystemMetrics(SM_YVIRTUALSCREEN) &&
           r.right - r.left == GetSystemMetrics(SM_CXVIRTUALSCREEN) &&
           r.bottom - r.top == GetSystemMetrics(SM_CYVIRTUALSCREEN);
}

int Width(HWND h)
{
    const RECT r = Rect(h);
    return r.right - r.left;
}

int Height(HWND h)
{
    const RECT r = Rect(h);
    return r.bottom - r.top;
}

bool Visible(HWND h)
{
    return IsWindowVisible(h) != FALSE;
}

std::string Describe(HWND h)
{
    const RECT r = Rect(h);
    char buf[160];
    sprintf_s(buf, "%ldx%ld at (%ld,%ld), visible=%s", r.right - r.left, r.bottom - r.top, r.left, r.top,
              Visible(h) ? "True" : "False");
    return buf;
}

testing::AssertionResult RectIs(HWND ov, int left, int top, int w, int h)
{
    const bool ok = Until(
        [&] {
            const RECT r = Rect(ov);
            return std::abs(r.left - left) <= 1 && std::abs(r.top - top) <= 1 && r.right - r.left == w &&
                   r.bottom - r.top == h;
        },
        3000);
    if (ok)
        return testing::AssertionSuccess();
    return testing::AssertionFailure() << "expected " << w << "x" << h << " at (" << left << "," << top << "), got "
                                       << Describe(ov);
}

// A DWORD of the run's settings root, -1 when it is missing.
int Dword(const wchar_t* name)
{
    return static_cast<int>(itest::settings::ReadDword(name, 0xFFFFFFFF));
}

void SetDword(const wchar_t* name, int value)
{
    HKEY k = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, itest::settings::Root().c_str(), 0, nullptr, 0, KEY_WRITE, nullptr, &k,
                        nullptr) == ERROR_SUCCESS) {
        const DWORD v = static_cast<DWORD>(value);
        RegSetValueExW(k, name, 0, REG_DWORD, reinterpret_cast<const BYTE*>(&v), sizeof(v));
        RegCloseKey(k);
    }
}

void DeleteValue(const wchar_t* name)
{
    RegDeleteKeyValueW(HKEY_CURRENT_USER, itest::settings::Root().c_str(), name);
}

std::vector<std::wstring> DisabledKeys()
{
    std::vector<std::wstring> names;
    HKEY k = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, (itest::settings::Root() + L"\\Disabled").c_str(), 0, KEY_READ, &k) !=
        ERROR_SUCCESS)
        return names;
    std::vector<wchar_t> name(32768);
    for (DWORD i = 0;; ++i) {
        DWORD len = static_cast<DWORD>(name.size());
        if (RegEnumValueW(k, i, name.data(), &len, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS)
            break;
        names.emplace_back(name.data(), len);
    }
    RegCloseKey(k);
    return names;
}

bool EndsWithI(const std::wstring& s, const std::wstring& tail)
{
    return s.size() >= tail.size() && _wcsicmp(s.c_str() + (s.size() - tail.size()), tail.c_str()) == 0;
}

bool AnyDisabledEndsWith(const std::wstring& tail)
{
    const auto keys = DisabledKeys();
    return std::any_of(keys.begin(), keys.end(), [&](const std::wstring& k) { return EndsWithI(k, tail); });
}

DWORD DisplayAffinity(HWND h)
{
    DWORD a = 0;
    return GetWindowDisplayAffinity(h, &a) ? a : 0xFFFFFFFF;
}

CURSORINFO CursorInfo()
{
    CURSORINFO ci{};
    ci.cbSize = sizeof(ci);
    GetCursorInfo(&ci);
    return ci;
}

UINT MonitorDpi(int x, int y)
{
    HMONITOR mon = MonitorFromPoint(POINT{x, y}, MONITOR_DEFAULTTONEAREST);
    UINT dx = 0, dy = 0;
    return GetDpiForMonitor(mon, MDT_EFFECTIVE_DPI, &dx, &dy) == S_OK ? dx : 96;
}

// The local arrow's height on screen: the visible rows (at least 50 % opaque) of the system arrow's
// picture (as a per-monitor aware thread gets it) times DPI/96. The standard
// arrows have an alpha channel; a monochrome scheme is counted by its AND mask.
int LocalArrowHeight(UINT dpi)
{
    HCURSOR arrow = LoadCursorW(nullptr, IDC_ARROW);
    ICONINFO ii{};
    if (!GetIconInfo(arrow, &ii))
        return 0;
    const bool color = ii.hbmColor != nullptr;
    HBITMAP bmp = color ? ii.hbmColor : ii.hbmMask;
    BITMAP bm{};
    GetObjectW(bmp, sizeof(bm), &bm);
    const int w = bm.bmWidth, rows = color ? bm.bmHeight : bm.bmHeight / 2;
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -rows;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    std::vector<uint32_t> px(static_cast<size_t>(w) * static_cast<size_t>(rows));
    HDC dc = GetDC(nullptr);
    GetDIBits(dc, bmp, 0, static_cast<UINT>(rows), px.data(), &bi, DIB_RGB_COLORS);
    ReleaseDC(nullptr, dc);
    int top = -1, bottom = -1;
    for (int y = 0; y < rows; y++)
        for (int x = 0; x < w; x++) {
            const uint32_t p = px[static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x)];
            const bool visible = color ? (p >> 24) >= 128 : (p & 0xFFFFFF) == 0;
            if (visible) {
                if (top < 0)
                    top = y;
                bottom = y;
                break;
            }
        }
    if (ii.hbmColor)
        DeleteObject(ii.hbmColor);
    if (ii.hbmMask)
        DeleteObject(ii.hbmMask);
    return top < 0 ? 0 : (bottom - top + 1) * static_cast<int>(dpi) / 96;
}

int Selected(HWND list)
{
    return static_cast<int>(SendMessageW(list, kLvmGetNextItem, static_cast<WPARAM>(-1), kLvniSelected));
}

// The number in the status window's title, "DeGhoster \u2014 N Ghosts".
int Count(HWND host)
{
    wchar_t t[256] = {};
    GetWindowTextW(host, t, 256);
    const wchar_t* p = t;
    while (*p && !(*p >= L'0' && *p <= L'9'))
        ++p;
    return *p ? static_cast<int>(wcstol(p, nullptr, 10)) : -1;
}

int StableCount(HWND host)
{
    int last = Count(host);
    const ULONGLONG end = GetTickCount64() + 10000;
    for (ULONGLONG since = GetTickCount64(); GetTickCount64() < end; itest::SleepMs(200)) {
        const int now = Count(host);
        if (now != last) {
            last = now;
            since = GetTickCount64();
        } else if (GetTickCount64() - since > 1500) {
            break;
        }
    }
    return last;
}

void ClickAt(int x, int y)
{
    SetCursorPos(x, y);
    itest::SleepMs(80);
    INPUT inputs[2] = {};
    inputs[0].type = INPUT_MOUSE;
    inputs[0].mi.dwFlags = MOUSEEVENTF_LEFTDOWN;
    inputs[1].type = INPUT_MOUSE;
    inputs[1].mi.dwFlags = MOUSEEVENTF_LEFTUP;
    SendInput(2, inputs, sizeof(INPUT));
}

// ---- harness ----------------------------------------------------------------

// A CursorSim; killed when it goes out of scope.
struct Sim {
    Process p;
    std::wstring title;
    HWND hwnd = nullptr;

    Sim() = default;
    Sim(const Sim&) = delete;
    Sim& operator=(const Sim&) = delete;
    ~Sim() { Dispose(); }

    // `rdp` is a chain of child classes (outermost first, "default" for the
    // real RDP control's) for a program hosting the RDP control; then `cls`
    // is the host's top-level class and hwnd that top-level window.
    testing::AssertionResult Start(const wchar_t* bits, const wchar_t* kind, const wchar_t* cls, int x, int y, int w,
                                   int h, const wchar_t* rdp = nullptr)
    {
        title = L"ADSIM-" + itest::NewGuid();
        const std::wstring rdpArg = rdp == nullptr ? L"" : std::wstring(L" --rdp \"") + rdp + L"\"";
        const std::wstring args = std::wstring(L"--kind ") + kind + L" --class \"" + cls + L"\" --title " + title +
                                  L" --x " + std::to_wstring(x) + L" --y " + std::to_wstring(y) + L" --w " +
                                  std::to_wstring(w) + L" --h " + std::to_wstring(h) + L" --band " +
                                  std::to_wstring(kBand) + L" --timeout 120" + rdpArg;
        Process::Options o;
        o.workDir = BinDir();
        o.hidden = true;
        p = Process::Start(Bin(std::wstring(L"CursorSim") + bits + L".exe"), args, o);
        const std::wstring t = title;
        const std::wstring c = cls;
        hwnd = itest::WaitFor([&] { return FindWindowW(c.c_str(), t.c_str()); }, 8000);
        if (hwnd == nullptr)
            return testing::AssertionFailure() << "CursorSim window not found";
        return testing::AssertionSuccess();
    }

    int Clicks() const
    {
        wchar_t t[256] = {};
        GetWindowTextW(hwnd, t, 256);
        const wchar_t* i = wcsstr(t, L"CLICKS=");
        if (i == nullptr)
            return 0;
        const wchar_t* digits = i + 7;
        wchar_t* end = nullptr;
        const long n = wcstol(digits, &end, 10);
        return end != digits && *end == L'\0' ? static_cast<int>(n) : 0;
    }

    void Dispose() const { p.kill(); }
};

struct RunOptions {
    std::optional<int> zoom;                  // a fixed zoom (Auto off); empty leaves Auto on, the default
    bool needCursor = true;                   // skip when the desktop shows no mouse cursor
    std::map<std::wstring, std::wstring> env; // added to DeGhoster's environment
    const wchar_t* rdp = nullptr;             // makes the simulator a program hosting the RDP control (see Sim)
    const wchar_t* cls = nullptr;             // the session window's class otherwise (AnyDesk's by default)
};

// One CursorSim + one DeGhoster (tray only, --taskbar) with the given zoom. Everything
// it started is killed when it goes out of scope, also when an assertion ends the test.
struct OverlayRun {
    Sim sim;
    Process dg;
    HWND host = nullptr;
    bool noCursor = false;

    OverlayRun() = default;
    OverlayRun(const OverlayRun&) = delete;
    OverlayRun& operator=(const OverlayRun&) = delete;
    ~OverlayRun()
    {
        dg.killTree();
        for (DWORD pid : itest::ProcessesByName(L"DeGhoster.Helper32.exe"))
            itest::KillPid(pid);
        for (DWORD pid : itest::ProcessesByName(L"DeGhoster.Helper64.exe"))
            itest::KillPid(pid);
        // sim is killed by its own destructor right after this.
    }

    testing::AssertionResult Start(const wchar_t* bits, const wchar_t* kind, const RunOptions& o)
    {
        SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2); // physical pixels, like DeGhoster
        itest::settings::EnsureGlobalEnabled();
        SetDword(L"CursorOverlayAuto", o.zoom.has_value() ? 0 : 1);
        if (o.zoom.has_value())
            SetDword(L"CursorOverlayZoom", *o.zoom);

        const testing::AssertionResult started =
            o.rdp == nullptr ? sim.Start(bits, kind, o.cls ? o.cls : L"ad_win#1", kSimX, kSimY, kSimW, kSimH)
                             : sim.Start(bits, kind, kRdpHostClass, kSimX, kSimY, kSimW, kSimH, o.rdp);
        if (!started)
            return started;
        Process::Options po;
        po.workDir = BinDir();
        po.env = o.env;
        dg = Process::Start(Bin(L"DeGhoster.exe"), L"--taskbar", po);
        host = itest::WaitFor([] { return FindWindowW(kHostClass, nullptr); }, 10000);
        if (host == nullptr)
            return testing::AssertionFailure() << "DeGhoster main window not found";
        if (o.needCursor) {
            MoveInside();
            noCursor = (CursorInfo().flags & kCursorShowing) == 0;
        }
        return testing::AssertionSuccess();
    }

    // Somewhere below the system-cursor band; moves twice so a cursor event
    // is raised even if the cursor already was there.
    Pt MoveInside() const
    {
        const int x = kSimX + kSimW / 2, y = kSimY + kSimH / 2;
        MoveTo(x + 1, y + 1);
        MoveTo(x, y);
        return {x, y};
    }

    // Glides there in small steps like a real mouse instead of one jump: under
    // OpenCppCoverage (a debugger) a single isolated cursor event can go
    // missing, while a real mouse always delivers a stream of them.
    static void MoveTo(int x, int y)
    {
        POINT from{};
        GetCursorPos(&from);
        constexpr int steps = 6;
        for (int i = 1; i <= steps; i++) {
            SetCursorPos(from.x + (x - from.x) * i / steps, from.y + (y - from.y) * i / steps);
            itest::SleepMs(25);
        }
        itest::SleepMs(80);
        SetCursorPos(x + 1, y); // settle: two more events around the final position
        itest::SleepMs(40);
        SetCursorPos(x, y);
        itest::SleepMs(80);
    }

    static testing::AssertionResult WaitOverlay(HWND& ov)
    {
        ov = nullptr;
        const bool ok = Until(
            [&] {
                ov = FindWindowW(kOverlayClass, nullptr);
                return ov != nullptr && Visible(ov);
            },
            6000);
        if (!ok)
            return testing::AssertionFailure() << "the overlay did not appear over the session window";
        itest::SleepMs(150); // let a coalesced last move land
        return testing::AssertionSuccess();
    }
};

// ---- bodies of the theories ----------------------------------------------------

void OverlayShowsTheEnlargedCursorAtTheHotspot(const wchar_t* bits)
{
    OverlayRun run;
    ASSERT_TRUE(run.Start(bits, L"alpha", {.zoom = 300}));
    if (run.noCursor)
        GTEST_SKIP() << kNoCursor;
    const Pt c = run.MoveInside();
    HWND ov = nullptr;
    ASSERT_TRUE(run.WaitOverlay(ov));
    ASSERT_TRUE(RectIs(ov, c.x - 6, c.y - 9, 48, 72)); // 16x24, hotspot (2,3), all x3

    // It follows the mouse.
    run.MoveTo(c.x + 37, c.y + 21);
    ASSERT_TRUE(
        Until([&] { return std::abs(Rect(ov).left - (c.x + 37 - 6)) <= 1 && Rect(ov).top == c.y + 21 - 9; }, 3000))
        << "overlay did not follow: " << Describe(ov);
}

void OverlayHandlesEveryCursorKind(const wchar_t* kind)
{
    OverlayRun run;
    ASSERT_TRUE(run.Start(L"64", kind, {.zoom = 300}));
    if (run.noCursor)
        GTEST_SKIP() << kNoCursor;
    const Pt c = run.MoveInside();
    HWND ov = nullptr;
    ASSERT_TRUE(run.WaitOverlay(ov));
    if (wcscmp(kind, L"mask") == 0) {
        ASSERT_TRUE(RectIs(ov, c.x, c.y, 48, 72)); // 16x24 without alpha, hotspot (0,0)
    } else {
        // 32x32 monochrome with inverting pixels: they really invert the screen,
        // so there is no outline and the canvas keeps its size. The inverting
        // pixels are in a second window over the whole screen.
        ASSERT_TRUE(RectIs(ov, c.x - 48, c.y - 48, 96, 96));
        HWND xorWnd = FindWindowW(kXorClass, nullptr);
        ASSERT_TRUE(Until([&] { return Visible(xorWnd) && CoversVirtualScreen(xorWnd); }, 3000))
            << "no inverting window over the screen: " << Describe(xorWnd);
    }
}

void RdpOverlayShowsOverTheInputWindowOnly(const wchar_t* bits)
{
    OverlayRun run;
    ASSERT_TRUE(run.Start(bits, L"alpha", {.zoom = 300, .rdp = kRdpChain}));
    if (run.noCursor)
        GTEST_SKIP() << kNoCursor;
    Pt c = run.MoveInside();
    HWND ov = nullptr;
    ASSERT_TRUE(run.WaitOverlay(ov));
    ASSERT_TRUE(RectIs(ov, c.x - 6, c.y - 9, 48, 72)); // 16x24, hotspot (2,3), all x3

    // The host's own UI (here the band above the control) is not the session.
    run.MoveTo(kSimX + kSimW / 2, kSimY + kBand / 2);
    ASSERT_TRUE(Until([&] { return !Visible(ov); }, 3000)) << "overlay over the host's own UI";

    const int before = run.sim.Clicks();
    c = run.MoveInside();
    ASSERT_TRUE(Until([&] { return Visible(ov); }, 3000)) << "overlay did not come back";
    ClickAt(c.x, c.y);
    ASSERT_TRUE(Until([&] { return run.sim.Clicks() == before + 1; }, 3000))
        << "the click did not reach the RDP input window under the overlay";
}

void RdpOverlayStaysOffOverAWrongClassChain(const wchar_t* chain)
{
    OverlayRun run;
    ASSERT_TRUE(run.Start(L"64", L"alpha", {.zoom = 300, .rdp = kRdpChain}));
    if (run.noCursor)
        GTEST_SKIP() << kNoCursor;
    run.MoveInside();
    HWND ov = nullptr;
    ASSERT_TRUE(run.WaitOverlay(ov));

    Sim other;
    ASSERT_TRUE(other.Start(L"64", L"alpha", L"RdpHostSimBad", kSimX + kSimW + 20, kSimY, 200, 200, chain));
    run.MoveTo(kSimX + kSimW + 120, kSimY + 120);
    itest::SleepMs(600);
    ASSERT_FALSE(Visible(ov)) << "overlay over the chain " << itest::Narrow(chain);
}

void RailOverlayShowsOverARemoteAppWindow(const wchar_t* bits)
{
    OverlayRun run;
    ASSERT_TRUE(run.Start(bits, L"alpha", {.zoom = 300, .cls = kRailClass}));
    if (run.noCursor)
        GTEST_SKIP() << kNoCursor;
    const Pt c = run.MoveInside();
    HWND ov = nullptr;
    ASSERT_TRUE(run.WaitOverlay(ov));
    ASSERT_TRUE(RectIs(ov, c.x - 6, c.y - 9, 48, 72)); // 16x24, hotspot (2,3), all x3

    const int before = run.sim.Clicks();
    ClickAt(c.x, c.y);
    ASSERT_TRUE(Until([&] { return run.sim.Clicks() == before + 1; }, 3000))
        << "the click did not reach the RemoteApp window under the overlay";
}

void SettingsWindowOpensInEveryLayout(const wchar_t* lang, const wchar_t* theme)
{
    OverlayRun run;
    ASSERT_TRUE(run.Start(
        L"64", L"alpha",
        {.zoom = 250, .needCursor = false, .env = {{L"DEGHOSTER_UILANG", lang}, {L"DEGHOSTER_FORCE_THEME", theme}}}));
    PostMessageW(run.host, kWmCommand, kIdcSettings, 0);
    HWND settings = itest::WaitFor([] { return FindWindowW(kSettingsClass, nullptr); }, 5000);
    ASSERT_TRUE(settings != nullptr) << "the settings window did not open";
    ASSERT_TRUE(Width(settings) > 200) << "the settings window has no size";
    // FindWindow can see the window while it still creates its controls.
    HWND zoom = nullptr;
    ASSERT_TRUE(
        Until([&] { return (zoom = GetDlgItem(settings, kIdcCursorZoom)) != nullptr && IsWindowEnabled(zoom); }, 5000))
        << "the zoom slider did not appear";
    SendMessageW(zoom, kWmKeyDown, kVkEnd, 0);
    ASSERT_EQ(600, Dword(L"CursorOverlayZoom"));
    PostMessageW(settings, kWmCommand, kIdCancel, 0);
    ASSERT_TRUE(Until([] { return FindWindowW(kSettingsClass, nullptr) == nullptr; }, 3000))
        << "the settings window did not close";
}

} // namespace

// ---- AnyDesk ------------------------------------------------------------------------

TEST(CursorOverlayInteractive, Overlay_shows_the_enlarged_cursor_at_the_hotspot_64)
{
    OverlayShowsTheEnlargedCursorAtTheHotspot(L"64");
}

TEST(CursorOverlayInteractive, Overlay_shows_the_enlarged_cursor_at_the_hotspot_32)
{
    OverlayShowsTheEnlargedCursorAtTheHotspot(L"32"); // the real AnyDesk client is a 32-bit process
}

TEST(CursorOverlayInteractive, Overlay_handles_every_cursor_kind_mask)
{
    OverlayHandlesEveryCursorKind(L"mask");
}

TEST(CursorOverlayInteractive, Overlay_handles_every_cursor_kind_mono)
{
    OverlayHandlesEveryCursorKind(L"mono");
}

TEST(CursorOverlayInteractive, Inverting_pixels_get_a_window_left_out_of_screen_captures)
{
    OverlayRun run;
    ASSERT_TRUE(run.Start(L"64", L"alpha", {.zoom = 300}));
    if (run.noCursor)
        GTEST_SKIP() << kNoCursor;
    run.MoveInside();
    HWND ov = nullptr;
    ASSERT_TRUE(run.WaitOverlay(ov));
    HWND xorWnd = FindWindowW(kXorClass, nullptr);
    ASSERT_TRUE(xorWnd != nullptr) << "this Windows has no window for inverting pixels";
    ASSERT_EQ(kWdaExcludeFromCapture, DisplayAffinity(xorWnd)); // it must never read itself
    ASSERT_EQ(kWdaNone, DisplayAffinity(ov));                   // the overlay itself is captured normally
    ASSERT_FALSE(Visible(xorWnd)) << "an alpha cursor has no inverting pixels to show";

    Sim mono;
    ASSERT_TRUE(mono.Start(L"64", L"mono", L"ad_win#2", kSimX + kSimW + 20, kSimY, 200, 200));
    run.MoveTo(kSimX + kSimW + 120, kSimY + 120);
    ASSERT_TRUE(Until([&] { return Visible(ov) && Visible(xorWnd); }, 3000))
        << "an inverting cursor did not show its inverting window";

    // It covers the whole screen and stays put while the mouse moves, also fast:
    // only its picture follows. A resting mouse keeps it (the refresh timer).
    ASSERT_TRUE(CoversVirtualScreen(xorWnd)) << Describe(xorWnd);
    for (int i = 0; i < 40; i++) {
        SetCursorPos(kSimX + kSimW + 30 + (i * 37) % 140, kSimY + 30 + (i * 53) % 140);
        itest::SleepMs(5);
        ASSERT_TRUE(CoversVirtualScreen(xorWnd)) << "the inverting window moved: " << Describe(xorWnd);
    }
    run.MoveTo(kSimX + kSimW + 90, kSimY + 150);
    ASSERT_TRUE(Until([&] { return Visible(xorWnd) && Rect(ov).left == kSimX + kSimW + 90 - 48; }, 3000))
        << "the overlay did not follow the mouse: " << Describe(ov);
    ASSERT_TRUE(CoversVirtualScreen(xorWnd)) << Describe(xorWnd);
    itest::SleepMs(300);
    ASSERT_TRUE(Visible(xorWnd)) << "the inverting window vanished under a resting mouse";

    // Back on a cursor without inverting pixels, and on a system cursor: gone.
    run.MoveInside();
    ASSERT_TRUE(Until([&] { return Visible(ov) && !Visible(xorWnd); }, 3000))
        << "the inverting window stayed over an ordinary cursor";
    run.MoveTo(kSimX + kSimW + 120, kSimY + 120);
    ASSERT_TRUE(Until([&] { return Visible(xorWnd); }, 3000)) << "the inverting window did not come back";
    run.MoveTo(kSimX + kSimW / 2, kSimY + kBand / 2);
    ASSERT_TRUE(Until([&] { return !Visible(ov) && !Visible(xorWnd); }, 3000))
        << "the inverting window stayed when the overlay was hidden";
}

TEST(CursorOverlayInteractive, Overlay_stays_off_over_system_cursors_other_windows_and_outside)
{
    OverlayRun run;
    ASSERT_TRUE(run.Start(L"64", L"alpha", {.zoom = 300}));
    if (run.noCursor)
        GTEST_SKIP() << kNoCursor;
    run.MoveInside();
    HWND ov = nullptr;
    ASSERT_TRUE(run.WaitOverlay(ov));

    // AnyDesk's own UI (title bar, tabs) uses system cursors.
    run.MoveTo(kSimX + kSimW / 2, kSimY + kBand / 2);
    ASSERT_TRUE(Until([&] { return !Visible(ov); }, 3000)) << "overlay over a system cursor";

    run.MoveInside();
    ASSERT_TRUE(Until([&] { return Visible(ov); }, 3000)) << "overlay did not come back";

    // Outside the AnyDesk window: over another program's own UI. A window of
    // this test's, so a real remote session on the desktop cannot be there.
    Sim other;
    ASSERT_TRUE(other.Start(L"64", L"alpha", L"NotAnyDesk#1", kSimX + kSimW + 20, kSimY, 200, 200));
    run.MoveTo(kSimX + kSimW + 120, kSimY + kBand / 2);
    ASSERT_TRUE(Until([&] { return !Visible(ov); }, 3000)) << "overlay outside AnyDesk";

    // A window with the same custom cursors but another class is not AnyDesk.
    run.MoveInside();
    ASSERT_TRUE(Until([&] { return Visible(ov); }, 3000)) << "overlay did not come back";
    run.MoveTo(kSimX + kSimW + 120, kSimY + 120);
    itest::SleepMs(600);
    ASSERT_FALSE(Visible(ov)) << "overlay over a window that is not AnyDesk";
}

TEST(CursorOverlayInteractive, Rapid_shape_changes_keep_the_host_responsive)
{
    OverlayRun run;
    ASSERT_TRUE(run.Start(L"64", L"switch", {.zoom = 300}));
    if (run.noCursor)
        GTEST_SKIP() << kNoCursor;
    run.MoveInside();
    HWND ov = nullptr;
    ASSERT_TRUE(run.WaitOverlay(ov));

    // CursorSim swaps two cursors every 25 ms: every change is a re-render.
    const ULONGLONG start = GetTickCount64();
    while (GetTickCount64() - start < 2000) {
        DWORD_PTR result = 0;
        ASSERT_TRUE(SendMessageTimeoutW(run.host, kWmNull, 0, 0, SMTO_ABORTIFHUNG, 500, &result) != 0)
            << "DeGhoster stopped answering during rapid shape changes";
        itest::SleepMs(100);
    }
    ASSERT_TRUE(Visible(ov)) << "overlay vanished during rapid shape changes";
    ASSERT_EQ(48, Width(ov));
}

TEST(CursorOverlayInteractive, Global_switch_and_settings_window_control_the_overlay)
{
    OverlayRun run;
    ASSERT_TRUE(run.Start(L"64", L"alpha", {.zoom = 300}));
    if (run.noCursor)
        GTEST_SKIP() << kNoCursor;
    run.MoveInside();
    HWND ov = nullptr;
    ASSERT_TRUE(run.WaitOverlay(ov));

    // Global switch off hides it; on again brings it back on the next move.
    PostMessageW(run.host, kWmCommand, kIdcPower, 0);
    ASSERT_TRUE(Until([&] { return !Visible(ov); }, 3000)) << "global off kept the overlay";
    PostMessageW(run.host, kWmCommand, kIdcPower, 0);
    run.MoveInside();
    ASSERT_TRUE(Until([&] { return Visible(ov); }, 3000)) << "global on did not restore it";

    // Settings window: single instance, the slider applies live.
    PostMessageW(run.host, kWmCommand, kIdcSettings, 0);
    HWND settings = itest::WaitFor([] { return FindWindowW(kSettingsClass, nullptr); }, 5000);
    ASSERT_TRUE(settings != nullptr) << "the settings window did not open";
    PostMessageW(run.host, kWmCommand, kIdcSettings, 0);
    itest::SleepMs(300);
    ASSERT_EQ(settings, FindWindowW(kSettingsClass, nullptr));
    ASSERT_EQ(nullptr, FindWindowExW(nullptr, settings, kSettingsClass, nullptr));

    HWND zoom = GetDlgItem(settings, kIdcCursorZoom);
    SendMessageW(zoom, kWmKeyDown, kVkEnd, 0);
    ASSERT_EQ(600, Dword(L"CursorOverlayZoom"));
    const Pt c = run.MoveInside();
    HWND ov2 = nullptr;
    ASSERT_TRUE(run.WaitOverlay(ov2));
    ASSERT_TRUE(RectIs(ov2, c.x - 12, c.y - 18, 96, 144));
    SendMessageW(zoom, kWmKeyDown, kVkHome, 0);
    ASSERT_EQ(100, Dword(L"CursorOverlayZoom"));
    ASSERT_TRUE(Until([&] { return Width(ov2) == 16; }, 3000)) << "the zoom did not apply live: " << Describe(ov2);

    PostMessageW(settings, kWmCommand, kIdCancel, 0);
    ASSERT_TRUE(Until([] { return FindWindowW(kSettingsClass, nullptr) == nullptr; }, 3000))
        << "Esc did not close the settings window";
}

TEST(CursorOverlayInteractive, Auto_sizes_the_cursor_like_the_local_arrow_and_can_be_switched_off)
{
    OverlayRun run;
    ASSERT_TRUE(run.Start(L"64", L"alpha", {.zoom = std::nullopt})); // Auto on
    if (run.noCursor)
        GTEST_SKIP() << kNoCursor;
    const Pt c = run.MoveInside();
    HWND ov = nullptr;
    ASSERT_TRUE(run.WaitOverlay(ov));

    // The only picture shown is the reference, so it is made about as tall as
    // the local arrow (the zoom sits on a 10 % grid and within 100-600 %).
    const int target = std::clamp(LocalArrowHeight(MonitorDpi(c.x, c.y)), 24, 24 * 6);
    ASSERT_TRUE(Until([&] { return std::abs(Height(ov) - target) <= std::max(3, target / 10); }, 3000))
        << "expected about " << target << " px (the local arrow), got " << Describe(ov);
    ASSERT_NEAR(Height(ov) * 2 / 3, Width(ov), 2.0); // 16x24 keeps its aspect

    // Auto off in the settings window: the fixed zoom (100 %) applies live.
    SetDword(L"CursorOverlayZoom", 100);
    PostMessageW(run.host, kWmCommand, kIdcSettings, 0);
    HWND settings = itest::WaitFor([] { return FindWindowW(kSettingsClass, nullptr); }, 5000);
    ASSERT_TRUE(settings != nullptr) << "the settings window did not open";
    HWND autoSw = GetDlgItem(settings, kIdcCursorAuto), zoomSl = GetDlgItem(settings, kIdcCursorZoom);
    ASSERT_FALSE(IsWindowEnabled(zoomSl)) << "the fixed zoom is not greyed out while Auto is on";
    SendMessageW(autoSw, kWmKeyDown, kVkSpace, 0);
    ASSERT_EQ(0, Dword(L"CursorOverlayAuto"));
    ASSERT_TRUE(IsWindowEnabled(zoomSl)) << "switching Auto off did not enable the fixed zoom";
    SendMessageW(zoomSl, kWmKeyDown, kVkHome, 0); // 100 %
    run.MoveInside();
    ASSERT_TRUE(RectIs(ov, c.x - 2, c.y - 3, 16, 24));
    PostMessageW(settings, kWmCommand, kIdCancel, 0);
}

TEST(CursorOverlayInteractive, AnyDesk_windows_share_their_programs_switch)
{
    OverlayRun run;
    ASSERT_TRUE(run.Start(L"64", L"alpha", {.zoom = 300}));
    if (run.noCursor)
        GTEST_SKIP() << kNoCursor;
    Sim second;
    ASSERT_TRUE(second.Start(L"64", L"alpha", L"ad_win#2", kSimX + kSimW + 20, kSimY, 200, 200));
    run.MoveInside();
    HWND ov = nullptr;
    ASSERT_TRUE(run.WaitOverlay(ov));
    const std::wstring program = L"\\CursorSim64.exe";

    // What a click on the first window's eye in the status list posts.
    PostMessageW(run.host, kWmEyeToggle, reinterpret_cast<WPARAM>(run.sim.hwnd), 0);
    ASSERT_TRUE(Until([&] { return !Visible(ov); }, 3000)) << "switching the window off kept the overlay";
    ASSERT_TRUE(Until([&] { return AnyDisabledEndsWith(program); }, 3000))
        << "the opt-out was not stored as the program's path";
    for (const auto& k : DisabledKeys())
        ASSERT_EQ(std::wstring::npos, k.find(L'|')) << itest::Narrow(k);
    run.MoveInside();
    itest::SleepMs(400);
    ASSERT_FALSE(Visible(ov)) << "the overlay came back over a window that is switched off";

    // The second window of the same program is switched off with it.
    run.MoveTo(kSimX + kSimW + 120, kSimY + 120);
    itest::SleepMs(400);
    ASSERT_FALSE(Visible(ov)) << "the other window of the program still got an overlay";

    // Switching on through the second window's eye brings both back.
    PostMessageW(run.host, kWmEyeToggle, reinterpret_cast<WPARAM>(second.hwnd), 0);
    ASSERT_TRUE(Until([&] { return Visible(ov); }, 3000))
        << "switching the program on through its other window did not bring the overlay back";
    run.MoveInside();
    ASSERT_TRUE(Until([&] { return Visible(ov); }, 3000)) << "the first window stayed switched off";
    ASSERT_FALSE(AnyDisabledEndsWith(program)) << "the opt-out was not removed";
}

TEST(CursorOverlay, AnyDesk_windows_are_listed_and_counted)
{
    OverlayRun run;
    ASSERT_TRUE(run.Start(L"64", L"alpha", {.zoom = 300, .needCursor = false}));
    ASSERT_TRUE(Until([&] { return Count(run.host) >= 1; }, 5000)) << "the AnyDesk window was not counted";
    // The title updates window by window while the startup scan runs (and a
    // developer machine has windows of its own), so wait until it settles.
    const int with = StableCount(run.host);

    // A selected row stays selected when the list is rebuilt for a new window.
    HWND list = GetDlgItem(run.host, kIdcList);
    SendMessageW(list, kWmKeyDown, kVkHome, 0);
    ASSERT_TRUE(Selected(list) == 0) << "the first row could not be selected";

    {
        Sim second;
        ASSERT_TRUE(second.Start(L"64", L"alpha", L"ad_win#2", kSimX + kSimW + 20, kSimY, 200, 200));
        ASSERT_TRUE(Until([&] { return Count(run.host) == with + 1; }, 5000))
            << "a second AnyDesk window was not counted as a window of its own";
        ASSERT_TRUE(Selected(list) >= 0) << "the rebuilt list lost the selection";
    }
    ASSERT_TRUE(Until([&] { return Count(run.host) == with; }, 5000))
        << "a closed AnyDesk window was not dropped from the count (" << with << " -> " << Count(run.host) << ")";
    ASSERT_TRUE(static_cast<int>(SendMessageW(GetDlgItem(run.host, kIdcList), kLvmGetItemCount, 0, 0)) == with)
        << "the list does not show every counted window";
}

// ---- RDP control (mstsc, WSLg, connection managers) ---------------------------

TEST(CursorOverlayInteractive, Rdp_overlay_shows_over_the_input_window_only_64)
{
    RdpOverlayShowsOverTheInputWindowOnly(L"64");
}

TEST(CursorOverlayInteractive, Rdp_overlay_shows_over_the_input_window_only_32)
{
    RdpOverlayShowsOverTheInputWindowOnly(L"32");
}

TEST(CursorOverlayInteractive, Rdp_overlay_stays_off_over_a_wrong_class_chain_wrong_order)
{
    // the classes in another order
    RdpOverlayStaysOffOverAWrongClassChain(L"UIContainerClass,UIMainClass,IHWindowClass");
}

TEST(CursorOverlayInteractive, Rdp_overlay_stays_off_over_a_wrong_class_chain_no_container)
{
    RdpOverlayStaysOffOverAWrongClassChain(L"UIMainClass,IHWindowClass"); // no container
}

TEST(CursorOverlayInteractive, Rdp_overlay_stays_off_over_a_wrong_class_chain_wrong_grandparent)
{
    RdpOverlayStaysOffOverAWrongClassChain(L"TscShellAxHostClass,UIContainerClass,IHWindowClass"); // wrong grandparent
}

TEST(CursorOverlayInteractive, Rdp_and_AnyDesk_are_switched_independently)
{
    // Two programs: AnyDesk is CursorSim64.exe, the RDP host CursorSim32.exe.
    OverlayRun run;
    ASSERT_TRUE(run.Start(L"64", L"alpha", {.zoom = 300}));
    if (run.noCursor)
        GTEST_SKIP() << kNoCursor;
    Sim rdp;
    ASSERT_TRUE(rdp.Start(L"32", L"alpha", kRdpHostClass, kSimX + kSimW + 20, kSimY, 200, 200, kRdpChain));
    const Pt inRdp{kSimX + kSimW + 120, kSimY + 120};
    run.MoveTo(inRdp.x, inRdp.y);
    HWND ov = nullptr;
    ASSERT_TRUE(run.WaitOverlay(ov));

    PostMessageW(run.host, kWmEyeToggle, reinterpret_cast<WPARAM>(rdp.hwnd), 0);
    ASSERT_TRUE(Until([&] { return !Visible(ov); }, 3000)) << "switching RDP off kept the overlay";
    ASSERT_TRUE(Until([] { return AnyDisabledEndsWith(L"\\CursorSim32.exe"); }, 3000))
        << "the RDP host's program was not switched off";
    run.MoveInside();
    ASSERT_TRUE(Until([&] { return Visible(ov); }, 3000)) << "switching RDP off also switched AnyDesk off";
    run.MoveTo(inRdp.x, inRdp.y);
    itest::SleepMs(400);
    ASSERT_FALSE(Visible(ov)) << "the overlay came back over the switched-off RDP window";

    PostMessageW(run.host, kWmEyeToggle, reinterpret_cast<WPARAM>(rdp.hwnd), 0);
    run.MoveTo(inRdp.x + 5, inRdp.y);
    ASSERT_TRUE(Until([&] { return Visible(ov); }, 3000)) << "switching RDP on did not bring it back";
}

TEST(CursorOverlayInteractive, Rdp_animated_cursor_is_followed_frame_by_frame)
{
    // 20 frames of 16x20 .. 16x39, each its own cursor handle, every 50 ms:
    // how the RDP client delivers an animated cursor.
    OverlayRun run;
    ASSERT_TRUE(run.Start(L"64", L"anim", {.zoom = 100, .rdp = kRdpChain}));
    if (run.noCursor)
        GTEST_SKIP() << kNoCursor;
    const Pt c = run.MoveInside();
    HWND ov = nullptr;
    ASSERT_TRUE(run.WaitOverlay(ov));
    std::set<int> heights;
    const ULONGLONG start = GetTickCount64();
    while (GetTickCount64() - start < 2500 && heights.size() < 20) {
        // Only while the mouse is still where the test put it: someone using the
        // machine meanwhile would measure another window's cursor.
        POINT now{};
        GetCursorPos(&now);
        if (now.x == c.x && now.y == c.y && Visible(ov))
            heights.insert(Height(ov));
        itest::SleepMs(5);
    }
    ASSERT_TRUE(heights.size() >= 15) << "the overlay followed only " << heights.size() << " of 20 frames";
    for (int h : heights) {
        EXPECT_GE(h, 20);
        EXPECT_LE(h, 39);
    }
}

TEST(CursorOverlay, Rdp_windows_are_listed_and_counted)
{
    OverlayRun run;
    ASSERT_TRUE(run.Start(L"64", L"alpha", {.zoom = 300, .needCursor = false, .rdp = kRdpChain}));
    ASSERT_TRUE(Until([&] { return Count(run.host) >= 1; }, 5000)) << "the RDP window was not counted";
    const int with = StableCount(run.host);

    {
        Sim second;
        ASSERT_TRUE(second.Start(L"32", L"alpha", kRdpHostClass, kSimX + kSimW + 20, kSimY, 200, 200, kRdpChain));
        ASSERT_TRUE(Until([&] { return Count(run.host) == with + 1; }, 5000))
            << "a second RDP window was not counted as a window of its own";
    }
    ASSERT_TRUE(Until([&] { return Count(run.host) == with; }, 5000))
        << "a closed RDP window was not dropped from the count (" << with << " -> " << Count(run.host) << ")";

    // A window with the classes in the wrong order is not counted.
    {
        Sim bad;
        ASSERT_TRUE(bad.Start(L"64", L"alpha", L"RdpHostSimBad", kSimX + kSimW + 20, kSimY, 200, 200,
                              L"UIContainerClass,UIMainClass,IHWindowClass"));
        itest::SleepMs(1500);
        ASSERT_EQ(with, Count(run.host));
    }
}

// ---- RemoteApp windows (WSLg) ---------------------------------------------------

TEST(CursorOverlayInteractive, Rail_overlay_shows_over_a_RemoteApp_window_64)
{
    RailOverlayShowsOverARemoteAppWindow(L"64");
}

TEST(CursorOverlayInteractive, Rail_overlay_shows_over_a_RemoteApp_window_32)
{
    RailOverlayShowsOverARemoteAppWindow(L"32");
}

TEST(CursorOverlay, Rail_windows_are_listed_and_counted)
{
    OverlayRun run;
    ASSERT_TRUE(run.Start(L"64", L"alpha", {.zoom = 300, .needCursor = false, .cls = kRailClass}));
    ASSERT_TRUE(Until([&] { return Count(run.host) >= 1; }, 5000)) << "the RemoteApp window was not counted";
    const int with = StableCount(run.host);

    {
        Sim second;
        ASSERT_TRUE(second.Start(L"32", L"alpha", kRailClass, kSimX + kSimW + 20, kSimY, 200, 200));
        ASSERT_TRUE(Until([&] { return Count(run.host) == with + 1; }, 5000))
            << "a second RemoteApp window was not counted as a window of its own";
    }
    ASSERT_TRUE(Until([&] { return Count(run.host) == with; }, 5000))
        << "a closed RemoteApp window was not dropped from the count (" << with << " -> " << Count(run.host) << ")";
}

TEST(CursorOverlayInteractive, Auto_zoom_forgets_closed_windows)
{
    // Auto keeps a zoom per session window; a closed one is dropped when the
    // cursor reaches a new window.
    OverlayRun run;
    ASSERT_TRUE(run.Start(L"64", L"alpha", {.zoom = std::nullopt}));
    if (run.noCursor)
        GTEST_SKIP() << kNoCursor;
    Sim rdp;
    ASSERT_TRUE(rdp.Start(L"32", L"alpha", kRdpHostClass, kSimX + kSimW + 20, kSimY, 200, 200, kRdpChain));
    run.MoveInside();
    HWND ov = nullptr;
    ASSERT_TRUE(run.WaitOverlay(ov));
    run.sim.Dispose();
    ASSERT_TRUE(run.sim.p.wait(5000)) << "the first session window did not close";
    run.MoveTo(kSimX + kSimW + 120, kSimY + 120);
    ASSERT_TRUE(Until([&] { return Visible(ov); }, 3000))
        << "the overlay did not follow onto the second session window";
}

// ---- session, clicks, quit ------------------------------------------------------

TEST(CursorOverlayInteractive, Session_lock_hides_the_overlay_until_unlock)
{
    OverlayRun run;
    ASSERT_TRUE(run.Start(L"64", L"alpha", {.zoom = 300}));
    if (run.noCursor)
        GTEST_SKIP() << kNoCursor;
    run.MoveInside();
    HWND ov = nullptr;
    ASSERT_TRUE(run.WaitOverlay(ov));

    // What WTSRegisterSessionNotification delivers around the lock screen.
    PostMessageW(run.host, kWmWtsSessionChange, kWtsSessionLock, 0);
    ASSERT_TRUE(Until([&] { return !Visible(ov); }, 3000)) << "lock kept the overlay";
    run.MoveInside();
    itest::SleepMs(400);
    ASSERT_FALSE(Visible(ov)) << "the overlay came back while the session is locked";

    PostMessageW(run.host, kWmWtsSessionChange, kWtsSessionUnlock, 0);
    run.MoveInside();
    ASSERT_TRUE(Until([&] { return Visible(ov); }, 3000)) << "unlock did not bring it back";

    PostMessageW(run.host, kWmCommand, 9999, 0); // an unknown command is ignored
    itest::SleepMs(200);
    ASSERT_FALSE(run.dg.exited()) << "DeGhoster exited on an unknown command";
}

TEST(CursorOverlayInteractive, Clicks_pass_through_the_overlay)
{
    OverlayRun run;
    ASSERT_TRUE(run.Start(L"64", L"alpha", {.zoom = 400}));
    if (run.noCursor)
        GTEST_SKIP() << kNoCursor;
    const Pt c = run.MoveInside();
    HWND ov = nullptr;
    ASSERT_TRUE(run.WaitOverlay(ov));
    const int before = run.sim.Clicks();
    ClickAt(c.x, c.y);
    ASSERT_TRUE(Until([&] { return run.sim.Clicks() == before + 1; }, 3000))
        << "the click did not reach the AnyDesk window under the overlay";
}

TEST(CursorOverlayInteractive, Quit_removes_the_overlay_and_restores_the_cursor)
{
    OverlayRun run;
    ASSERT_TRUE(run.Start(L"64", L"alpha", {.zoom = 300}));
    if (run.noCursor)
        GTEST_SKIP() << kNoCursor;
    run.MoveInside();
    HWND ov = nullptr;
    ASSERT_TRUE(run.WaitOverlay(ov));

    // Started without the settings root, like the plain process start it replaces.
    Process::Options qo;
    qo.settingsRoot = false;
    const Process quit = Process::Start(Bin(L"DeGhoster.exe"), L"--quit", qo);
    ASSERT_TRUE(static_cast<bool>(quit)) << "the quit switch did not start";
    ASSERT_TRUE(quit.wait(40000)) << "the quit switch did not return";
    ASSERT_TRUE(run.dg.wait(10000)) << "DeGhoster did not exit";
    ASSERT_EQ(nullptr, FindWindowW(kOverlayClass, nullptr));
    ASSERT_TRUE((CursorInfo().flags & kCursorShowing) != 0) << "the cursor was left hidden";
}

// ---- first start, settings window ---------------------------------------------------

TEST(CursorOverlay, First_start_stores_the_monitor_scaling_as_zoom)
{
    itest::settings::EnsureGlobalEnabled();
    DeleteValue(L"CursorOverlayZoom");
    OverlayRun run;
    ASSERT_TRUE(run.Start(L"64", L"alpha", {.zoom = std::nullopt, .needCursor = false}));
    ASSERT_TRUE(Until([] { return Dword(L"CursorOverlayZoom") >= 100; }, 5000)) << "no zoom was stored on first start";
    const int z = Dword(L"CursorOverlayZoom");
    ASSERT_GE(z, 100);
    ASSERT_LE(z, 600);
    ASSERT_EQ(0, z % 10);
}

TEST(CursorOverlay, Settings_window_opens_in_every_layout_ar_SA_dark)
{
    SettingsWindowOpensInEveryLayout(L"ar-SA", L"dark");
}

TEST(CursorOverlay, Settings_window_opens_in_every_layout_de_DE_light)
{
    SettingsWindowOpensInEveryLayout(L"de-DE", L"light");
}
