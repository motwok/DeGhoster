// Copyright (c) Emmo Emminghaus. SPDX-License-Identifier: AGPL-3.0-or-later
#include "support.h"

TEST(Windows, SettingsWindow)
{
    std::wstring root = L"Software\\DeGhoster_Test_SW_" + std::to_wstring(GetCurrentProcessId());
    SetEnvironmentVariableW(L"DEGHOSTER_SETTINGS_ROOT", root.c_str());
    RegDeleteTreeW(HKEY_CURRENT_USER, root.c_str());

    HINSTANCE inst = GetModuleHandleW(nullptr);
    HWND owner = MakeParent(false);
    Settings settings;
    settings.load();
    settings.setCursorOverlayZoom(250);
    Theme theme = Theme::current();

    EXPECT_TRUE(SettingsWindow::ActiveHandle() == nullptr) << "no settings window before Show";
    SettingsWindow::Sync(); // no window: nothing to do
    SettingsWindow::Show(inst, owner, theme, 96, settings);
    HWND w = SettingsWindow::ActiveHandle();
    EXPECT_TRUE(w != nullptr && IsWindowVisible(w)) << "Show opens the settings window";
    SettingsWindow::Show(inst, owner, theme, 96, settings);
    EXPECT_TRUE(SettingsWindow::ActiveHandle() == w) << "a second Show reuses the open window";
    Pump();

    HWND autoSw = GetDlgItem(w, SettingsWindow::IDC_CURSOR_AUTO);
    HWND zoom = GetDlgItem(w, SettingsWindow::IDC_CURSOR_ZOOM);
    HWND close = GetDlgItem(w, SettingsWindow::IDC_CLOSE);
    EXPECT_TRUE(autoSw && zoom && close) << "the section has the Auto switch, a slider and a Close button";
    EXPECT_TRUE(SendMessageW(autoSw, BM_GETCHECK, 0, 0) == BST_CHECKED && Pos(zoom) == 250)
        << "the controls show the stored settings (Auto on by default)";
    EXPECT_TRUE(!IsWindowEnabled(zoom)) << "the fixed zoom is greyed out while Auto is on";

    g_settingsChanged = 0;
    Key(autoSw, VK_SPACE);
    EXPECT_TRUE(!settings.cursorOverlayAuto() && IsWindowEnabled(zoom) && g_settingsChanged == 1)
        << "switching Auto off saves it, enables the slider and tells the owner";
    Key(zoom, VK_END);
    EXPECT_TRUE(settings.cursorOverlayZoom() == 600 && g_settingsChanged == 2)
        << "moving the slider saves the zoom and tells the owner";
    {
        Settings reread;
        reread.load();
        EXPECT_TRUE(reread.cursorOverlayZoom() == 600 && !reread.cursorOverlayAuto()) << "changes are saved at once";
    }
    Key(autoSw, VK_SPACE);
    EXPECT_TRUE(settings.cursorOverlayAuto() && !IsWindowEnabled(zoom))
        << "switching Auto on greys the slider out again";

    // Leaving the window and coming back keeps the focus on its control.
    SetFocus(close);
    SendMessageW(w, WM_ACTIVATE, WA_INACTIVE, 0);
    SetFocus(w);
    EXPECT_TRUE(GetFocus() == close) << "coming back to the settings window returns to the control left";
    SetFocus(autoSw);

    settings.setGlobalEnabled(false);
    SettingsWindow::Sync();
    EXPECT_TRUE(!IsWindowEnabled(autoSw) && !IsWindowEnabled(zoom)) << "global off greys out the section";
    settings.setGlobalEnabled(true);
    settings.setCursorOverlayAuto(false);
    settings.setCursorOverlayZoom(150);
    SettingsWindow::Sync();
    EXPECT_TRUE(IsWindowEnabled(zoom) && Pos(zoom) == 150) << "Sync picks up changes made elsewhere";

    // DPI change, theme change, repaint, then close with Esc (IDCANCEL).
    RECT r;
    GetWindowRect(w, &r);
    RECT suggested{r.left, r.top, r.left + (r.right - r.left) * 2, r.top + (r.bottom - r.top) * 2};
    SendMessageW(w, WM_DPICHANGED, MAKEWPARAM(192, 192), (LPARAM)&suggested);
    SendMessageW(w, WM_SETTINGCHANGE, 0, (LPARAM)L"ImmersiveColorSet");
    SendMessageW(w, WM_SETTINGCHANGE, 0, (LPARAM)L"Other");
    RedrawWindow(w, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN | RDW_UPDATENOW);
    SendMessageW(close, WM_MOUSEMOVE, 0, 0); // hover state for the owner-drawn button
    RedrawWindow(close, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW);
    GetWindowRect(w, &r);
    EXPECT_TRUE(r.right - r.left > suggested.right - suggested.left - 200) << "the window grows with the DPI";
    SendMessageW(w, WM_COMMAND, 9999, 0);
    EXPECT_TRUE(SettingsWindow::ActiveHandle() == w) << "an unknown command leaves the window open";
    SendMessageW(w, WM_COMMAND, IDCANCEL, 0);
    Pump();
    EXPECT_TRUE(SettingsWindow::ActiveHandle() == nullptr) << "Esc closes the settings window";

    SettingsWindow::Show(inst, owner, theme, 96, settings);
    PostMessageW(SettingsWindow::ActiveHandle(), WM_CLOSE, 0, 0);
    Pump();
    EXPECT_TRUE(SettingsWindow::ActiveHandle() == nullptr) << "the caption button closes it too";

    // An owner that goes away takes the settings window with it (--quit path).
    SettingsWindow::Show(inst, owner, theme, 96, settings);
    DestroyWindow(owner);
    Pump();
    EXPECT_TRUE(SettingsWindow::ActiveHandle() == nullptr) << "destroying the owner closes the settings window";

    // About window: open, DPI change, close.
    HWND owner2 = MakeParent(false);
    InfoWindow::Show(inst, owner2, theme, 96);
    HWND info = InfoWindow::ActiveHandle();
    EXPECT_TRUE(info != nullptr) << "the About window opens";
    if (info) {
        HWND ok = GetDlgItem(info, IDOK);
        EXPECT_TRUE(GetFocus() == ok) << "the About window opens with the focus on OK";
        SendMessageW(info, WM_ACTIVATE, WA_INACTIVE, 0);
        SetFocus(info);
        EXPECT_TRUE(GetFocus() == ok) << "coming back to the About window returns to the control left";
        // The frame shows once the keyboard is used, and changes the button's look.
        auto frame = [&]() {
            RedrawWindow(ok, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW);
            HDC dc = GetDC(ok);
            const COLORREF bg = GetPixel(dc, 2, 2);
            int dots = 0;
            for (int x = 3; x < 80; ++x)
                dots += GetPixel(dc, x, 3) != bg;
            ReleaseDC(ok, dc);
            return dots > 10;
        };
        SendMessageW(info, WM_CHANGEUISTATE, MAKEWPARAM(UIS_SET, UISF_HIDEFOCUS), 0);
        EXPECT_TRUE(!frame()) << "no focus frame while the mouse is used";
        SendMessageW(info, WM_CHANGEUISTATE, MAKEWPARAM(UIS_CLEAR, UISF_HIDEFOCUS), 0);
        EXPECT_TRUE(frame()) << "OK shows the focus";

        GetWindowRect(info, &r);
        SendMessageW(info, WM_DPICHANGED, MAKEWPARAM(144, 144), (LPARAM)&r);
        RedrawWindow(info, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW);

        // A colour-scheme change while open re-themes it: the background pixel
        // follows the apps mode, both ways.
        auto background = [&]() {
            RedrawWindow(info, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_UPDATENOW);
            HDC dc = GetDC(info);
            COLORREF c = GetPixel(dc, 5, 5);
            ReleaseDC(info, dc);
            return c;
        };
        SetEnvironmentVariableW(L"DEGHOSTER_FORCE_THEME", L"dark");
        SendMessageW(info, WM_SETTINGCHANGE, 0, (LPARAM)L"ImmersiveColorSet");
        EXPECT_TRUE(background() == Theme::current().back) << "the About window turns dark on a colour-scheme change";
        SetEnvironmentVariableW(L"DEGHOSTER_FORCE_THEME", L"light");
        SendMessageW(info, WM_SETTINGCHANGE, 0, (LPARAM)L"Other");
        EXPECT_TRUE(background() != Theme::current().back) << "another settings broadcast leaves the theme alone";
        SendMessageW(info, WM_SETTINGCHANGE, 0, (LPARAM)L"ImmersiveColorSet");
        EXPECT_TRUE(background() == Theme::current().back) << "and back to light";
        SetEnvironmentVariableW(L"DEGHOSTER_FORCE_THEME", nullptr);

        SendMessageW(info, WM_COMMAND, IDOK, 0);
        Pump();
        EXPECT_TRUE(InfoWindow::ActiveHandle() == nullptr) << "OK closes the About window";
    }
    DestroyWindow(owner2);

    RegDeleteTreeW(HKEY_CURRENT_USER, root.c_str());
}

// Places `owner` (visible) with its top-left corner at x/y, or hides it.
static void PutOwner(HWND owner, int x, int y, bool visible)
{
    SetWindowPos(owner, nullptr, x, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    ShowWindow(owner, visible ? SW_SHOWNOACTIVATE : SW_HIDE);
}

static bool InsideWork(HWND w)
{
    RECT r{};
    GetWindowRect(w, &r);
    MONITORINFO mi{sizeof(mi)};
    GetMonitorInfoW(MonitorFromWindow(w, MONITOR_DEFAULTTONEAREST), &mi);
    return r.left >= mi.rcWork.left && r.top >= mi.rcWork.top && r.right <= mi.rcWork.right &&
           r.bottom <= mi.rcWork.bottom;
}

static std::vector<std::wstring> g_opened;
static HINSTANCE WINAPI RecordOpen(HWND, LPCWSTR, LPCWSTR file, LPCWSTR, LPCWSTR, INT)
{
    g_opened.push_back(file);
    return (HINSTANCE)33;
}

TEST(Windows, WindowPlacement)
{
    std::wstring root = L"Software\\DeGhoster_Test_WP_" + std::to_wstring(GetCurrentProcessId());
    SetEnvironmentVariableW(L"DEGHOSTER_SETTINGS_ROOT", root.c_str());
    HINSTANCE inst = GetModuleHandleW(nullptr);
    Theme theme = Theme::current();
    Settings settings;
    settings.load();
    HWND owner = MakeParent(false);
    MONITORINFO mi{sizeof(mi)};
    GetMonitorInfoW(MonitorFromWindow(owner, MONITOR_DEFAULTTONEAREST), &mi);
    const RECT wa = mi.rcWork;

    struct Spot {
        int x, y;
        bool visible;
        const char* what;
    } spots[] = {
        {wa.right - 60, wa.bottom - 30, true, "an owner at the bottom right keeps the window on screen"},
        {wa.left - 480, wa.top - 100, true, "an owner hanging off the top left keeps the window on screen"},
        {wa.left, wa.top, false, "a hidden owner centres the window on the work area"},
    };
    for (const Spot& s : spots) {
        PutOwner(owner, s.x, s.y, s.visible);
        SettingsWindow::Show(inst, owner, theme, 96, settings);
        HWND sw = SettingsWindow::ActiveHandle();
        EXPECT_TRUE(sw && InsideWork(sw)) << s.what;
        DestroyWindow(sw);
        InfoWindow::Show(inst, owner, theme, 96);
        HWND iw = InfoWindow::ActiveHandle();
        EXPECT_TRUE(iw && InsideWork(iw)) << s.what;
        DestroyWindow(iw);
        Pump();
    }
    PutOwner(owner, 0, 0, true);

    // The About window again: brought back, not opened twice.
    InfoWindow::Show(inst, owner, theme, 96);
    HWND iw = InfoWindow::ActiveHandle();
    ShowWindow(iw, SW_HIDE);
    InfoWindow::Show(inst, owner, theme, 96);
    EXPECT_TRUE(InfoWindow::ActiveHandle() == iw && IsWindowVisible(iw))
        << "a second Show brings the About window back";

    // Owner-drawn items other than its OK button are not the About window's.
    DRAWITEMSTRUCT d{};
    d.CtlID = 4711;
    EXPECT_TRUE(SendMessageW(iw, WM_DRAWITEM, 4711, (LPARAM)&d) == TRUE) << "a foreign owner-drawn item is left alone";

    // The links open the Ko-fi page and the notices next to the program.
    sys::ShellExecuteW = RecordOpen;
    g_opened.clear();
    for (UINT_PTR id : {101, 102, 103}) {
        NMHDR n{nullptr, id, (UINT)NM_CLICK};
        SendMessageW(iw, WM_NOTIFY, id, (LPARAM)&n);
    }
    sys::ShellExecuteW = ::ShellExecuteW;
    EXPECT_TRUE(g_opened.size() == 2 && g_opened[0].find(L"ko-fi.com") != std::wstring::npos &&
                g_opened[1] == proc::ExeDir() + L"NOTICE.txt")
        << "the links open Ko-fi and NOTICE.txt, other notifications nothing";
    DestroyWindow(iw);
    Pump();

    {
        CreationTrap trap(L"DeGhosterSettingsWindow", true);
        SettingsWindow::Show(inst, owner, theme, 96, settings);
        EXPECT_TRUE(SettingsWindow::ActiveHandle() == nullptr)
            << "no settings window when Windows refuses to create it";
    }
    {
        CreationTrap trap(L"DeGhosterInfoWindow", true);
        InfoWindow::Show(inst, owner, theme, 96);
        EXPECT_TRUE(InfoWindow::ActiveHandle() == nullptr) << "no About window when Windows refuses to create it";
    }
    DestroyWindow(owner);
    RegDeleteTreeW(HKEY_CURRENT_USER, root.c_str());
}
