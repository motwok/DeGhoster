// Copyright (c) Emmo Emminghaus. SPDX-License-Identifier: AGPL-3.0-or-later
#include "support.h"

#include <utility>

using namespace itest;

namespace {

constexpr wchar_t kGhostClass[] = L"Chrome_WidgetWin_1";
constexpr wchar_t kHostClass[] = L"DeGhosterMainWindow";
constexpr WPARAM kIdcExit = 1004; // enum { IDC_LIST=1001, POWER, INFO, EXIT }

// Runs `f` when the scope ends, also when an assertion returned early: the finally block.
template <class F> class Finally {
public:
    explicit Finally(F f) : f_(std::move(f)) {}
    Finally(const Finally&) = delete;
    Finally& operator=(const Finally&) = delete;
    ~Finally() { f_(); }

private:
    F f_;
};

void GracefulExitTearsDownCleanly(const std::wstring& bits)
{
    const std::wstring deghoster = Bin(L"DeGhoster.exe");
    const std::wstring ghostSim = Bin(L"GhostSim" + bits + L".exe");
    ASSERT_TRUE(FileExists(deghoster) && FileExists(ghostSim)) << "build the binaries first";

    settings::EnsureGlobalEnabled();
    const std::wstring title = L"DGHGQ-" + NewGuid();
    Process sim, dg;
    Finally cleanup([&] {
        dg.killTree();
        // Either bitness can be in play; the host injects through a helper
        // matching the target process (see ADR-0011).
        for (DWORD pid : HelperProcesses())
            KillTree(pid);
        sim.killTree();
    });

    sim = Process::Start(ghostSim, L"--title \"" + title + L"\" --timeout 90");
    HWND ghost = WaitFor([&] { return FindWindowExW(nullptr, nullptr, kGhostClass, title.c_str()); }, 8000);
    ASSERT_TRUE(ghost != nullptr) << "ghost window not found";

    dg = Process::Start(deghoster);
    ASSERT_TRUE(WaitUntil([&] { return Cloaked(ghost) != 0; }, 20000, 150)) << "window was not cloaked";

    HWND host = WaitFor([&] { return FindWindowExW(nullptr, nullptr, kHostClass, nullptr); }, 5000);
    ASSERT_TRUE(host != nullptr) << "DeGhoster main window not found";
    PostMessageW(host, WM_COMMAND, kIdcExit, 0);

    ASSERT_TRUE(dg.wait(10000)) << "DeGhoster did not exit after the Exit command";
    ASSERT_EQ(0u, dg.exitCode());
    // Graceful exit runs GhostEngine/HookInjector teardown: stop() reveals
    // still-cloaked windows and waits for the DWM state, then the helpers
    // are asked to wind down (unhook + FreeLibrary + nudge the target).
    // The un-cloak is not asserted here because it needs the target to pump
    // messages within the budget; the unit tests cover the cloak/un-cloak
    // contract deterministically.
}

} // namespace

// One test per bitness of the target (the C# theory's data rows).
TEST(GracefulQuit, Graceful_exit_tears_down_cleanly_64)
{
    GracefulExitTearsDownCleanly(L"64");
}

TEST(GracefulQuit, Graceful_exit_tears_down_cleanly_32)
{
    GracefulExitTearsDownCleanly(L"32");
}
