// Copyright (c) Emmo Emminghaus. SPDX-License-Identifier: AGPL-3.0-or-later
#include "support.h"

#include <set>

using namespace itest;

namespace {

constexpr wchar_t kGhostClass[] = L"Chrome_WidgetWin_1";

// Runs `fn` when it goes out of scope, so the cleanup of a test also runs when an
// assertion ends it early (the finally blocks of the former tests).
template <class F> struct ScopeExit {
    F fn;
    ~ScopeExit() { fn(); }
};
template <class F> ScopeExit(F) -> ScopeExit<F>;

HWND WaitForGhost(const std::wstring& title, DWORD timeoutMs)
{
    return WaitFor([&] { return FindWindowExW(nullptr, nullptr, kGhostClass, title.c_str()); }, timeoutMs);
}

// Kill ONLY the host (not the process tree): the helper then notices the host handle
// signal and runs its own cleanup (unhook + FreeLibrary) before exiting. Killing the
// tree would take the helper down with it and skip that path.
void StopHostThenHelpers(const Process& dg, const Process& sim)
{
    dg.kill();
    WaitUntil([] { return HelperProcesses().empty(); }, 5000, 100);
    for (DWORD pid : HelperProcesses())
        KillTree(pid);
    sim.killTree();
}

void NeutralizesGhostWindow(const std::wstring& bits)
{
    const std::wstring deghoster = Bin(L"DeGhoster.exe");
    const std::wstring ghostSim = Bin(L"GhostSim" + bits + L".exe");
    ASSERT_TRUE(FileExists(deghoster)) << "missing " << Narrow(deghoster) << " - build DeGhoster first";
    ASSERT_TRUE(FileExists(ghostSim)) << "missing " << Narrow(ghostSim) << " - build the " << Narrow(bits)
                                      << "-bit config first";

    settings::EnsureGlobalEnabled();

    const std::wstring title = L"DGHTEST-" + NewGuid();
    Process sim, dg;
    ScopeExit cleanup{[&] { StopHostThenHelpers(dg, sim); }};

    sim = Process::Start(ghostSim, L"--title \"" + title + L"\" --timeout 90", Process::Options{});

    HWND h = WaitForGhost(title, 8000);
    ASSERT_TRUE(h != nullptr) << "the ghost simulator window was not found";
    ASSERT_EQ(0, Cloaked(h));

    dg = Process::Start(deghoster, L"", Process::Options{});

    const bool cloaked = WaitUntil([&] { return Cloaked(h) != 0; }, 20000);
    ASSERT_TRUE(cloaked) << "DeGhoster did not neutralize the " << Narrow(bits)
                         << "-bit ghost window (DWMWA_CLOAKED stayed 0)";
}

void RecloaksGhostAfterItsHelperDies(const std::wstring& bits)
{
    const std::wstring deghoster = Bin(L"DeGhoster.exe");
    const std::wstring ghostSim = Bin(L"GhostSim" + bits + L".exe");
    ASSERT_TRUE(FileExists(deghoster)) << "missing " << Narrow(deghoster) << " - build DeGhoster first";
    ASSERT_TRUE(FileExists(ghostSim)) << "missing " << Narrow(ghostSim) << " - build the " << Narrow(bits)
                                      << "-bit config first";

    settings::EnsureGlobalEnabled();

    const std::wstring title = L"DGHTEST-" + NewGuid();
    Process sim, dg;
    ScopeExit cleanup{[&] { StopHostThenHelpers(dg, sim); }};

    sim = Process::Start(ghostSim, L"--title \"" + title + L"\" --timeout 90", Process::Options{});
    HWND h = WaitForGhost(title, 8000);
    ASSERT_TRUE(h != nullptr) << "the ghost simulator window was not found";

    dg = Process::Start(deghoster, L"", Process::Options{});
    ASSERT_TRUE(WaitUntil([&] { return Cloaked(h) != 0; }, 20000))
        << "DeGhoster did not neutralize the " << Narrow(bits) << "-bit ghost window";

    // A helper killed from outside (Task Manager, an AV quarantine) takes the hook with
    // it; the DLL's detach path then uncloaks the ghost without a reply. DeGhoster has to
    // notice and inject again through a new helper, instead of listing the window as
    // fixed while its ghost is back.
    const std::vector<DWORD> helpers = HelperProcesses();
    const std::set<DWORD> old(helpers.begin(), helpers.end());
    ASSERT_FALSE(old.empty());
    for (DWORD pid : HelperProcesses())
        KillPid(pid, 5000);

    const bool recloaked = WaitUntil(
        [&] {
            bool fresh = false;
            for (DWORD pid : HelperProcesses())
                fresh = fresh || !old.contains(pid);
            return fresh && Cloaked(h) != 0;
        },
        20000);
    ASSERT_TRUE(recloaked) << "DeGhoster did not re-inject after its helper died";
}

} // namespace

// x64 ghost -> Helper64 injects Hook64
TEST(Neutralization, DeGhoster_neutralizes_ghost_window_64)
{
    NeutralizesGhostWindow(L"64");
}

// x86 ghost -> Helper32 injects Hook32
TEST(Neutralization, DeGhoster_neutralizes_ghost_window_32)
{
    NeutralizesGhostWindow(L"32");
}

TEST(Neutralization, DeGhoster_recloaks_ghost_after_its_helper_dies_64)
{
    RecloaksGhostAfterItsHelperDies(L"64");
}

TEST(Neutralization, DeGhoster_recloaks_ghost_after_its_helper_dies_32)
{
    RecloaksGhostAfterItsHelperDies(L"32");
}
