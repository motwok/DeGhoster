// Copyright (c) Emmo Emminghaus. SPDX-License-Identifier: AGPL-3.0-or-later
#include "support.h"

// ---- PopupMenu: driven from inside its own modal loop -----------------------

static LRESULT CALLBACK MenuOwnerProc(HWND h, UINT msg, WPARAM wp, LPARAM lp)
{
    LRESULT r = 0;
    if (PopupMenu::OwnerMessage(msg, wp, lp, r))
        return r;
    return DefWindowProcW(h, msg, wp, lp);
}

static HWND MakeMenuOwner()
{
    WNDCLASSEXW wc{sizeof(wc)};
    wc.lpfnWndProc = MenuOwnerProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"DeGhosterTestMenuOwner";
    RegisterClassExW(&wc); // fails harmlessly when already registered
    return CreateWindowExW(WS_EX_TOOLWINDOW, wc.lpszClassName, L"", WS_POPUP, 0, 0, 1, 1, nullptr, nullptr,
                           wc.hInstance, nullptr);
}

// This thread's open menu window.
static HWND OpenMenuWindow()
{
    for (HWND h = FindWindowExW(nullptr, nullptr, L"#32768", nullptr); h;
         h = FindWindowExW(nullptr, h, L"#32768", nullptr))
        if (IsWindowVisible(h) && GetWindowThreadProcessId(h, nullptr) == GetCurrentThreadId())
            return h;
    return nullptr;
}

// What the test does once the menu is open. A thread timer fires inside the
// menu's modal loop; a second one ends the menu in any case, so a failed step
// can never hang the test run.
static std::function<void(HWND menuWnd, HMENU)> g_inMenu;
static bool g_inMenuRan = false;

static void CALLBACK InMenuTimer(HWND, UINT, UINT_PTR id, DWORD)
{
    HWND w = OpenMenuWindow();
    if (!w)
        return; // not shown yet: the next tick tries again
    KillTimer(nullptr, id);
    g_inMenuRan = true;
    g_inMenu(w, (HMENU)SendMessageW(w, MN_GETHMENU, 0, 0));
}

static void CALLBACK MenuWatchdog(HWND, UINT, UINT_PTR id, DWORD)
{
    KillTimer(nullptr, id);
    EndMenu();
}

static UINT TrackWith(PopupMenu& m, HWND owner, bool dark, const std::function<void(HWND, HMENU)>& inMenu,
                      const std::function<void(UINT)>& onToggle)
{
    g_inMenu = inMenu;
    g_inMenuRan = false;
    const UINT_PTR t1 = SetTimer(nullptr, 0, 50, InMenuTimer);
    const UINT_PTR t2 = SetTimer(nullptr, 0, 8000, MenuWatchdog);
    const UINT cmd = m.track(owner, dark, POINT{120, 120}, onToggle);
    KillTimer(nullptr, t1);
    KillTimer(nullptr, t2);
    Pump();
    return cmd;
}

constexpr UINT kMN_SELECTITEM = 0x01E5; // highlights the item at wParam

// Status (default) | Active (toggle) | --- | "Window & One" (literal toggle) |
// (note) | --- | Settings | About | Quit
enum : UINT { kStatus = 10, kActive = 11, kWindow = 12, kSettings = 13, kAbout = 14, kQuit = 15 };

static void FillMenu(PopupMenu& m)
{
    m.addCommand(kStatus, L"Status", true);
    m.addToggle(kActive, L"Active", true, false, L"Inactive");
    m.addSeparator();
    m.addToggle(kWindow, L"Window & One", true, true);
    m.addNote(L"nothing here");
    m.addSeparator();
    m.addCommand(kSettings, L"Settings");
    m.addCommand(kAbout, L"About");
    m.addCommand(kQuit, L"Quit");
}

static WORD MenuChar(HMENU hm, wchar_t ch, WORD* pos = nullptr)
{
    LRESULT r = 0;
    PopupMenu::OwnerMessage(WM_MENUCHAR, MAKEWPARAM(ch, MF_POPUP), (LPARAM)hm, r);
    if (pos)
        *pos = LOWORD(r);
    return HIWORD(r);
}

TEST(PopupMenu, Basics)
{
    HWND owner = MakeMenuOwner();
    LRESULT dummy = 0;
    EXPECT_TRUE(!PopupMenu::OwnerMessage(WM_MENUCHAR, 'a', 0, dummy)) << "no open menu: the owner keeps its messages";

    { // The visual style in the light variant: paint, keys, toggles and a command.
        PopupMenu m;
        FillMenu(m);
        std::vector<UINT> toggled;
        bool painted = false, kept = false;
        WORD quitAction = 0, quitPos = 0, toggleAction = 0, togglePos = 0, twoAction = 0, twoPos = 0;
        WORD noneAction = 0, noteAction = 0;
        WORD firstAction = 0, firstPos = 0;
        const UINT cmd = TrackWith(
            m, owner, false,
            [&](HWND w, HMENU hm) {
                painted = RedrawWindow(w, nullptr, nullptr, RDW_INVALIDATE | RDW_FRAME | RDW_UPDATENOW) != FALSE;
                firstAction = MenuChar(hm, L's', &firstPos); // nothing highlighted yet
                SendMessageW(w, kMN_SELECTITEM, 1, 0);       // highlight "Active"
                RedrawWindow(w, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW);
                // The fade-in animation renders the menu through WM_PRINT.
                HDC screen = GetDC(nullptr);
                HDC mem = CreateCompatibleDC(screen);
                HBITMAP bmp = CreateCompatibleBitmap(screen, 400, 400);
                HGDIOBJ old = SelectObject(mem, bmp);
                SendMessageW(w, WM_PRINT, (WPARAM)mem, PRF_NONCLIENT | PRF_CLIENT | PRF_ERASEBKGND);
                SelectObject(mem, old);
                DeleteObject(bmp);
                DeleteDC(mem);
                ReleaseDC(nullptr, screen);

                quitAction = MenuChar(hm, L'q', &quitPos);
                toggleAction = MenuChar(hm, L'w', &togglePos);
                twoAction = MenuChar(hm, L's', &twoPos);
                noneAction = MenuChar(hm, L'z');
                noteAction = MenuChar(hm, L'n');

                // Enter or Space on the highlighted toggle flips it and keeps the menu open;
                // then "q" picks Quit, the only item starting with it.
                PostMessageW(w, WM_KEYDOWN, VK_RETURN, 0);
                PostMessageW(w, WM_KEYDOWN, VK_SPACE, 0);
                PostMessageW(w, WM_CHAR, L'q', 0);
            },
            [&](UINT id) {
                toggled.push_back(id);
                m.setToggle(kActive, false, L"Inactive"); // what the tray does: new state, new name
                m.setToggle(kActive, false);              // no change at all
                kept = OpenMenuWindow() != nullptr;
            });
        EXPECT_TRUE(g_inMenuRan) << "the menu opened (light)";
        EXPECT_TRUE(painted) << "the light menu paints";
        EXPECT_TRUE(firstAction == MNC_SELECT && firstPos == 0) << "without a highlight the search starts at the top";
        EXPECT_TRUE(quitAction == MNC_EXECUTE && quitPos == 8) << "a letter of one command runs it";
        EXPECT_TRUE(toggleAction == MNC_SELECT && togglePos == 3) << "a letter of a toggle only selects it";
        EXPECT_TRUE(twoAction == MNC_SELECT && twoPos == 6)
            << "a letter of two items selects the next one after the highlight";
        EXPECT_TRUE(noneAction == MNC_IGNORE) << "a letter of no item is ignored";
        EXPECT_TRUE(noteAction == MNC_IGNORE) << "a note is never picked by its letter";
        EXPECT_TRUE(toggled == std::vector<UINT>({kActive, kActive}))
            << "Enter and Space on a toggle run the toggle callback";
        EXPECT_TRUE(kept) << "the menu stays open while a toggle flips";
        EXPECT_TRUE(cmd == kQuit) << "the command chosen by its letter is returned";
    }

    { // The dark variant (where Windows has dark menus), dismissed: returns 0.
        PopupMenu m;
        FillMenu(m);
        bool painted = false;
        const UINT cmd = TrackWith(m, owner, true,
                                   [&](HWND w, HMENU) {
                                       SendMessageW(w, kMN_SELECTITEM, 4, 0); // the note: a disabled, highlighted item
                                       painted = RedrawWindow(w, nullptr, nullptr,
                                                              RDW_INVALIDATE | RDW_FRAME | RDW_UPDATENOW) != FALSE;
                                       EndMenu();
                                   },
                                   {});
        EXPECT_TRUE(g_inMenuRan && painted) << "the dark menu opens and paints";
        EXPECT_TRUE(cmd == 0) << "a dismissed menu returns no command";
    }

    { // Visual styles off (for this owner): the classic menu in system colours.
        HWND classic = MakeMenuOwner();
        SetWindowTheme(classic, L" ", L" ");
        HTHEME probe = OpenThemeDataForDpi(classic, L"Menu", 96);
        if (Check(probe == nullptr, "an owner without visual styles gets no menu style")) {
            PopupMenu m;
            FillMenu(m);
            bool painted = false;
            const UINT cmd =
                TrackWith(m, classic, true,
                          [&](HWND w, HMENU) {
                              for (int i : {0, 1, 2, 4}) { // default, checked toggle, separator, disabled note
                                  SendMessageW(w, kMN_SELECTITEM, i, 0);
                                  painted = RedrawWindow(w, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW) != FALSE;
                              }
                              EndMenu();
                          },
                          {});
            EXPECT_TRUE(g_inMenuRan && painted) << "the classic menu opens and paints";
            EXPECT_TRUE(cmd == 0) << "the classic menu returns no command when dismissed";
        }
        if (probe)
            CloseThemeData(probe);
        DestroyWindow(classic);
    }

    DestroyWindow(owner);
}

static HRESULT WINAPI DarkTextIsDark(HTHEME, int, int, int, COLORREF* c)
{
    *c = RGB(0, 0, 0);
    return S_OK;
}
static HHOOK WINAPI NoCbtHook(int id, HOOKPROC proc, HINSTANCE inst, DWORD tid)
{
    return id == WH_CBT ? nullptr : ::SetWindowsHookExW(id, proc, inst, tid);
}

TEST(PopupMenu, PopupMenuEdge)
{
    HWND owner = MakeMenuOwner();
    PopupMenu m;
    FillMenu(m);
    m.setToggle(kActive, false, L"Inactive"); // before the menu is open: only the state
    bool fakesIgnored = false;

    // Without the CBT hook the menu window is adopted on the menu's first idle
    // message; a Windows without dark menus gets the light one.
    sys::GetThemeColor = DarkTextIsDark;
    sys::SetWindowsHookExW = NoCbtHook;
    TrackWith(
        m, owner, true,
        [&](HWND w, HMENU hm) {
            LRESULT r = 0;
            PopupMenu::OwnerMessage(WM_ENTERIDLE, MSGF_MENU, (LPARAM)w, r);
            MEASUREITEMSTRUCT mis{};
            mis.CtlType = ODT_BUTTON;
            const bool a = PopupMenu::OwnerMessage(WM_MEASUREITEM, 0, (LPARAM)&mis, r);
            mis.CtlType = ODT_MENU;
            mis.itemData = 12345;
            const bool b = PopupMenu::OwnerMessage(WM_MEASUREITEM, 0, (LPARAM)&mis, r);
            DRAWITEMSTRUCT dis{};
            dis.CtlType = ODT_BUTTON;
            const bool c = PopupMenu::OwnerMessage(WM_DRAWITEM, 0, (LPARAM)&dis, r);
            const bool d = PopupMenu::OwnerMessage(WM_MENUCHAR, MAKEWPARAM(L'q', MF_POPUP), (LPARAM)(hm + 1), r);
            fakesIgnored = !a && !b && !c && !d;
            PostMessageW(w, WM_KEYDOWN, VK_ESCAPE, 0);
        },
        [](UINT) {});
    sys::GetThemeColor = ::GetThemeColor;
    sys::SetWindowsHookExW = ::SetWindowsHookExW;
    EXPECT_TRUE(g_inMenuRan) << "the menu opened without its CBT hook";
    EXPECT_TRUE(fakesIgnored) << "owner messages of other controls and menus are passed on";
    DestroyWindow(owner);
}
