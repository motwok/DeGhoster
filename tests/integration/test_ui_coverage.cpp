// Copyright (c) Emmo Emminghaus. SPDX-License-Identifier: AGPL-3.0-or-later
#include "support.h"

// The main window, the About window, the list and the tray menu, driven from outside so
// their paint, hover, click and menu paths run in the real program.

using namespace itest;

namespace {

constexpr wchar_t kGhostClass[] = L"Chrome_WidgetWin_1";
constexpr wchar_t kHostClass[] = L"DeGhosterMainWindow";
constexpr wchar_t kInfoClass[] = L"DeGhosterInfoWindow";
constexpr wchar_t kMenuClass[] = L"#32768";
constexpr UINT kWmTray = WM_APP + 0x40;
constexpr int kIdcList = 1001, kIdcPower = 1002, kIdcInfo = 1003, kIdcExit = 1004;
constexpr UINT kLvmGetHeader = 0x101F; // LVM_GETHEADER (LVM_FIRST + 31)
constexpr int kWindowEntry = 3;        // tray menu position of the test's ghost (sorts first)
constexpr DWORD kPollMs = 150;

// Runs `f` when the scope ends, also when an assertion has returned early.
template <class F> struct ScopeExit {
    F f;
    ~ScopeExit() { f(); }
};
template <class F> ScopeExit(F) -> ScopeExit<F>;

void Key(BYTE vk)
{
    keybd_event(vk, 0, 0, 0);
    keybd_event(vk, 0, KEYEVENTF_KEYUP, 0);
}

void LeftClick()
{
    mouse_event(MOUSEEVENTF_LEFTDOWN, 0, 0, 0, 0);
    mouse_event(MOUSEEVENTF_LEFTUP, 0, 0, 0, 0);
}

// The open tray menu: the visible menu window of DeGhoster's process.
HWND TrayMenu(const Process& dg)
{
    HWND m = nullptr;
    while ((m = FindWindowExW(nullptr, m, kMenuClass, nullptr)) != nullptr) {
        DWORD pid = 0;
        if (IsWindowVisible(m) && GetWindowThreadProcessId(m, &pid) != 0 && pid == dg.id())
            return m;
    }
    return nullptr;
}

// Attaching to the foreground thread's input queue is the documented way to
// hand the foreground to another window; a bare SetForegroundWindow from a
// background process is refused.
bool ForceForeground(HWND hwnd)
{
    for (int attempt = 0; attempt < 3; attempt++) {
        HWND fg = GetForegroundWindow();
        if (fg == hwnd)
            return true;
        const DWORD fgThread = GetWindowThreadProcessId(fg, nullptr);
        const DWORD ours = GetCurrentThreadId();
        const bool attached = fgThread != 0 && fgThread != ours && AttachThreadInput(ours, fgThread, TRUE);
        SetForegroundWindow(hwnd);
        BringWindowToTop(hwnd);
        if (attached)
            AttachThreadInput(ours, fgThread, FALSE);
        SleepMs(300);
        if (GetForegroundWindow() == hwnd)
            return true;
    }
    return GetForegroundWindow() == hwnd;
}

// A GhostSim window cloaked by a running DeGhoster. Cleans both up when it goes, also
// after a failed assertion: DeGhoster with everything it started, the helpers, the simulator.
struct Session {
    Process dg;
    Process sim;
    HWND ghost = nullptr;
    HWND host = nullptr;

    Session() = default;
    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;
    ~Session()
    {
        if (!dg.exited())
            dg.killTree();
        for (const wchar_t* n : {L"DeGhoster.Helper32.exe", L"DeGhoster.Helper64.exe"})
            for (DWORD pid : ProcessesByName(n))
                KillPid(pid);
        if (!sim.exited())
            sim.kill();
    }
};

void StartWithGhost(Session& s, const std::wstring& bits, const std::map<std::wstring, std::wstring>& env,
                    const std::wstring& dgArgs = L"")
{
    settings::EnsureGlobalEnabled();
    // "!" sorts before digits and letters, so this ghost is the first list row
    // even when the machine has windows of its own listed (a real AnyDesk
    // session, "1 234 567 890 - AnyDesk", would otherwise come first).
    const std::wstring title = L"!DGHUI-" + NewGuid();
    s.sim = Process::Start(Bin(L"GhostSim" + bits + L".exe"), L"--title \"" + title + L"\" --timeout 90");
    ASSERT_TRUE(static_cast<bool>(s.sim)) << "ghost simulator did not start";
    s.ghost = WaitFor([&] { return FindWindowExW(nullptr, nullptr, kGhostClass, title.c_str()); }, 8000);
    ASSERT_TRUE(s.ghost != nullptr) << "ghost window not found";
    Process::Options o;
    o.env = env;
    s.dg = Process::Start(Bin(L"DeGhoster.exe"), dgArgs, o);
    ASSERT_TRUE(static_cast<bool>(s.dg)) << "DeGhoster did not start";
    const HWND ghost = s.ghost;
    ASSERT_TRUE(WaitUntil([ghost] { return Cloaked(ghost) != 0; }, 20000, kPollMs)) << "window was not cloaked";
    s.host = WaitFor([] { return FindWindowExW(nullptr, nullptr, kHostClass, nullptr); }, 5000);
    ASSERT_TRUE(s.host != nullptr) << "DeGhoster main window not found";
}

} // namespace

TEST(UiCoverage, Info_window_power_toggle_and_quit)
{
    Session s;
    ASSERT_NO_FATAL_FAILURE(StartWithGhost(s, L"64", {}));
    const HWND host = s.host;

    PostMessageW(host, WM_COMMAND, (WPARAM)kIdcInfo, 0);
    HWND info = WaitFor([] { return FindWindowExW(nullptr, nullptr, kInfoClass, nullptr); }, 5000);
    ASSERT_TRUE(info != nullptr) << "About window did not open";
    SleepMs(400); // let it paint
    PostMessageW(info, WM_CLOSE, 0, 0);

    PostMessageW(host, WM_COMMAND, (WPARAM)kIdcPower, 0);
    SleepMs(300);
    PostMessageW(host, WM_COMMAND, (WPARAM)kIdcPower, 0);
    SleepMs(300);

    for (int id : {kIdcPower, kIdcInfo, kIdcExit}) {
        HWND btn = GetDlgItem(host, id);
        if (btn != nullptr) {
            PostMessageW(btn, WM_MOUSEMOVE, 0, (LPARAM)0x00050005);
            SleepMs(80);
            PostMessageW(btn, WM_MOUSELEAVE, 0, 0);
        }
    }
    SleepMs(200);

    // Close via the window's X -> hides back to the tray (does not quit).
    PostMessageW(host, WM_CLOSE, 0, 0);
    SleepMs(300);

    PostMessageW(host, WM_COMMAND, (WPARAM)kIdcExit, 0);
    ASSERT_TRUE(s.dg.wait(10000)) << "DeGhoster did not quit";
}

TEST(UiCoverage, Rtl_ui_language_paints)
{
    // ar-SA forces the RTL path (Loc::isRtl, WS_EX_LAYOUTRTL, upright glyphs).
    Session s;
    ASSERT_NO_FATAL_FAILURE(StartWithGhost(s, L"64", {{L"DEGHOSTER_UILANG", L"ar-SA"}}));
    PostMessageW(s.host, WM_COMMAND, (WPARAM)kIdcInfo, 0);
    SleepMs(500);
    PostMessageW(s.host, WM_COMMAND, (WPARAM)kIdcExit, 0);
    ASSERT_TRUE(s.dg.wait(10000)) << "DeGhoster (RTL) did not quit";
}

TEST(UiCoverage, List_eye_click_toggles_a_window)
{
    Session s;
    ASSERT_NO_FATAL_FAILURE(StartWithGhost(s, L"64", {}));
    HWND list = GetDlgItem(s.host, kIdcList);
    ASSERT_TRUE(list != nullptr) << "list view not found";
    SetForegroundWindow(s.host);
    SleepMs(250);
    RECT r{};
    GetWindowRect(list, &r);

    // Row 0 starts just below the column header. Query the list's header and
    // use its bottom edge so the click lands on the first row whether or not
    // the header is visible (it has ~0 height under LVS_NOCOLUMNHEADER).
    LONG rowTop = r.top;
    HWND header = (HWND)SendMessageW(list, kLvmGetHeader, 0, 0);
    RECT hr{};
    if (header != nullptr && GetWindowRect(header, &hr) && hr.bottom > r.top && hr.bottom < r.bottom)
        rowTop = hr.bottom;

    // Eye cell = rightmost column, first row. A REAL click (mouse_event at
    // the cursor) is needed; a posted WM_LBUTTON* does not reach the
    // control the same way. ONE click has to be enough, including when the
    // window is not in front - the list swallows the click that activates
    // it, which is why the eye is driven from the raw button messages
    // instead of NM_CLICK. Do not paper over a second click here again.
    auto clickEye = [&] {
        SetCursorPos(r.right - 26, rowTop + 15);
        SleepMs(60);
        LeftClick();
    };
    clickEye();
    const HWND ghost = s.ghost;
    ASSERT_TRUE(WaitUntil([ghost] { return Cloaked(ghost) == 0; }, 6000, kPollMs))
        << "a single click on the eye did not un-cloak the window";
}

TEST(UiCoverage, Tray_menu_toggles_in_place_and_closes_on_focus_loss)
{
    Session s;
    ASSERT_NO_FATAL_FAILURE(StartWithGhost(s, L"64", {}));
    const HWND host = s.host;
    const HWND ghost = s.ghost;

    SetCursorPos(500, 500);
    // The menu is driven from the keyboard, and keystrokes go to whatever
    // holds the foreground. A real tray click grants DeGhoster the right to
    // take it; a posted WM_TRAY does not, so SetForegroundWindow inside
    // showTrayMenu is simply refused and the menu opens without keyboard
    // focus - the test then types into whatever window happens to be in
    // front. Hand the foreground over deliberately first.
    // Driving a modal menu means competing for the foreground with whatever
    // else is on the desktop, so give it a few attempts rather than one.
    bool uncloaked = false;
    std::string why = "the tray menu never opened";
    for (int attempt = 0; attempt < 3 && !uncloaked; attempt++) {
        if (!ForceForeground(host)) {
            why = "could not put DeGhoster in the foreground";
            continue;
        }

        // Open the modal tray menu (right-click). It appears at the cursor
        // and blocks DeGhoster's thread until a selection is made.
        SetCursorPos(500, 500);
        PostMessageW(host, kWmTray, 0, (LPARAM)WM_RBUTTONUP);
        SleepMs(600);
        if (FindWindowExW(nullptr, nullptr, kMenuClass, nullptr) == nullptr)
            continue;

        // Menu order: Status Window (default), Active, separator, <window
        // entry>, separator, Settings, separator, About, Exit. Walk to the
        // entry and pick it.
        for (int i = 0; i < kWindowEntry; i++) {
            Key(VK_DOWN);
            SleepMs(90);
        }
        Key(VK_RETURN);

        why = "toggling the window via the tray menu did not un-cloak it";
        uncloaked = WaitUntil([ghost] { return Cloaked(ghost) == 0; }, 6000, kPollMs);
        if (!uncloaked) { // dismiss a stuck menu
            Key(VK_ESCAPE);
            SleepMs(300);
        }
    }
    ASSERT_TRUE(uncloaked) << why;

    // A toggle flips in place: the menu is still there after Enter ...
    SleepMs(300);
    HWND menu = TrayMenu(s.dg);
    ASSERT_TRUE(menu != nullptr) << "the tray menu closed after toggling an entry with Enter";

    // ... and after a real click on the same entry, which switches it back.
    // The menu is laid out in physical pixels; read its item and place the
    // cursor in the same (per-monitor aware) coordinates.
    HMENU hmenu = (HMENU)SendMessageW(menu, MN_GETHMENU, 0, 0);
    {
        DPI_AWARENESS_CONTEXT dpiContext = SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        ScopeExit restore{[dpiContext] { SetThreadDpiAwarenessContext(dpiContext); }};
        RECT item{};
        ASSERT_TRUE(GetMenuItemRect(menu, hmenu, kWindowEntry, &item)) << "window entry not found in the menu";
        SetCursorPos((item.left + item.right) / 2, (item.top + item.bottom) / 2);
    }
    SleepMs(200);
    LeftClick();
    ASSERT_TRUE(WaitUntil([ghost] { return Cloaked(ghost) != 0; }, 6000, kPollMs))
        << "clicking the window entry did not cloak the window again";
    ASSERT_TRUE(TrayMenu(s.dg) != nullptr) << "the tray menu closed after clicking a toggle entry";

    // Losing the focus is what closes it. While a menu is open no other
    // process may take the foreground, so the focus goes the way the user
    // moves it: a click elsewhere, here on a window of the test's own.
    HWND other = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST, L"STATIC", L"", WS_POPUP | WS_VISIBLE, 20, 20, 60,
                                 60, nullptr, nullptr, nullptr, nullptr);
    ScopeExit destroy{[other] { DestroyWindow(other); }};
    SetCursorPos(50, 50);
    SleepMs(200);
    LeftClick();
    const Process& dg = s.dg;
    ASSERT_TRUE(WaitUntil([&dg] { return TrayMenu(dg) == nullptr; }, 3000, kPollMs))
        << "the tray menu stayed open after a click elsewhere";
}

TEST(UiCoverage, Taskbar_flag_starts_hidden_but_still_cloaks)
{
    // Autostart launches with --taskbar: the engine must run (the ghost is
    // cloaked, asserted inside StartWithGhost) while the main window stays
    // hidden in the tray.
    Session s;
    ASSERT_NO_FATAL_FAILURE(StartWithGhost(s, L"64", {}, L"--taskbar"));
    ASSERT_FALSE(IsWindowVisible(s.host)) << "main window should stay hidden with --taskbar";
}

TEST(UiCoverage, Closing_a_ghost_drops_it_from_tracking)
{
    Session s;
    ASSERT_NO_FATAL_FAILURE(StartWithGhost(s, L"64", {}));
    PostMessageW(s.ghost, WM_CLOSE, 0, 0);
    ASSERT_TRUE(s.sim.wait(8000)) << "ghost simulator did not close";
    SleepMs(500); // let DeGhoster process the destroy event
    ASSERT_FALSE(s.dg.exited()) << "DeGhoster should still be running";
}
