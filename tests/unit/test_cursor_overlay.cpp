// Copyright (c) Emmo Emminghaus. SPDX-License-Identifier: AGPL-3.0-or-later
#include "support.h"

// This process's top-level window of a class (a running DeGhoster has its own).
static HWND FindOwnWindow(const wchar_t* cls)
{
    for (HWND h = FindWindowExW(nullptr, nullptr, cls, nullptr); h; h = FindWindowExW(nullptr, h, cls, nullptr)) {
        DWORD pid = 0;
        GetWindowThreadProcessId(h, &pid);
        if (pid == GetCurrentProcessId())
            return h;
    }
    return nullptr;
}

TEST(CursorOverlay, Basics)
{
    CursorOverlay ov;
    EXPECT_TRUE(ov.create(GetModuleHandleW(nullptr))) << "the overlay window is created";
    EXPECT_TRUE(ov.create(GetModuleHandleW(nullptr))) << "create is idempotent";
    HWND w = FindOwnWindow(L"DeGhosterCursorOverlay");
    EXPECT_TRUE(w != nullptr) << "the overlay has its own window class";
    if (w) {
        const LONG_PTR ex = GetWindowLongPtrW(w, GWL_EXSTYLE);
        const LONG_PTR need = WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW;
        EXPECT_TRUE((ex & need) == need) << "the overlay is layered, click-through, topmost, no-activate, tool window";
        EXPECT_TRUE(SendMessageW(w, WM_NCHITTEST, 0, 0) == HTTRANSPARENT) << "the overlay never takes a hit test";
        EXPECT_TRUE(SendMessageW(w, WM_MOUSEACTIVATE, 0, 0) == MA_NOACTIVATE) << "the overlay never activates";
        DWORD affinity = 0xFF;
        EXPECT_TRUE(GetWindowDisplayAffinity(w, &affinity) && affinity == WDA_NONE)
            << "the overlay is captured normally while it shows nothing inverting";
    }
    EXPECT_TRUE(ov.invertsForReal()) << "this Windows lets the overlay invert for real";
    SendMessageW(w, WM_TIMER, 1, 0); // a refresh tick with nothing shown stops itself
    // The cursor is not over a session window here, so it must stay hidden -
    // unless the developer's own AnyDesk or RDP session happens to be under it.
    ov.setZoom(300);
    ov.setEnabled(true);
    Pump();
    POINT pt{};
    GetCursorPos(&pt);
    HWND under = WindowFromPoint(pt);
    wchar_t rootCls[64] = L"";
    if (under)
        GetClassNameW(GetAncestor(under, GA_ROOT), rootCls, 64);
    if (!CursorOverlay::IsRdpInputWindow(under) && !CursorOverlay::IsAnyDeskClass(rootCls) &&
        !CursorOverlay::IsRailClass(rootCls))
        EXPECT_TRUE(!ov.visible()) << "enabled but not over a session: hidden";
    ov.setSessionLocked(true);
    EXPECT_TRUE(!ov.visible()) << "locked: hidden";
    ov.setSessionLocked(false);
    ov.setEnabled(false);
    EXPECT_TRUE(!ov.visible()) << "disabled: hidden";
    ov.refresh(); // a window switched while the overlay is off
    EXPECT_TRUE(!ov.visible()) << "a refresh while disabled keeps it hidden";
    ov.destroy();
    ov.destroy(); // idempotent
    EXPECT_TRUE(FindOwnWindow(L"DeGhosterCursorOverlay") == nullptr) << "destroy removes the window";
}

// ---- The overlay over a session window of this process ----------------------

static HCURSOR g_testCursor = nullptr;

static LRESULT CALLBACK SessionProc(HWND h, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_SETCURSOR) {
        SetCursor(g_testCursor);
        return TRUE;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

static HWND MakeSession(int x, int y)
{
    WNDCLASSEXW wc{sizeof(wc)};
    wc.lpfnWndProc = SessionProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"ad_win#7";
    RegisterClassExW(&wc); // fails harmlessly when already registered
    HWND h = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST, wc.lpszClassName, L"Unit test - AnyDesk", WS_POPUP, x, y,
                             300, 300, nullptr, nullptr, wc.hInstance, nullptr);
    ShowWindow(h, SW_SHOWNOACTIVATE);
    UpdateWindow(h);
    return h;
}

// 32 x 32 monochrome: a black block, and with `inverting` an inverting one.
static HCURSOR MakeTestCursor(bool inverting, int blockRows)
{
    BYTE andBits[128], xorBits[128];
    for (int i = 0; i < 128; ++i) {
        const int row = i / 4;
        andBits[i] = row < blockRows ? 0x00 : 0xFF;
        xorBits[i] = 0x00;
        if (inverting && row >= blockRows && row < 2 * blockRows) {
            andBits[i] = 0xFF;
            xorBits[i] = 0xFF;
        }
    }
    return CreateCursor(GetModuleHandleW(nullptr), 0, 0, 32, 32, andBits, xorBits);
}

// A cursor whose picture cannot be read: a mask of a single row.
static HCURSOR MakeUnreadableCursor()
{
    const WORD bits[1] = {0};
    ICONINFO ii{FALSE, 0, 0, CreateBitmap(1, 1, 1, 1, bits), nullptr};
    HCURSOR c = (HCURSOR)CreateIconIndirect(&ii);
    DeleteObject(ii.hbmMask);
    return c;
}

// Shows `c` over `session` and lets the overlay look at it.
static void Hover(CursorOverlay& ov, HWND session, HCURSOR c, int dx = 0)
{
    g_testCursor = c;
    RECT r;
    GetWindowRect(session, &r);
    SetCursorPos(r.left + 100 + dx, r.top + 100);
    SetCursorPos(r.left + 101 + dx, r.top + 101);
    for (int i = 0; i < 5; ++i) {
        Pump();
        Sleep(20);
    }
    ov.refresh();
}

static HBITMAP WINAPI DibFails(HDC, const BITMAPINFO*, UINT, void**, HANDLE, DWORD)
{
    return nullptr;
}
static BOOL WINAPI MagFails()
{
    return FALSE;
}

TEST(CursorOverlay, CursorOverlaySession)
{
    HINSTANCE inst = GetModuleHandleW(nullptr);
    {
        CreationTrap trap(L"DeGhosterCursorOverlay", true);
        CursorOverlay ov;
        EXPECT_TRUE(!ov.create(inst)) << "no overlay when Windows refuses its window";
    }
    {
        CreationTrap trap(L"DeGhosterCursorOverlayXor", false, WS_EX_LAYERED);
        CursorOverlay ov;
        EXPECT_TRUE(ov.create(inst) && !ov.invertsForReal())
            << "without a layered XOR window the overlay cannot invert";
        ov.destroy();
    }
    {
        CursorOverlay ov;
        ov.create(inst);
        HWND w = FindOwnWindow(L"DeGhosterCursorOverlay");
        EXPECT_TRUE(SendMessageW(w, WM_SETTINGCHANGE, SPI_SETCURSORS, 0) == 0)
            << "a new pointer scheme is taken note of";
        ov.destroy();
    }

    HWND a = MakeSession(200, 200);
    HWND b = MakeSession(520, 200);
    HCURSOR plain = MakeTestCursor(false, 8);
    HCURSOR inverting = MakeTestCursor(true, 6);
    HCURSOR unreadable = MakeUnreadableCursor();
    POINT before{};
    GetCursorPos(&before);

    CursorOverlay ov;
    ov.create(inst);
    ov.setZoom(200);
    ov.setEnabled(true);
    Hover(ov, a, plain);
    CURSORINFO ci{sizeof(ci)};
    GetCursorInfo(&ci);
    if (!(ci.flags & CURSOR_SHOWING) || ci.hCursor != plain || !ov.visible()) {
        std::printf("  [skip] no visible mouse cursor on this desktop\n");
    } else {
        EXPECT_TRUE(ov.visible()) << "the overlay shows over a session window of this process";
        Hover(ov, a, nullptr);
        EXPECT_TRUE(!ov.visible()) << "a hidden cursor hides the overlay";
        EXPECT_TRUE(unreadable != nullptr) << "an unreadable cursor can be made";
        Hover(ov, a, unreadable);
        EXPECT_TRUE(!ov.visible()) << "a cursor whose picture cannot be read hides the overlay";

        Hover(ov, a, inverting);
        EXPECT_TRUE(ov.visible()) << "an inverting cursor is shown";
        HWND x = FindOwnWindow(L"DeGhosterCursorOverlayXor");
        RedrawWindow(x, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW);
        ov.setZoom(300); // a new size for the XOR picture
        EXPECT_TRUE(ov.visible()) << "and re-drawn at another zoom";

        // Straight from one session window into the other, automatic zoom on.
        ov.setAuto(true);
        Hover(ov, a, plain);
        Hover(ov, b, plain);
        EXPECT_TRUE(ov.visible()) << "the overlay follows into the next session window";
        ov.setAuto(false);

        sys::CreateDIBSection = DibFails;
        ov.setZoom(400);
        Hover(ov, a, inverting, 3);
        sys::CreateDIBSection = ::CreateDIBSection;
        EXPECT_TRUE(ov.visible()) << "without memory for the XOR picture the overlay still shows";
        ov.destroy();

        // The real cursor cannot be hidden: the overlay shows anyway.
        sys::MagInitialize = MagFails;
        CursorOverlay noMag;
        noMag.create(inst);
        noMag.setEnabled(true);
        Hover(noMag, a, plain);
        EXPECT_TRUE(noMag.visible()) << "without the magnifier the overlay shows over the small cursor";
        noMag.destroy();
        sys::MagInitialize = ::MagInitialize;

        // An overlay that cannot invert draws inverting pixels with an outline,
        // and one whose window cannot take a picture stays hidden.
        {
            CreationTrap trap(L"DeGhosterCursorOverlayXor", true);
            CursorOverlay outline;
            outline.create(inst);
            outline.setEnabled(true);
            Hover(outline, a, inverting);
            EXPECT_TRUE(outline.visible()) << "inverting pixels get an outline where they cannot invert";
            outline.destroy();
        }
        {
            CreationTrap trap(L"DeGhosterCursorOverlay", false, WS_EX_LAYERED);
            CursorOverlay broken;
            broken.create(inst);
            broken.setEnabled(true);
            Hover(broken, a, plain);
            EXPECT_TRUE(!broken.visible()) << "an overlay window that cannot show a picture stays hidden";
            broken.destroy();
        }
    }
    ov.destroy();
    g_testCursor = nullptr;
    SetCursorPos(before.x, before.y);
    DestroyWindow(a);
    DestroyWindow(b);
    DestroyCursor(plain);
    DestroyCursor(inverting);
    if (unreadable)
        DestroyCursor(unreadable);
}
