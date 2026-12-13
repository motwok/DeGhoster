// Copyright (c) Emmo Emminghaus. SPDX-License-Identifier: AGPL-3.0-or-later
// Shared helpers of the unit tests.
#pragma once

#include <windows.h>
#include <dwmapi.h>
#include <string>
#include <vector>
#include <cstdio>
#include <climits>
#include <tlhelp32.h>

#include "Settings.h"
#include "Theme.h"
#include "Hook.h"
#include "ProcessUtil.h"
#include "HookInjector.h"
#include "CursorImage.h"
#include "AutoZoom.h"
#include "CursorOverlay.h"
#include "Controls.h"
#include "SettingsWindow.h"
#include "InfoWindow.h"
#include "GhostEngine.h"
#include "Gfx.h"
#include "Loc.h"
#include "PopupMenu.h"
#include "Autostart.h"
#include "Sys.h"

#include <functional>
#include <uxtheme.h>

#include <commctrl.h>

#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "dwmapi.lib")

#include <gtest/gtest.h>

// For a check whose result decides whether the rest of a test can run.
inline bool Check(bool cond, const char* what)
{
    EXPECT_TRUE(cond) << what;
    return cond;
}

// ---- in-process UI: the owner-drawn controls, the settings and About windows --

inline int g_commands = 0, g_scrolls = 0, g_settingsChanged = 0;
inline LRESULT CALLBACK ParentProc(HWND h, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_COMMAND && HIWORD(wp) == BN_CLICKED) {
        ++g_commands;
        return 0;
    }
    if (msg == WM_HSCROLL) {
        ++g_scrolls;
        return 0;
    }
    if (msg == SettingsWindow::WM_SETTINGS_CHANGED) {
        ++g_settingsChanged;
        return 0;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

inline void Pump()
{
    MSG m;
    while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) {
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
}

// A parent that is on screen (so the children really paint) but invisible.
inline HWND MakeParent(bool rtl)
{
    static bool reg = false;
    if (!reg) {
        WNDCLASSEXW wc{sizeof(wc)};
        wc.lpfnWndProc = ParentProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpszClassName = L"DeGhosterTestParent";
        RegisterClassExW(&wc);
        reg = true;
    }
    HWND p = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | (rtl ? WS_EX_LAYOUTRTL : 0),
                             L"DeGhosterTestParent", L"", WS_POPUP, 0, 0, 500, 120, nullptr, nullptr,
                             GetModuleHandleW(nullptr), nullptr);
    SetLayeredWindowAttributes(p, 0, 1, LWA_ALPHA);
    ShowWindow(p, SW_SHOWNOACTIVATE);
    return p;
}

inline void Key(HWND h, WPARAM vk)
{
    SendMessageW(h, WM_KEYDOWN, vk, 0);
}
inline int Pos(HWND s)
{
    return (int)SendMessageW(s, ui::SLM_GETPOS, 0, 0);
}

inline int Cloaked(HWND h)
{
    int v = 0;
    return DwmGetWindowAttribute(h, DWMWA_CLOAKED, &v, sizeof(v)) == S_OK ? v : -1;
}

// Pump this thread's queue (so the WH_GETMESSAGE hook fires) until the window's
// cloaked state reaches `want`, or the timeout elapses.
inline bool PumpUntilCloaked(HWND h, int want, DWORD ms)
{
    DWORD start = GetTickCount();
    MSG m;
    for (;;) {
        while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&m);
            DispatchMessageW(&m);
        }
        if (Cloaked(h) == want)
            return true;
        if (GetTickCount() - start > ms)
            return Cloaked(h) == want;
        Sleep(10);
    }
}

inline std::wstring ExeDir()
{
    wchar_t p[MAX_PATH];
    GetModuleFileNameW(nullptr, p, MAX_PATH);
    std::wstring s = p;
    size_t i = s.find_last_of(L'\\');
    return i == std::wstring::npos ? L"" : s.substr(0, i + 1);
}

// ---- Failure paths ----------------------------------------------------------

// Hooks on this thread that refuse the creation of windows of one class, or take
// extended styles away from them as they are created, to reach what the code
// does when Windows does that.
inline const wchar_t* g_trapClass = nullptr;
inline bool g_trapRefuse = false;   // refuse the creation
inline DWORD g_trapDropExStyle = 0; // or take these extended styles away

inline bool TrapClass(HWND h, const wchar_t* cls)
{
    wchar_t name[64] = L"";
    if (cls == nullptr) {
        GetClassNameW(h, name, 64);
        cls = name;
    }
    return g_trapClass && !IS_INTRESOURCE(cls) && lstrcmpW(cls, g_trapClass) == 0;
}

inline LRESULT CALLBACK RefuseHook(int code, WPARAM wp, LPARAM lp)
{
    if (code == HCBT_CREATEWND && g_trapRefuse && TrapClass((HWND)wp, ((CBT_CREATEWNDW*)lp)->lpcs->lpszClass))
        return 1;
    return CallNextHookEx(nullptr, code, wp, lp);
}

inline LRESULT CALLBACK StyleHook(int code, WPARAM wp, LPARAM lp)
{
    const CWPSTRUCT* m = (const CWPSTRUCT*)lp;
    if (code == HC_ACTION && m->message == WM_CREATE && TrapClass(m->hwnd, nullptr))
        SetWindowLongPtrW(m->hwnd, GWL_EXSTYLE, GetWindowLongPtrW(m->hwnd, GWL_EXSTYLE) & ~(LONG_PTR)g_trapDropExStyle);
    return CallNextHookEx(nullptr, code, wp, lp);
}

struct CreationTrap {
    HHOOK hook;
    CreationTrap(const wchar_t* cls, bool refuse, DWORD dropExStyle = 0)
    {
        g_trapClass = cls;
        g_trapRefuse = refuse;
        g_trapDropExStyle = dropExStyle;
        hook = refuse ? SetWindowsHookExW(WH_CBT, RefuseHook, nullptr, GetCurrentThreadId())
                      : SetWindowsHookExW(WH_CALLWNDPROC, StyleHook, nullptr, GetCurrentThreadId());
    }
    ~CreationTrap()
    {
        UnhookWindowsHookEx(hook);
        g_trapClass = nullptr;
    }
};
