// Copyright (c) Emmo Emminghaus. SPDX-License-Identifier: AGPL-3.0-or-later
#include "support.h"

using namespace itest;

namespace {

constexpr wchar_t kGhostClass[] = L"Chrome_WidgetWin_1";
constexpr wchar_t kSinkClass[] = L"DeGhosterClickSink";

// Runs `fn` when it goes out of scope, so the cleanup of a test also runs when an
// assertion ends it early (the finally block of the former test).
template <class F> struct ScopeExit {
    F fn;
    ~ScopeExit() { fn(); }
};
template <class F> ScopeExit(F) -> ScopeExit<F>;

// The click sink shows its count in its title ("<base> CLICKS=N"); 0 when there is none.
int SinkClicks(HWND hSink)
{
    wchar_t buf[256] = L"";
    GetWindowTextW(hSink, buf, 256);
    const std::wstring s = buf;
    const size_t i = s.find(L"CLICKS=");
    if (i == std::wstring::npos)
        return 0;
    const wchar_t* start = s.c_str() + i + 7;
    wchar_t* end = nullptr;
    const long n = wcstol(start, &end, 10);
    if (end == start)
        return 0;
    while (*end == L' ' || *end == L'\t' || *end == L'\r' || *end == L'\n')
        ++end;
    return *end == L'\0' ? static_cast<int>(n) : 0;
}

INPUT MouseInput(int ax, int ay, DWORD flags)
{
    INPUT in{};
    in.type = INPUT_MOUSE;
    in.mi.dx = ax;
    in.mi.dy = ay;
    in.mi.dwFlags = flags;
    return in;
}

void ClickAt(int x, int y)
{
    const int sw = GetSystemMetrics(SM_CXSCREEN), sh = GetSystemMetrics(SM_CYSCREEN);
    const int ax = x * 65535 / (sw - 1 > 1 ? sw - 1 : 1), ay = y * 65535 / (sh - 1 > 1 ? sh - 1 : 1);
    INPUT inputs[] = {
        MouseInput(ax, ay, MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE),
        MouseInput(ax, ay, MOUSEEVENTF_LEFTDOWN | MOUSEEVENTF_ABSOLUTE),
        MouseInput(ax, ay, MOUSEEVENTF_LEFTUP | MOUSEEVENTF_ABSOLUTE),
    };
    SendInput(static_cast<UINT>(std::size(inputs)), inputs, sizeof(INPUT));
}

} // namespace

// Drives a real SendInput mouse click, so it needs an interactive desktop where clicks
// actually land; excluded on headless CI by the Interactive suite. The attribute-based
// neutralization tests still run in CI.
TEST(ClickThroughInteractive, Ghost_eats_clicks_and_DeGhoster_lets_them_through)
{
    const std::wstring sim = Bin(L"GhostSim64.exe");
    ASSERT_TRUE(FileExists(sim)) << "missing " << Narrow(sim);
    settings::EnsureGlobalEnabled();

    const std::wstring sinkTitle = L"SINK-" + NewGuid();
    const std::wstring ghostTitle = L"GHOST-" + NewGuid();
    Process pSink, pGhost, dg;
    ScopeExit cleanup{[&] {
        dg.killTree();
        pGhost.kill();
        pSink.kill();
    }};

    pSink = Process::Start(sim, L"--sink --title \"" + sinkTitle + L"\" --x 300 --y 300 --timeout 180");
    // default: NOREDIR ghost
    pGhost = Process::Start(sim, L"--title \"" + ghostTitle + L"\" --x 300 --y 300 --timeout 180");

    HWND hSink = WaitFor([&] { return FindWindowExW(nullptr, nullptr, kSinkClass, sinkTitle.c_str()); }, 8000);
    HWND hGhost = WaitFor([&] { return FindWindowExW(nullptr, nullptr, kGhostClass, ghostTitle.c_str()); }, 8000);
    ASSERT_TRUE(hSink != nullptr) << "click sink window not found";
    ASSERT_TRUE(hGhost != nullptr) << "ghost window not found";

    SetWindowPos(hGhost, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    SetWindowPos(hSink, hGhost, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    SleepMs(400);

    RECT r{};
    GetWindowRect(hGhost, &r);
    const int cx = (r.left + r.right) / 2, cy = (r.top + r.bottom) / 2;
    const int before = SinkClicks(hSink);

    ClickAt(cx, cy);
    SleepMs(400);
    const int afterGhost = SinkClicks(hSink);
    ASSERT_TRUE(afterGhost == before) << "the ghost should eat the click (sink stays " << before
                                      << "), but sink went to " << afterGhost;

    dg = Process::Start(Bin(L"DeGhoster.exe"));
    ASSERT_TRUE(WaitUntil([&] { return Cloaked(hGhost) != 0; }, 20000, 150)) << "ghost was not cloaked";

    ClickAt(cx, cy);
    SleepMs(500);
    const int afterFix = SinkClicks(hSink);
    ASSERT_TRUE(afterFix > afterGhost) << "after DeGhoster cloaked the ghost the click should reach the sink ("
                                       << afterGhost << " -> >" << afterGhost << "), but it was " << afterFix;
}
