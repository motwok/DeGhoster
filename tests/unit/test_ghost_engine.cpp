// Copyright (c) Emmo Emminghaus. SPDX-License-Identifier: AGPL-3.0-or-later
#include "support.h"

TEST(GhostEngine, AnyDeskClass)
{
    EXPECT_TRUE(CursorOverlay::IsAnyDeskClass(L"ad_win")) << "ad_win matches";
    EXPECT_TRUE(CursorOverlay::IsAnyDeskClass(L"ad_win#2")) << "ad_win#2 matches";
    EXPECT_TRUE(CursorOverlay::IsAnyDeskClass(L"ad_win#205\n")) << "ad_win#205 with a trailing newline matches";
    EXPECT_TRUE(!CursorOverlay::IsAnyDeskClass(L"ad_window")) << "ad_window does not match";
    EXPECT_TRUE(!CursorOverlay::IsAnyDeskClass(L"AD_WIN")) << "the match is case-sensitive";
    EXPECT_TRUE(!CursorOverlay::IsAnyDeskClass(L"xad_win")) << "a prefix does not match";
    EXPECT_TRUE(!CursorOverlay::IsAnyDeskClass(L"gui.tabbar_panel#205")) << "AnyDesk's panel class does not match";
    EXPECT_TRUE(!CursorOverlay::IsAnyDeskClass(L"")) << "empty does not match";
    EXPECT_TRUE(!CursorOverlay::IsAnyDeskClass(nullptr)) << "null does not match";
}

TEST(GhostEngine, RdpClass)
{
    EXPECT_TRUE(CursorOverlay::IsRdpInputChain(L"IHWindowClass", L"UIContainerClass", L"UIMainClass"))
        << "the RDP control's input window matches";
    EXPECT_TRUE(!CursorOverlay::IsRdpInputChain(L"OPContainerClass", L"UIContainerClass", L"UIMainClass"))
        << "the output painter does not match";
    EXPECT_TRUE(!CursorOverlay::IsRdpInputChain(L"IHWindowClass", L"UIMainClass", L"UIContainerClass"))
        << "the parents in another order do not match";
    EXPECT_TRUE(!CursorOverlay::IsRdpInputChain(L"IHWindowClass", L"UIContainerClass", L"TscShellAxHostClass"))
        << "a wrong grandparent does not match";
    EXPECT_TRUE(!CursorOverlay::IsRdpInputChain(L"ihwindowclass", L"UIContainerClass", L"UIMainClass"))
        << "the match is case-sensitive";
    EXPECT_TRUE(!CursorOverlay::IsRdpInputChain(L"IHWindowClass#1", L"UIContainerClass", L"UIMainClass"))
        << "a suffix does not match";
    EXPECT_TRUE(!CursorOverlay::IsRdpInputChain(L"IHWindowClass", L"UIContainerClass", nullptr))
        << "a missing grandparent does not match";
    EXPECT_TRUE(!CursorOverlay::IsRdpInputChain(nullptr, nullptr, nullptr)) << "null does not match";

    EXPECT_TRUE(CursorOverlay::IsRailClass(L"RAIL_WINDOW")) << "the RemoteApp window class matches";
    EXPECT_TRUE(!CursorOverlay::IsRailClass(L"rail_window")) << "the RAIL match is case-sensitive";
    EXPECT_TRUE(!CursorOverlay::IsRailClass(L"RAIL_WINDOW#1")) << "a RAIL suffix does not match";
    EXPECT_TRUE(!CursorOverlay::IsRailClass(L"TscShellContainerClass"))
        << "the control's container is no RemoteApp window";
    EXPECT_TRUE(!CursorOverlay::IsRailClass(L"")) << "empty is no RemoteApp window";
    EXPECT_TRUE(!CursorOverlay::IsRailClass(nullptr)) << "null is no RemoteApp window";
}

struct CountingListener : GhostEngine::Listener {
    int changes = 0;
    void onTrackedChanged() override { ++changes; }
};

static HWND MakeTopLevel(const wchar_t* cls, const wchar_t* title, DWORD ex)
{
    WNDCLASSEXW wc{sizeof(wc)};
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = cls;
    RegisterClassExW(&wc); // fails harmlessly when already registered
    HWND h = CreateWindowExW(ex | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, cls, title, WS_POPUP, 60, 60, 200, 150, nullptr,
                             nullptr, wc.hInstance, nullptr);
    return h;
}

// A chain of visible child windows, outermost first, below `parent`; returns the
// innermost one.
static HWND MakeChain(HWND parent, std::initializer_list<const wchar_t*> classes)
{
    for (const wchar_t* cls : classes) {
        WNDCLASSEXW wc{sizeof(wc)};
        wc.lpfnWndProc = DefWindowProcW;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpszClassName = cls;
        RegisterClassExW(&wc); // fails harmlessly when already registered
        parent =
            CreateWindowExW(0, cls, L"", WS_CHILD | WS_VISIBLE, 0, 0, 100, 80, parent, nullptr, wc.hInstance, nullptr);
    }
    return parent;
}

TEST(GhostEngine, Basics)
{
    std::wstring root = L"Software\\DeGhoster_Test_GE_" + std::to_wstring(GetCurrentProcessId());
    SetEnvironmentVariableW(L"DEGHOSTER_SETTINGS_ROOT", root.c_str());
    RegDeleteTreeW(HKEY_CURRENT_USER, root.c_str());
    Settings s;
    s.load();
    s.setGlobalEnabled(false); // track only: nothing gets injected or cloaked here

    // Both cases, in this process: an AnyDesk session window and a ghost.
    HWND ad = MakeTopLevel(L"ad_win#9", L"123 456 789 - AnyDesk", 0);
    HWND ghost = MakeTopLevel(L"Chrome_WidgetWin_1", L"DeGhoster-EngineGhost", WS_EX_LAYERED);
    SetLayeredWindowAttributes(ghost, 0, 0, LWA_ALPHA);
    ShowWindow(ad, SW_SHOWNA);
    ShowWindow(ghost, SW_SHOWNA);
    HWND host = MakeParent(false);

    GhostEngine eng(s);
    CountingListener l;
    eng.setListener(&l);
    eng.start(host);
    const auto& t = eng.tracked();
    EXPECT_TRUE(t.count(ad) && t.at(ad).kind == FixInfo::Kind::AnyDesk)
        << "an AnyDesk session window is listed as a case of its own";
    EXPECT_TRUE(t.count(ghost) && t.at(ghost).kind == FixInfo::Kind::Ghost) << "a ghost is listed as a ghost";
    EXPECT_TRUE(eng.ghostCount() >= 2 && l.changes >= 2) << "both count and both notify the listener";
    // Both belong to this process, so they are one program with one switch.
    EXPECT_TRUE(t.count(ad) && t.count(ghost) && t.at(ad).disableKey() == t.at(ghost).disableKey() &&
                t.at(ad).disableKey().find(L'|') == std::wstring::npos && t.at(ad).disableKey() != L"?")
        << "windows are switched off per program, AnyDesk windows and ghosts alike";
    EXPECT_TRUE(t.count(ad) && eng.trackCursorWindow(ad) == &t.at(ad)) << "trackCursorWindow finds the tracked window";
    EXPECT_TRUE(eng.trackCursorWindow(ghost) == nullptr) << "a ghost is not an AnyDesk window";
    EXPECT_TRUE(eng.trackCursorWindow(host) == nullptr) << "an ordinary window is not tracked";

    // Hidden (the app minimized): stays listed, marked, and comes back unmarked.
    // WhatsApp does not only hide its ghost when minimized, it also parks it at
    // -32000,-32000, where Windows keeps minimized windows - off every screen.
    RECT shown{};
    GetWindowRect(ghost, &shown);
    ShowWindow(ghost, SW_HIDE);
    SetWindowPos(ghost, nullptr, -32000, -32000, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    ShowWindow(ad, SW_HIDE);
    eng.tick();
    EXPECT_TRUE(t.count(ghost) && t.at(ghost).hidden) << "a hidden ghost parked off screen stays listed, marked hidden";
    EXPECT_TRUE(t.count(ad) && t.at(ad).hidden) << "a hidden AnyDesk window stays listed, marked hidden";
    SetWindowPos(ghost, nullptr, shown.left, shown.top, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    ShowWindow(ghost, SW_SHOWNA);
    eng.tick();
    EXPECT_TRUE(t.count(ghost) && !t.at(ghost).hidden) << "shown again, the ghost is no longer marked";

    // The title follows the window (a session name, an unread count). The name
    // event skips our own process, so this is the tick's backstop.
    const int beforeTitle = l.changes;
    SetWindowTextW(ghost, L"DeGhoster-EngineGhost (3)");
    eng.tick();
    EXPECT_TRUE(t.count(ghost) && t.at(ghost).title == L"DeGhoster-EngineGhost (3)" && l.changes > beforeTitle)
        << "a changed title is picked up and notified";
    eng.tick();
    EXPECT_TRUE(l.changes == beforeTitle + 1) << "an unchanged title does not notify again";

    // The cursor can reach a new AnyDesk window before any of its events do.
    HWND ad2 = MakeTopLevel(L"ad_win#9", L"987 654 321 - AnyDesk", 0);
    ShowWindow(ad2, SW_SHOWNA);
    EXPECT_TRUE(eng.trackCursorWindow(ad2) != nullptr && t.count(ad2))
        << "trackCursorWindow picks up a new AnyDesk window";

    // A program hosting the RDP control: listed is its top-level window. mstsc
    // creates the control while its window is still hidden.
    HWND rdp = MakeTopLevel(L"DeGhosterTest_RdpHost", L"server - Remote Desktop Connection", 0);
    HWND rdpMain = MakeChain(rdp, {L"UIMainClass"});
    HWND ih = MakeChain(rdpMain, {L"UIContainerClass", L"IHWindowClass"});
    EXPECT_TRUE(CursorOverlay::IsRdpInputWindow(ih)) << "the live chain is an RDP input window";
    EXPECT_TRUE(!CursorOverlay::IsRdpInputWindow(rdpMain)) << "its main window is not";
    EXPECT_TRUE(eng.trackCursorWindow(rdp) == nullptr && !t.count(rdp)) << "a hidden RDP host is not listed";
    ShowWindow(rdp, SW_SHOWNA);
    const FixInfo* fr = eng.trackCursorWindow(rdp);
    EXPECT_TRUE(fr && fr->kind == FixInfo::Kind::Rdp && t.count(rdp))
        << "a shown RDP host is listed as a case of its own";
    EXPECT_TRUE(!t.count(ih) && !t.count(rdpMain)) << "the host window is listed, not the control's windows";
    const size_t listed = t.size();
    EXPECT_TRUE(eng.trackCursorWindow(ih) == nullptr && t.size() == listed)
        << "the cursor over the control's input window adds nothing to the listed host";
    EXPECT_TRUE(t.count(rdp) && t.count(ad2) && t.at(rdp).disableKey() == t.at(ad2).disableKey())
        << "an RDP window is switched per program like every other case";

    // The same classes in a wrong chain are no RDP control.
    HWND bad1 = MakeTopLevel(L"DeGhosterTest_RdpBad1", L"bad 1", 0);
    MakeChain(bad1, {L"UIContainerClass", L"UIMainClass", L"IHWindowClass"});
    HWND bad2 = MakeTopLevel(L"DeGhosterTest_RdpBad2", L"bad 2", 0);
    MakeChain(bad2, {L"UIMainClass", L"IHWindowClass"});
    ShowWindow(bad1, SW_SHOWNA);
    ShowWindow(bad2, SW_SHOWNA);
    EXPECT_TRUE(eng.trackCursorWindow(bad1) == nullptr) << "the parents in another order are no RDP control";
    EXPECT_TRUE(eng.trackCursorWindow(bad2) == nullptr) << "an input window without its container is no RDP control";

    // A RemoteApp window (WSLg): a top-level window of class RAIL_WINDOW with no
    // control below it. Listed once shown, kept without an input window.
    HWND rail = MakeTopLevel(L"RAIL_WINDOW", L"HexChat (Debian)", 0);
    HWND railChild = MakeChain(rail, {L"DeGhosterTest_RailChild"});
    EXPECT_TRUE(CursorOverlay::IsRailWindow(rail)) << "a top-level RAIL_WINDOW is a RemoteApp window";
    EXPECT_TRUE(!CursorOverlay::IsRailWindow(railChild) && !CursorOverlay::IsRailWindow(rdp) &&
                !CursorOverlay::IsRailWindow(nullptr))
        << "a child of it, another class or null is not";
    EXPECT_TRUE(eng.trackCursorWindow(rail) == nullptr && !t.count(rail)) << "a hidden RemoteApp window is not listed";
    ShowWindow(rail, SW_SHOWNA);
    const FixInfo* frl = eng.trackCursorWindow(rail);
    EXPECT_TRUE(frl && frl->kind == FixInfo::Kind::Rdp && t.count(rail))
        << "a shown RemoteApp window is listed as an RDP case";
    EXPECT_TRUE(t.count(rail) && t.count(ad2) && t.at(rail).disableKey() == t.at(ad2).disableKey())
        << "a RemoteApp window is switched per program like every other case";
    eng.tick();
    EXPECT_TRUE(t.count(rail)) << "a RemoteApp window stays listed although it holds no RDP control";
    DestroyWindow(rail);
    eng.tick();
    EXPECT_TRUE(!t.count(rail)) << "a destroyed RemoteApp window leaves the list";

    // A connection manager closing its last session keeps its window, which is
    // then no RDP window any more.
    DestroyWindow(rdpMain);
    eng.tick();
    EXPECT_TRUE(!t.count(rdp)) << "an RDP host without a control leaves the list";
    DestroyWindow(rdp);
    DestroyWindow(bad1);
    DestroyWindow(bad2);

    // Gone, or no longer a ghost: dropped.
    DestroyWindow(ad);
    eng.tick();
    EXPECT_TRUE(!t.count(ad) && t.count(ad2)) << "a destroyed AnyDesk window leaves the list, the other stays";
    SetLayeredWindowAttributes(ghost, 0, 255, LWA_ALPHA);
    eng.tick();
    EXPECT_TRUE(!t.count(ghost)) << "a window that stops being a ghost leaves the list";

    // A ghost that is already cloaked (by someone else) is not one to fix.
    HWND hidden = MakeTopLevel(L"Chrome_WidgetWin_1", L"DeGhoster-CloakedGhost", WS_EX_LAYERED);
    SetLayeredWindowAttributes(hidden, 0, 0, LWA_ALPHA);
    ShowWindow(hidden, SW_SHOWNA);
    BOOL cloak = TRUE;
    DwmSetWindowAttribute(hidden, DWMWA_CLOAK, &cloak, sizeof(cloak));
    eng.tick();
    EXPECT_TRUE(!t.count(hidden)) << "an already cloaked window is not listed";

    // Late hook replies. A "cloaked" for a window that is no longer tracked but
    // still alive is taken back; an "uncloaked" for a tracked window that is
    // gone drops it from the list.
    const int before = l.changes;
    eng.onCloaked(hidden);
    EXPECT_TRUE(!t.count(hidden)) << "a late cloak reply does not track the window";
    HWND gone = MakeTopLevel(L"ad_win#9", L"555 - AnyDesk", 0);
    ShowWindow(gone, SW_SHOWNA);
    EXPECT_TRUE(eng.trackCursorWindow(gone) != nullptr) << "a further AnyDesk window is tracked";
    DestroyWindow(gone); // no tick in between: still listed
    eng.onUncloaked(gone);
    EXPECT_TRUE(!t.count(gone) && l.changes > before) << "an uncloak reply for a destroyed window drops it";
    DestroyWindow(hidden);

    eng.stop(500);
    DestroyWindow(ad2);
    DestroyWindow(ghost);
    DestroyWindow(host);
    RegDeleteTreeW(HKEY_CURRENT_USER, root.c_str());
}

// The engine with cloaking on, injecting into this very thread.
TEST(GhostEngine, GhostEngineInject)
{
    std::wstring root = L"Software\\DeGhoster_Test_GI_" + std::to_wstring(GetCurrentProcessId());
    SetEnvironmentVariableW(L"DEGHOSTER_SETTINGS_ROOT", root.c_str());
    RegDeleteTreeW(HKEY_CURRENT_USER, root.c_str());
    Settings s;
    s.load();
    HWND host = MakeParent(false);

    // A ghost, and windows that are almost one.
    HWND ghost = MakeTopLevel(L"Chrome_WidgetWin_1", L"DeGhoster-InjectGhost", WS_EX_LAYERED);
    SetLayeredWindowAttributes(ghost, 0, 0, LWA_ALPHA);
    HWND noAlpha = MakeTopLevel(L"Chrome_WidgetWin_1", L"DeGhoster-NoAlpha", WS_EX_LAYERED);
    HWND otherClass = MakeTopLevel(L"DeGhosterTest_NotChrome", L"DeGhoster-OtherClass", WS_EX_LAYERED);
    SetLayeredWindowAttributes(otherClass, 0, 0, LWA_ALPHA);
    HWND empty =
        CreateWindowExW(WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, L"Chrome_WidgetWin_1", L"DeGhoster-Empty",
                        WS_POPUP, 60, 60, 0, 0, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    SetLayeredWindowAttributes(empty, 0, 0, LWA_ALPHA);
    const int vx = GetSystemMetrics(SM_XVIRTUALSCREEN), vy = GetSystemMetrics(SM_YVIRTUALSCREEN);
    HWND away = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, L"Chrome_WidgetWin_1",
                                L"DeGhoster-OffScreen", WS_POPUP, vx - 400, vy - 400, 200, 100, nullptr, nullptr,
                                GetModuleHandleW(nullptr), nullptr);
    SetLayeredWindowAttributes(away, 0, 0, LWA_ALPHA);
    for (HWND h : {ghost, noAlpha, otherClass, empty, away})
        ShowWindow(h, SW_SHOWNA);

    {
        GhostEngine eng(s);
        eng.start(host);
        const auto& t = eng.tracked();
        EXPECT_TRUE(t.count(ghost) == 1) << "the ghost is listed";
        EXPECT_TRUE(!t.count(noAlpha)) << "a layered window without alpha attributes is not";
        EXPECT_TRUE(!t.count(otherClass)) << "a transparent window of another class is not";
        EXPECT_TRUE(!t.count(empty)) << "an empty transparent window is not";
        EXPECT_TRUE(!t.count(away)) << "a transparent window off every screen is not";

        // The helper comes up, the engine sends the cloak request, the hook acts.
        for (int i = 0; i < 200 && Cloaked(ghost) != 1; ++i) {
            eng.tick();
            PumpUntilCloaked(ghost, 1, 25);
        }
        EXPECT_TRUE(Cloaked(ghost) == 1) << "the engine has the ghost cloaked through a helper";
        eng.refreshAll(); // the reply is still outstanding: nothing is sent twice
        EXPECT_TRUE(Cloaked(ghost) == 1) << "a refresh while the request is pending changes nothing";
        eng.onCloaked(ghost); // the reply the host window routes in the app

        // No longer a ghost: released, and our cloak taken back.
        SetLayeredWindowAttributes(ghost, 0, 255, LWA_ALPHA);
        eng.tick();
        EXPECT_TRUE(!t.count(ghost)) << "a cloaked window that stops being a ghost leaves the list";
        EXPECT_TRUE(PumpUntilCloaked(ghost, 0, 2000)) << "and is revealed again";
        eng.stop(500);
    }

    // A helper that cannot hook (its DLL is gone): the program goes on cooldown,
    // and neither its listed ghost nor a new one starts a helper meanwhile.
    const std::wstring dll = proc::ExeDir() + L"DeGhoster.Hook64.dll";
    const std::wstring hidden = dll + L".unittesthidden";
    if (Check(MoveFileExW(dll.c_str(), hidden.c_str(), MOVEFILE_REPLACE_EXISTING) != FALSE, "hook DLL moved aside")) {
        SetLayeredWindowAttributes(ghost, 0, 0, LWA_ALPHA);
        GhostEngine eng(s);
        eng.start(host);
        const auto& t = eng.tracked();
        for (int i = 0; i < 100 && proc::HelperRunning(); ++i)
            Sleep(50);
        Sleep(200);
        eng.tick(); // reaps the dead helper and retries the ghost: cooldown
        EXPECT_TRUE(t.count(ghost) && !proc::HelperRunning()) << "the ghost stays listed, no new helper is started";
        HWND second = MakeTopLevel(L"Chrome_WidgetWin_1", L"DeGhoster-SecondGhost", WS_EX_LAYERED);
        SetLayeredWindowAttributes(second, 0, 0, LWA_ALPHA);
        ShowWindow(second, SW_SHOWNA);
        eng.tick();
        EXPECT_TRUE(!t.count(second)) << "a further ghost of the program waits for the cooldown";
        eng.stop(500);
        DestroyWindow(second);
        MoveFileExW(hidden.c_str(), dll.c_str(), MOVEFILE_REPLACE_EXISTING);
    }

    for (HWND h : {ghost, noAlpha, otherClass, empty, away, host})
        DestroyWindow(h);
    RegDeleteTreeW(HKEY_CURRENT_USER, root.c_str());
}
