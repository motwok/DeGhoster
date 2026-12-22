// Copyright (c) Emmo Emminghaus. SPDX-License-Identifier: AGPL-3.0-or-later
#include "support.h"

#include <oleacc.h>

#pragma comment(lib, "oleacc.lib")
#pragma comment(lib, "oleaut32.lib")

// What a screen reader gets for a control.
struct Told {
    long role = 0, state = 0;
    std::wstring name, value;
};

static Told Ask(HWND h)
{
    Told t;
    IAccessible* a = nullptr;
    if (FAILED(AccessibleObjectFromWindow(h, (DWORD)OBJID_CLIENT, IID_PPV_ARGS(&a))))
        return t;
    VARIANT self{}, v{};
    self.vt = VT_I4;
    if (SUCCEEDED(a->get_accRole(self, &v)))
        t.role = v.lVal;
    if (SUCCEEDED(a->get_accState(self, &v)))
        t.state = v.lVal;
    BSTR s = nullptr;
    if (a->get_accName(self, &s) == S_OK && s)
        t.name = s;
    SysFreeString(s);
    s = nullptr;
    if (a->get_accValue(self, &s) == S_OK && s)
        t.value = s;
    SysFreeString(s);
    a->Release();
    return t;
}

TEST(Controls, Tell_a_screen_reader_role_state_and_value)
{
    HINSTANCE inst = GetModuleHandleW(nullptr);
    ui::RegisterControls(inst);
    HWND parent = MakeParent(false);
    HWND tg = CreateWindowExW(0, ui::kToggleClass, L"Switch", WS_CHILD | WS_VISIBLE, 10, 10, 300, 32, parent, nullptr,
                              inst, nullptr);
    HWND sl = CreateWindowExW(0, ui::kSliderClass, L"Zoom", WS_CHILD | WS_VISIBLE, 10, 50, 400, 32, parent, nullptr,
                              inst, nullptr);
    SendMessageW(tg, BM_SETCHECK, BST_CHECKED, 0);
    Told t = Ask(tg);
    EXPECT_EQ(t.role, ROLE_SYSTEM_CHECKBUTTON);
    EXPECT_EQ(t.name, L"Switch");
    EXPECT_TRUE(t.state & STATE_SYSTEM_CHECKED) << "a switch that is on is checked";
    Key(tg, VK_SPACE);
    EXPECT_FALSE(Ask(tg).state & STATE_SYSTEM_CHECKED) << "switched off with the keyboard";
    SetFocus(tg);
    EXPECT_TRUE(Ask(tg).state & STATE_SYSTEM_FOCUSED) << "the focus is told";
    EnableWindow(tg, FALSE);
    EXPECT_TRUE(Ask(tg).state & STATE_SYSTEM_UNAVAILABLE) << "greyed out";

    SendMessageW(sl, ui::SLM_SETRANGE, 100, 600);
    SendMessageW(sl, ui::SLM_SETPOS, 250, 0);
    t = Ask(sl);
    EXPECT_EQ(t.role, ROLE_SYSTEM_SLIDER);
    EXPECT_EQ(t.name, L"Zoom");
    EXPECT_EQ(t.value, L"250 %");
    Key(sl, VK_END);
    EXPECT_EQ(Ask(sl).value, L"600 %");
    DestroyWindow(parent);
}

TEST(Controls, Control)
{
    HINSTANCE inst = GetModuleHandleW(nullptr);
    ui::RegisterControls(inst);
    ui::RegisterControls(inst); // idempotent
    Theme theme = Theme::current();
    HFONT font = (HFONT)GetStockObject(DEFAULT_GUI_FONT);

    for (int rtl = 0; rtl < 2; ++rtl) {
        HWND parent = MakeParent(rtl != 0);
        HWND tg = CreateWindowExW(0, ui::kToggleClass, L"Switch", WS_CHILD | WS_VISIBLE | WS_TABSTOP, 10, 10, 300, 32,
                                  parent, (HMENU)(UINT_PTR)7, inst, nullptr);
        HWND sl = CreateWindowExW(0, ui::kSliderClass, L"Zoom", WS_CHILD | WS_VISIBLE | WS_TABSTOP, 10, 50, 400, 32,
                                  parent, (HMENU)(UINT_PTR)8, inst, nullptr);
        SendMessageW(tg, ui::CTL_SETTHEME, 0, (LPARAM)&theme);
        SendMessageW(sl, ui::CTL_SETTHEME, 0, (LPARAM)&theme);
        SendMessageW(tg, WM_SETFONT, (WPARAM)font, TRUE);
        SendMessageW(sl, WM_SETFONT, (WPARAM)font, TRUE);
        EXPECT_TRUE((HFONT)SendMessageW(tg, WM_GETFONT, 0, 0) == font) << "controls keep their font";

        // Toggle
        g_commands = 0;
        EXPECT_TRUE(SendMessageW(tg, BM_GETCHECK, 0, 0) == BST_UNCHECKED) << "toggle starts unchecked";
        SendMessageW(tg, BM_SETCHECK, BST_CHECKED, 0);
        EXPECT_TRUE(SendMessageW(tg, BM_GETCHECK, 0, 0) == BST_CHECKED && g_commands == 0)
            << "BM_SETCHECK sets the state without notifying";
        Key(tg, VK_SPACE);
        EXPECT_TRUE(SendMessageW(tg, BM_GETCHECK, 0, 0) == BST_UNCHECKED && g_commands == 1)
            << "Space flips the toggle and notifies the parent";
        EXPECT_TRUE(SendMessageW(tg, WM_GETDLGCODE, 0, 0) == DLGC_WANTCHARS) << "toggle wants chars";
        SendMessageW(tg, WM_CHAR, L' ', 0);
        Key(tg, VK_RETURN); // ignored
        SendMessageW(tg, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(20, 16));
        SendMessageW(tg, WM_LBUTTONUP, 0, MAKELPARAM(20, 16));
        EXPECT_TRUE(SendMessageW(tg, BM_GETCHECK, 0, 0) == BST_CHECKED && g_commands == 2)
            << "a click flips the toggle";
        SendMessageW(tg, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(20, 16));
        SendMessageW(tg, WM_LBUTTONUP, 0, MAKELPARAM(900, 16));
        EXPECT_TRUE(g_commands == 2) << "releasing outside the toggle does not flip it";

        g_scrolls = 0;
        SendMessageW(sl, ui::SLM_SETRANGE, 100, 600);
        SendMessageW(sl, ui::SLM_SETSTEP, 10, 50);
        SendMessageW(sl, ui::SLM_SETPOS, 250, 0);
        EXPECT_TRUE(Pos(sl) == 250 && g_scrolls == 0) << "SLM_SETPOS sets without notifying";
        SendMessageW(sl, ui::SLM_SETPOS, 9999, 0);
        EXPECT_TRUE(Pos(sl) == 600) << "SLM_SETPOS clamps";
        SendMessageW(sl, ui::SLM_SETPOS, 250, 0);
        EXPECT_TRUE(SendMessageW(sl, WM_GETDLGCODE, 0, 0) == DLGC_WANTARROWS) << "slider wants the arrow keys";
        Key(sl, VK_RIGHT);
        EXPECT_TRUE(Pos(sl) == (rtl ? 240 : 260))
            << (rtl ? "Right lowers the value under RTL" : "Right raises the value");
        Key(sl, VK_LEFT);
        EXPECT_TRUE(Pos(sl) == 250) << "Left undoes Right";
        Key(sl, VK_UP);
        EXPECT_TRUE(Pos(sl) == 260) << "Up raises by a step";
        Key(sl, VK_DOWN);
        EXPECT_TRUE(Pos(sl) == 250) << "Down lowers by a step";
        Key(sl, VK_PRIOR);
        EXPECT_TRUE(Pos(sl) == 300) << "PgUp raises by a page";
        Key(sl, VK_NEXT);
        EXPECT_TRUE(Pos(sl) == 250) << "PgDn lowers by a page";
        Key(sl, VK_END);
        EXPECT_TRUE(Pos(sl) == 600) << "End jumps to the maximum";
        Key(sl, VK_END); // no change, no notification
        Key(sl, VK_HOME);
        EXPECT_TRUE(Pos(sl) == 100) << "Home jumps to the minimum";
        Key(sl, VK_TAB); // not handled
        EXPECT_TRUE(g_scrolls == 8) << "every change (and only a change) notifies the parent";
        SendMessageW(sl, WM_MOUSEWHEEL, MAKEWPARAM(0, WHEEL_DELTA), 0);
        EXPECT_TRUE(Pos(sl) == 110) << "the wheel moves by a step";
        SendMessageW(sl, WM_MOUSEWHEEL, MAKEWPARAM(0, (WORD)-WHEEL_DELTA), 0);
        EXPECT_TRUE(Pos(sl) == 100) << "the wheel moves back";

        // Mouse: press at the far end, drag to the start, release.
        SendMessageW(sl, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(330, 16));
        const int dragged = Pos(sl);
        EXPECT_TRUE(dragged > 500) << "pressing near the end of the track jumps there";
        SendMessageW(sl, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(0, 16));
        EXPECT_TRUE(Pos(sl) == 100) << "dragging to the start reaches the minimum";
        SendMessageW(sl, WM_LBUTTONUP, 0, MAKELPARAM(0, 16));
        SendMessageW(sl, WM_MOUSEMOVE, 0, MAKELPARAM(330, 16));
        EXPECT_TRUE(Pos(sl) == 100) << "moving without the button does nothing";
        SendMessageW(sl, WM_CAPTURECHANGED, 0, 0);

        // Paint in every state: focused, disabled, checked and unchecked.
        SetFocus(tg);
        SendMessageW(tg, WM_UPDATEUISTATE, MAKEWPARAM(UIS_CLEAR, UISF_HIDEFOCUS), 0);
        UpdateWindow(tg);
        SetFocus(sl);
        SendMessageW(sl, WM_UPDATEUISTATE, MAKEWPARAM(UIS_CLEAR, UISF_HIDEFOCUS), 0);
        UpdateWindow(sl);
        EnableWindow(tg, FALSE);
        EnableWindow(sl, FALSE);
        SendMessageW(tg, BM_SETCHECK, BST_UNCHECKED, 0);
        SetWindowTextW(tg, L"Switch (off)");
        RedrawWindow(parent, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN | RDW_UPDATENOW);
        EXPECT_TRUE(SendMessageW(tg, WM_ERASEBKGND, 0, 0) == 1) << "controls skip background erasing";
        Pump();

        DestroyWindow(parent);
    }
}

TEST(Controls, ControlFailure)
{
    ui::RegisterControls(GetModuleHandleW(nullptr));
    // A top-level control gets messages before WM_NCCREATE gives it its state.
    for (const wchar_t* cls : {ui::kToggleClass, ui::kSliderClass}) {
        HWND h = CreateWindowExW(WS_EX_TOOLWINDOW, cls, L"", WS_OVERLAPPEDWINDOW, 0, 0, 40, 20, nullptr, nullptr,
                                 GetModuleHandleW(nullptr), nullptr);
        EXPECT_TRUE(h != nullptr) << "a control can live as a top-level window";
        if (h) {
            SendMessageW(h, WM_CHAR, L'a', 0);
            DestroyWindow(h);
        }
    }
}
