// Copyright (c) Emmo Emminghaus. SPDX-License-Identifier: AGPL-3.0-or-later
#include "support.h"

#include <commctrl.h>
#include <shellapi.h>

// The main window, the About window, the list and the tray menu, driven from outside so
// their paint, hover, click and menu paths run in the real program.

using namespace itest;

namespace {

constexpr wchar_t kGhostClass[] = L"Chrome_WidgetWin_1";
constexpr wchar_t kHostClass[] = L"DeGhosterMainWindow";
constexpr wchar_t kInfoClass[] = L"DeGhosterInfoWindow";
constexpr wchar_t kSettingsClass[] = L"DeGhosterSettingsWindow";
constexpr wchar_t kMenuClass[] = L"#32768";
constexpr UINT kWmTray = WM_APP + 0x40;
constexpr int kIdcList = 1001, kIdcPower = 1002, kIdcInfo = 1003, kIdcExit = 1004, kIdcSettings = 1005;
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

void ShiftTab()
{
    keybd_event(VK_SHIFT, 0, 0, 0);
    Key(VK_TAB);
    keybd_event(VK_SHIFT, 0, KEYEVENTF_KEYUP, 0);
}

std::wstring TextOf(HWND control)
{
    wchar_t text[64] = L"";
    SendMessageW(control, WM_GETTEXT, 64, (LPARAM)text);
    return text;
}

// The text of a list cell of another process, which has to be read into its memory.
std::wstring CellText(HWND list, int row, int column)
{
    struct Remote {
        LVITEMW item;
        wchar_t text[64];
    } r{};
    DWORD pid = 0;
    GetWindowThreadProcessId(list, &pid);
    HANDLE p = OpenProcess(PROCESS_VM_OPERATION | PROCESS_VM_READ | PROCESS_VM_WRITE, FALSE, pid);
    auto* there = (Remote*)VirtualAllocEx(p, nullptr, sizeof(Remote), MEM_COMMIT, PAGE_READWRITE);
    r.item.iSubItem = column;
    r.item.pszText = there->text;
    r.item.cchTextMax = 64;
    WriteProcessMemory(p, there, &r, sizeof(r), nullptr);
    SendMessageW(list, LVM_GETITEMTEXTW, row, (LPARAM)there);
    ReadProcessMemory(p, there, &r, sizeof(r), nullptr);
    VirtualFreeEx(p, there, 0, MEM_RELEASE);
    CloseHandle(p);
    return r.text;
}

// The control id that has the keyboard focus in the thread of `window`; 0 when none has.
int FocusId(HWND window)
{
    GUITHREADINFO gi{sizeof(gi)};
    GetGUIThreadInfo(GetWindowThreadProcessId(window, nullptr), &gi);
    return gi.hwndFocus && gi.hwndFocus != window ? GetDlgCtrlID(gi.hwndFocus) : 0;
}

bool FocusReaches(HWND window, int id)
{
    return WaitUntil([=] { return FocusId(window) == id; }, 3000, 50);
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

TEST(UiCoverage, Status_window_works_with_the_keyboard_only)
{
    Session s;
    ASSERT_NO_FATAL_FAILURE(StartWithGhost(s, L"64", {{L"DEGHOSTER_UILANG", L"en-US"}}));
    const HWND host = s.host, ghost = s.ghost;
    auto cloaked = [ghost](bool want) {
        return WaitUntil([=] { return (Cloaked(ghost) != 0) == want; }, 6000, kPollMs);
    };
    ASSERT_TRUE(ForceForeground(host)) << "could not put DeGhoster in the foreground";
    ASSERT_TRUE(FocusReaches(host, kIdcList)) << "the status window does not start at the list";

    // Once around with Tab, and back with Shift+Tab.
    const int order[] = {kIdcPower, kIdcSettings, kIdcInfo, kIdcExit, kIdcList};
    for (int id : order) {
        Key(VK_TAB);
        ASSERT_TRUE(FocusReaches(host, id)) << "Tab went to " << FocusId(host) << " instead of " << id;
    }
    for (int id : {kIdcExit, kIdcInfo, kIdcSettings, kIdcPower, kIdcList}) {
        ShiftTab();
        ASSERT_TRUE(FocusReaches(host, id)) << "Shift+Tab went to " << FocusId(host) << " instead of " << id;
    }

    // The eye of the selected row; the test's ghost sorts first.
    Key(VK_HOME);
    Key(VK_SPACE);
    ASSERT_TRUE(cloaked(false)) << "Space in the list did not switch the eye off";
    EXPECT_EQ(CellText(GetDlgItem(host, kIdcList), 0, 1), L"Inactive") << "the eye's state as text";
    Key(VK_RETURN);
    ASSERT_TRUE(cloaked(true)) << "Enter in the list did not switch the eye on";
    EXPECT_EQ(CellText(GetDlgItem(host, kIdcList), 0, 1), L"Active");

    // The buttons: Enter and Space press them, a letter of their name does not.
    Key(VK_TAB);
    ASSERT_TRUE(FocusReaches(host, kIdcPower));
    Key('E');
    Key(VK_RETURN);
    ASSERT_TRUE(cloaked(false)) << "Enter on the power button did not switch off";
    EXPECT_EQ(TextOf(GetDlgItem(host, kIdcPower)), L"Inactive") << "the power button's name is its state";
    Key(VK_SPACE);
    ASSERT_TRUE(cloaked(true)) << "Space on the power button did not switch on";
    EXPECT_EQ(TextOf(GetDlgItem(host, kIdcPower)), L"Active");
    const struct {
        int id;
        const wchar_t *cls, *name;
        BYTE close;
    } buttons[] = {{kIdcSettings, kSettingsClass, L"Settings\u2026", VK_ESCAPE},
                   {kIdcInfo, kInfoClass, L"About\u2026", VK_RETURN}};
    for (const auto& b : buttons) {
        Key(VK_TAB);
        ASSERT_TRUE(FocusReaches(host, b.id));
        EXPECT_EQ(TextOf(GetDlgItem(host, b.id)), b.name);
        Key(VK_RETURN);
        ASSERT_TRUE(WaitFor([&] { return FindWindowExW(nullptr, nullptr, b.cls, nullptr); }, 5000) != nullptr)
            << "Enter on button " << b.id << " did not open its window";
        SleepMs(300);
        Key(b.close);
        ASSERT_TRUE(WaitUntil([&] { return FindWindowExW(nullptr, nullptr, b.cls, nullptr) == nullptr; }, 3000))
            << "the window of button " << b.id << " did not close";
        ASSERT_TRUE(FocusReaches(host, b.id)) << "the focus did not return to the button";
    }

    // Minimized and restored, the focus is where it was.
    PostMessageW(host, WM_SYSCOMMAND, SC_MINIMIZE, 0);
    ASSERT_TRUE(WaitUntil([host] { return IsIconic(host) != FALSE; }, 3000));
    PostMessageW(host, WM_SYSCOMMAND, SC_RESTORE, 0);
    ASSERT_TRUE(WaitUntil([host] { return IsIconic(host) == FALSE; }, 3000));
    ASSERT_TRUE(ForceForeground(host));
    ASSERT_TRUE(FocusReaches(host, kIdcInfo)) << "minimizing lost the focus: " << FocusId(host);

    // Esc closes to the tray; opened again, the window starts at the list.
    Key(VK_ESCAPE);
    ASSERT_TRUE(WaitUntil([host] { return !IsWindowVisible(host); }, 3000)) << "Esc did not close the window";
    ASSERT_FALSE(s.dg.exited()) << "Esc must not quit DeGhoster";
    PostMessageW(host, RegisterWindowMessageW(L"DeGhoster_ShowExistingInstance"), 0, 0);
    ASSERT_TRUE(WaitUntil([host] { return IsWindowVisible(host) != FALSE; }, 3000));
    ASSERT_TRUE(ForceForeground(host));
    ASSERT_TRUE(FocusReaches(host, kIdcList)) << "the window did not start at the list again";

    ShiftTab();
    ASSERT_TRUE(FocusReaches(host, kIdcExit));
    Key(VK_RETURN);
    ASSERT_TRUE(s.dg.wait(10000)) << "Enter on the exit button did not quit";
}

TEST(UiCoverage, List_keeps_a_selected_row)
{
    Session s;
    ASSERT_NO_FATAL_FAILURE(StartWithGhost(s, L"64", {}));
    const HWND list = GetDlgItem(s.host, kIdcList);
    auto rows = [list] { return (int)SendMessageW(list, LVM_GETITEMCOUNT, 0, 0); };
    auto selected = [list] { return (int)SendMessageW(list, LVM_GETNEXTITEM, (WPARAM)-1, LVNI_SELECTED); };
    ASSERT_TRUE(WaitUntil([&] { return selected() >= 0; }, 3000)) << "no row is selected at the start";

    // A second ghost, sorted last ("~"), selected and then gone.
    const int before = rows();
    Process second = Process::Start(Bin(L"GhostSim64.exe"), L"--title \"~DGHUI-" + NewGuid() + L"\" --timeout 60");
    ScopeExit kill{[&second] { second.kill(); }};
    ASSERT_TRUE(WaitUntil([&] { return rows() == before + 1; }, 8000)) << "the second ghost is not listed";
    ASSERT_TRUE(ForceForeground(s.host));
    ASSERT_TRUE(FocusReaches(s.host, kIdcList));
    Key(VK_END);
    ASSERT_TRUE(WaitUntil([&] { return selected() == before; }, 3000)) << "End did not select the last row";
    second.kill();
    ASSERT_TRUE(WaitUntil([&] { return rows() == before; }, 8000)) << "the second ghost is still listed";
    EXPECT_EQ(selected(), before - 1) << "no row took over the selection";

    // The keys do no harm in a list that has run empty.
    s.sim.kill();
    ASSERT_TRUE(WaitUntil([&] { return rows() == before - 1; }, 8000));
    Key(VK_SPACE);
    Key(VK_RETURN);
    SleepMs(300);
    ASSERT_FALSE(s.dg.exited()) << "DeGhoster should still be running";
}

TEST(UiCoverage, Tray_menu_opens_at_the_icon_when_the_mouse_is_elsewhere)
{
    Session s;
    ASSERT_NO_FATAL_FAILURE(StartWithGhost(s, L"64", {}));
    DPI_AWARENESS_CONTEXT dpiContext = SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    ScopeExit restore{[dpiContext] { SetThreadDpiAwarenessContext(dpiContext); }};
    NOTIFYICONIDENTIFIER id{sizeof(id)};
    id.hWnd = s.host;
    id.uID = 1;
    RECT icon{};
    if (FAILED(Shell_NotifyIconGetRect(&id, &icon)) || IsRectEmpty(&icon))
        GTEST_SKIP() << "this desktop does not tell where the tray icon is";

    ASSERT_TRUE(ForceForeground(s.host));
    SetCursorPos(200, 200);
    PostMessageW(s.host, kWmTray, 0, (LPARAM)WM_RBUTTONUP);
    HWND menu = WaitFor([&] { return TrayMenu(s.dg); }, 5000);
    ASSERT_TRUE(menu != nullptr) << "the tray menu did not open";
    SleepMs(400);
    RECT r{};
    GetWindowRect(menu, &r);
    Key(VK_ESCAPE);
    InflateRect(&r, 40, 40);
    RECT both{};
    EXPECT_TRUE(IntersectRect(&both, &r, &icon)) << "the menu opened away from the icon";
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
