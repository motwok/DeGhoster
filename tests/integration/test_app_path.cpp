// Copyright (c) Emmo Emminghaus. SPDX-License-Identifier: AGPL-3.0-or-later
#include "support.h"

#include <atomic>
#include <latch>

// The app's rarer ways through start-up, the tray and shut-down, provoked from
// outside: a window or tray icon Windows refuses (DEGHOSTER_TEST_FAULTS), an
// instance that holds the single-instance lock without a window, helpers still
// winding down when --quit looks, and messages only an elevated instance needs.

using namespace itest;

namespace {

constexpr wchar_t kHostClass[] = L"DeGhosterMainWindow";
constexpr UINT kWmEyeToggle = WM_APP + 0x41;
constexpr DWORD kPollMs = 150;

// Runs `f` when the scope ends, also when an assertion has returned early.
template <class F> struct ScopeExit {
    F f;
    ~ScopeExit() { f(); }
};
template <class F> ScopeExit(F) -> ScopeExit<F>;

Process Start(const std::wstring& args, const std::map<std::wstring, std::wstring>& env)
{
    Process::Options o;
    o.env = env;
    return Process::Start(Bin(L"DeGhoster.exe"), args, o);
}

// Ends only DeGhoster itself, then any helper still around.
void Kill(const Process& p)
{
    if (!p.exited())
        p.kill();
    for (const wchar_t* n : {L"DeGhoster.Helper64.exe", L"DeGhoster.Helper32.exe"})
        for (DWORD pid : ProcessesByName(n))
            KillPid(pid);
}

HWND WaitForHost(DWORD timeoutMs)
{
    return WaitFor([] { return FindWindowW(kHostClass, nullptr); }, timeoutMs);
}

void TrayIconTheShellRefuses(const wchar_t* fault, DWORD seconds)
{
    Process dg = Start(L"--taskbar", {{L"DEGHOSTER_TEST_FAULTS", fault}});
    ScopeExit cleanup{[&dg] { Kill(dg); }};
    HWND host = WaitForHost(15000);
    ASSERT_TRUE(host != nullptr) << "the host window never appeared";
    SleepMs(seconds * 1000);
    ASSERT_FALSE(dg.exited()) << "DeGhoster did not survive without a tray icon";
    PostMessageW(host, RegisterWindowMessageW(L"DeGhoster_QuitExistingInstance"), 0, 0);
    ASSERT_TRUE(dg.wait(20000)) << "DeGhoster did not quit";
}

} // namespace

TEST(AppPath, A_main_window_that_cannot_be_created_ends_the_app)
{
    Process dg = Start(L"", {{L"DEGHOSTER_TEST_FAULTS", L"main-window"}});
    ASSERT_TRUE(dg.wait(20000)) << "DeGhoster did not give up";
    ASSERT_EQ(1u, dg.exitCode());
}

TEST(AppPath, An_instance_without_a_window_yet_is_left_alone)
{
    // Another instance holds the lock but has no window yet (it is still
    // starting): the second launch has nobody to hand off to and just ends.
    HANDLE running = CreateMutexW(nullptr, TRUE, L"Local\\DeGhoster.SingleInstance");
    const bool created = running != nullptr && GetLastError() != ERROR_ALREADY_EXISTS;
    ScopeExit closeMutex{[running] {
        if (running)
            CloseHandle(running);
    }};
    ASSERT_TRUE(created) << "a DeGhoster is already running";
    Process second = Start(L"", {});
    ASSERT_TRUE(second.wait(20000)) << "the second launch did not exit";
    ASSERT_EQ(0u, second.exitCode());
    ASSERT_EQ(nullptr, FindWindowW(kHostClass, nullptr));
    ReleaseMutex(running);
}

TEST(AppPath, Quit_waits_for_helpers_still_winding_down)
{
    // A helper outlives its host for a moment: --quit waits for it, as the
    // installer needs the hook DLL it holds.
    std::atomic<DWORD> tid{0};
    std::latch ready{1};
    Process helper;
    std::thread target([&] {
        MSG m{};
        PeekMessageW(&m, nullptr, 0, 0, PM_NOREMOVE); // give the thread a message queue
        tid = GetCurrentThreadId();
        ready.count_down();
        SleepMs(2500);
    });
    ScopeExit cleanup{[&] {
        target.join();
        if (!helper.exited())
            helper.kill();
    }};
    ready.wait();

    // Started as a plain child: hidden, in the test's own folder, without the settings root.
    wchar_t cwd[MAX_PATH] = {};
    GetCurrentDirectoryW(MAX_PATH, cwd);
    Process::Options o;
    o.workDir = cwd;
    o.hidden = true;
    o.settingsRoot = false;
    helper = Process::Start(Bin(L"DeGhoster.Helper64.exe"),
                            std::to_wstring(tid.load()) + L" 0 " + std::to_wstring(GetCurrentProcessId()), o);
    ASSERT_TRUE(static_cast<bool>(helper)) << "the helper could not be started";

    ASSERT_TRUE(WaitUntil([] { return !ProcessesByName(L"DeGhoster.Helper64.exe").empty(); }, 5000, kPollMs))
        << "the helper did not start";
    Process quit = Start(L"--quit", {});
    ASSERT_TRUE(quit.wait(40000)) << "the quit switch did not return";
    ASSERT_EQ(0u, quit.exitCode());
    ASSERT_TRUE(helper.exited()) << "--quit returned while a helper was still running";
}

TEST(AppPath, The_registered_quit_message_alone_ends_the_app)
{
    // What an elevated instance gets from --quit: UIPI drops the WM_COMMAND.
    Process dg = Start(L"--taskbar", {});
    ScopeExit cleanup{[&dg] { Kill(dg); }};
    HWND host = WaitForHost(15000);
    ASSERT_TRUE(host != nullptr) << "the host window never appeared";
    // Surfaced first, as a second launch does, and given time to finish that.
    PostMessageW(host, RegisterWindowMessageW(L"DeGhoster_ShowExistingInstance"), 0, 0);
    ASSERT_TRUE(WaitUntil([host] { return IsWindowVisible(host) != FALSE; }, 10000, kPollMs))
        << "the window did not surface";
    SleepMs(500);
    PostMessageW(host, RegisterWindowMessageW(L"DeGhoster_QuitExistingInstance"), 0, 0);
    ASSERT_TRUE(dg.wait(20000)) << "the quit message did not end DeGhoster";
}

TEST(AppPath, An_eye_toggle_for_a_window_no_longer_listed_is_ignored)
{
    Process dg = Start(L"--taskbar", {});
    ScopeExit cleanup{[&dg] { Kill(dg); }};
    HWND host = WaitForHost(15000);
    ASSERT_TRUE(host != nullptr) << "the host window never appeared";
    PostMessageW(host, kWmEyeToggle, (WPARAM)0x7FFF0010, 0);
    SleepMs(500);
    ASSERT_FALSE(dg.exited()) << "DeGhoster did not survive the toggle";
}

// A tray icon the shell refuses is retried.
TEST(AppPath, A_tray_icon_the_shell_refuses_is_retried_tray_3)
{
    TrayIconTheShellRefuses(L"tray:3", 10); // the shell answers after a few tries
}

TEST(AppPath, A_tray_icon_the_shell_refuses_is_retried_tray)
{
    TrayIconTheShellRefuses(L"tray", 66); // it never does: the retries give up after a minute
}
