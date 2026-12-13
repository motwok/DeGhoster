// Copyright (c) Emmo Emminghaus. SPDX-License-Identifier: AGPL-3.0-or-later
#include "support.h"

#include <string>
#include <utility>
#include <vector>

// Start-up and shut-down paths: the quit switch the installer uses, the
// single-instance handoff, the end-session teardown, and the broadcast messages
// the app has to survive. These are message-driven rather than input-driven, so
// unlike the UI tests they do not need the desktop to stay untouched.

using namespace itest;

namespace {

constexpr wchar_t kGhostClass[] = L"Chrome_WidgetWin_1";
constexpr wchar_t kHostClass[] = L"DeGhosterMainWindow";
constexpr wchar_t kInfoClass[] = L"DeGhosterInfoWindow";
constexpr WPARAM kIdcInfo = 1003;
constexpr WPARAM kIdcPower = 1002;
constexpr DWORD kPollMs = 150;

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

// Ends the host on its own (its helpers would clean up), then any helper, then the target.
void Cleanup(const Process& dg, const Process* sim)
{
    dg.kill();
    for (DWORD pid : HelperProcesses())
        KillPid(pid);
    if (sim)
        sim->kill();
}

// Kills every helper still running and waits for each to go.
void KillHelpers()
{
    for (DWORD pid : HelperProcesses())
        KillPid(pid, 5000);
}

constexpr wchar_t kHiddenSuffix[] = L".coveragehidden";

void Hide(const std::wstring& path)
{
    if (FileExists(path))
        MoveFileExW(path.c_str(), (path + kHiddenSuffix).c_str(), MOVEFILE_REPLACE_EXISTING);
}

void Unhide(const std::wstring& path)
{
    const std::wstring hidden = path + kHiddenSuffix;
    if (FileExists(hidden))
        MoveFileExW(hidden.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING);
}

// The lines of a text file (line ends stripped); empty if it cannot be read.
std::vector<std::string> ReadAllLines(const std::wstring& path)
{
    std::vector<std::string> lines;
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE)
        return lines;
    std::string text;
    char chunk[4096];
    DWORD n = 0;
    while (ReadFile(f, chunk, sizeof(chunk), &n, nullptr) && n)
        text.append(chunk, n);
    CloseHandle(f);
    size_t start = 0;
    while (start < text.size()) {
        size_t end = text.find('\n', start);
        if (end == std::string::npos)
            end = text.size();
        std::string line = text.substr(start, end - start);
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        lines.push_back(line);
        start = end + 1;
    }
    return lines;
}

// The second space-separated field of a line, empty if there is none.
std::string SecondField(const std::string& line)
{
    const size_t first = line.find(' ');
    if (first == std::string::npos)
        return {};
    const size_t second = line.find(' ', first + 1);
    return line.substr(first + 1, second == std::string::npos ? std::string::npos : second - first - 1);
}

// Suspending every thread is the documented way; there is no public
// SuspendProcess. A suspended process can still be terminated, so cleanup works.
template <class Act> void EachThread(const Process& p, Act act)
{
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (snap == INVALID_HANDLE_VALUE)
        return;
    THREADENTRY32 te{sizeof(te)};
    for (BOOL ok = Thread32First(snap, &te); ok; ok = Thread32Next(snap, &te)) {
        if (te.th32OwnerProcessID != p.id())
            continue;
        HANDLE h = OpenThread(THREAD_SUSPEND_RESUME, FALSE, te.th32ThreadID);
        if (!h)
            continue;
        act(h);
        CloseHandle(h);
    }
    CloseHandle(snap);
}

void Suspend(const Process& p)
{
    EachThread(p, [](HANDLE h) { SuspendThread(h); });
}

void Resume(const Process& p)
{
    // ResumeThread returns the previous count, (DWORD)-1 on failure: compare signed.
    EachThread(p, [](HANDLE h) {
        while (static_cast<int>(ResumeThread(h)) > 1) {
        }
    });
}

// Sends WM_DPICHANGED for 144 dpi with the window's current rectangle as the suggestion.
void SendDpiChanged(HWND hwnd)
{
    RECT rc{};
    GetWindowRect(hwnd, &rc);
    SendMessageW(hwnd, WM_DPICHANGED, static_cast<WPARAM>((144 << 16) | 144), reinterpret_cast<LPARAM>(&rc));
}

} // namespace

TEST(Lifecycle, Quit_switch_closes_the_host_and_its_helpers)
{
    settings::EnsureGlobalEnabled();
    const std::wstring title = L"DGHQUIT-" + NewGuid();
    Process sim, dg;
    Finally cleanup([&] { Cleanup(dg, &sim); });

    sim = Process::Start(Bin(L"GhostSim64.exe"), L"--title \"" + title + L"\" --timeout 120");
    HWND ghost = WaitFor([&] { return FindWindowW(kGhostClass, title.c_str()); }, 8000);
    ASSERT_TRUE(ghost != nullptr) << "the ghost simulator window was not found";

    dg = Process::Start(Bin(L"DeGhoster.exe"));
    ASSERT_TRUE(WaitUntil([&] { return Cloaked(ghost) != 0 && !HelperProcesses().empty(); }, 25000, kPollMs))
        << "DeGhoster did not inject through a helper";

    // What the MSI runs before it works out which files are in use.
    Process quit = Process::Start(Bin(L"DeGhoster.exe"), L"--quit");
    ASSERT_TRUE(quit.wait(40000)) << "the quit switch did not return";
    ASSERT_EQ(0u, quit.exitCode());

    ASSERT_TRUE(dg.exited()) << "the running instance is still alive after the quit switch";
    ASSERT_TRUE(HelperProcesses().empty());
    // stop() reveals what it cloaked before it drops the hook.
    ASSERT_TRUE(WaitUntil([&] { return Cloaked(ghost) == 0; }, 10000, kPollMs)) << "the ghost window was left cloaked";
}

TEST(Lifecycle, Quit_switch_succeeds_when_nothing_is_running)
{
    Process quit = Process::Start(Bin(L"DeGhoster.exe"), L"--quit");
    ASSERT_TRUE(quit.wait(20000)) << "the quit switch hung with no instance running";
    ASSERT_EQ(0u, quit.exitCode());
}

TEST(Lifecycle, Second_launch_hands_off_to_the_running_instance)
{
    settings::EnsureGlobalEnabled();
    Process dg, second;
    Finally cleanup([&] {
        Cleanup(dg, nullptr);
        second.kill();
    });

    // Start hidden, so "the window is visible" afterwards actually means the
    // handoff did something. Started normally the window is up regardless and
    // the assertion would hold without a single message being processed.
    dg = Process::Start(Bin(L"DeGhoster.exe"), L"--taskbar");
    HWND host = WaitFor([] { return FindWindowW(kHostClass, nullptr); }, 15000);
    ASSERT_TRUE(host != nullptr) << "the host window never appeared";
    ASSERT_FALSE(IsWindowVisible(host)) << "--taskbar should leave the window hidden";

    second = Process::Start(Bin(L"DeGhoster.exe"));
    ASSERT_TRUE(second.wait(20000)) << "the second launch did not exit";
    ASSERT_EQ(0u, second.exitCode());
    ASSERT_FALSE(dg.exited()) << "the second launch took the first instance down";
    // The handoff posts a registered message; the first instance surfaces.
    ASSERT_TRUE(WaitUntil([&] { return IsWindowVisible(host) != FALSE; }, 10000, kPollMs))
        << "the running instance did not surface its window";
}

TEST(Lifecycle, Broadcast_messages_are_survived)
{
    settings::EnsureGlobalEnabled();
    Process dg;
    Finally cleanup([&] { Cleanup(dg, nullptr); });

    dg = Process::Start(Bin(L"DeGhoster.exe"));
    HWND host = WaitFor([] { return FindWindowW(kHostClass, nullptr); }, 15000);
    ASSERT_TRUE(host != nullptr) << "the host window never appeared";

    // A DPI change: the app rescales its font and re-lays out.
    SendDpiChanged(host);

    // A colour-scheme change: only this one triggers a re-theme.
    DWORD_PTR result = 0;
    SendMessageTimeoutW(host, WM_SETTINGCHANGE, 0, reinterpret_cast<LPARAM>(L"ImmersiveColorSet"), SMTO_NORMAL, 2000,
                        &result);
    SendMessageTimeoutW(host, WM_SETTINGCHANGE, 0, reinterpret_cast<LPARAM>(L"Environment"), SMTO_NORMAL, 2000,
                        &result);

    // Explorer restarting: the tray icon has to be re-added.
    const UINT taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    ASSERT_TRUE(taskbarCreated != 0) << "TaskbarCreated could not be registered";
    SendMessageTimeoutW(host, taskbarCreated, 0, 0, SMTO_NORMAL, 2000, &result);

    ASSERT_FALSE(dg.exited()) << "the app died on a broadcast message";
    ASSERT_TRUE(IsWindow(host)) << "the host window was destroyed by a broadcast message";
}

TEST(Lifecycle, End_session_tears_down_and_exits)
{
    settings::EnsureGlobalEnabled();
    const std::wstring title = L"DGHEND-" + NewGuid();
    Process sim, dg;
    Finally cleanup([&] { Cleanup(dg, &sim); });

    sim = Process::Start(Bin(L"GhostSim64.exe"), L"--title \"" + title + L"\" --timeout 120");
    HWND ghost = WaitFor([&] { return FindWindowW(kGhostClass, title.c_str()); }, 8000);
    ASSERT_TRUE(ghost != nullptr) << "the ghost simulator window was not found";

    dg = Process::Start(Bin(L"DeGhoster.exe"));
    HWND host = WaitFor([] { return FindWindowW(kHostClass, nullptr); }, 15000);
    ASSERT_TRUE(host != nullptr) << "the host window never appeared";
    ASSERT_TRUE(WaitUntil([&] { return Cloaked(ghost) != 0; }, 25000, kPollMs)) << "no ghost was neutralized";

    // Windows asks first, then tells. The app must agree and then actually
    // exit - stopping the engine without exiting used to leave it running.
    DWORD_PTR agree = 0;
    SendMessageTimeoutW(host, WM_QUERYENDSESSION, 0, 0, SMTO_NORMAL, 5000, &agree);
    ASSERT_NE(DWORD_PTR{0}, agree);
    PostMessageW(host, WM_ENDSESSION, 1, 0);

    ASSERT_TRUE(dg.wait(30000)) << "the app did not exit after WM_ENDSESSION";
    ASSERT_TRUE(WaitUntil([] { return HelperProcesses().empty(); }, 10000, kPollMs)) << "a helper was left behind";
}

TEST(Lifecycle, Missing_helpers_are_survived_and_nothing_is_cloaked)
{
    settings::EnsureGlobalEnabled();
    // Move the helpers aside rather than running a copy of the app from another
    // directory: a second copy under build\ would be a second module, and the
    // coverage run would then count every source line of it twice.
    const std::wstring h32 = Bin(L"DeGhoster.Helper32.exe");
    const std::wstring h64 = Bin(L"DeGhoster.Helper64.exe");
    const std::wstring title = L"DGHNOHLP-" + NewGuid();
    Process sim, dg;
    Finally cleanup([&] {
        Cleanup(dg, &sim);
        Unhide(h32);
        Unhide(h64);
    });

    KillHelpers();
    Hide(h32);
    Hide(h64);

    sim = Process::Start(Bin(L"GhostSim64.exe"), L"--title \"" + title + L"\" --timeout 60");
    HWND ghost = WaitFor([&] { return FindWindowW(kGhostClass, title.c_str()); }, 8000);
    ASSERT_TRUE(ghost != nullptr) << "the ghost simulator window was not found";

    dg = Process::Start(Bin(L"DeGhoster.exe"));
    HWND host = WaitFor([] { return FindWindowW(kHostClass, nullptr); }, 15000);
    ASSERT_TRUE(host != nullptr) << "the host window never appeared";

    // It must keep running and report the problem rather than fall over - but
    // it cannot fix anything, so the ghost stays exactly as it was.
    SleepMs(4000);
    ASSERT_FALSE(dg.exited()) << "the app died when its helpers were missing";
    ASSERT_EQ(0, Cloaked(ghost));
    ASSERT_TRUE(HelperProcesses().empty());
}

TEST(Lifecycle, A_helper_that_cannot_hook_is_retried_on_a_cooldown_not_every_tick)
{
    settings::EnsureGlobalEnabled();
    const std::wstring h64 = Bin(L"DeGhoster.Helper64.exe");
    const std::wstring stub = Bin(L"FailingHelper64.exe");
    const std::wstring log = Bin(L"FailingHelper.log");
    const std::wstring title = L"DGHFAIL-" + NewGuid();
    Process sim, dg;
    Finally cleanup([&] {
        Cleanup(dg, &sim);
        Unhide(h64); // overwrites the stub copy
        DeleteFileW(log.c_str());
    });

    KillHelpers();
    // Swap the 64-bit helper for one that fails like a refused hook (an
    // elevated target, say) and logs every launch.
    Hide(h64);
    ASSERT_TRUE(CopyFileW(stub.c_str(), h64.c_str(), TRUE)) << "the failing helper could not be put in place";
    DeleteFileW(log.c_str());

    sim = Process::Start(Bin(L"GhostSim64.exe"), L"--title \"" + title + L"\" --timeout 90");
    HWND ghost = WaitFor([&] { return FindWindowW(kGhostClass, title.c_str()); }, 8000);
    ASSERT_TRUE(ghost != nullptr) << "the ghost simulator window was not found";

    dg = Process::Start(Bin(L"DeGhoster.exe"));
    HWND host = WaitFor([] { return FindWindowW(kHostClass, nullptr); }, 15000);
    ASSERT_TRUE(host != nullptr) << "the host window never appeared";

    // A launch per 1 s tick would be about twenty here; the 15 s cooldown
    // allows the first attempt and one retry. Counted per target: the
    // log holds "<tick> <thread id> <host hwnd> <host pid>" per launch,
    // and another ghost on the machine gets its own attempts.
    SleepMs(20000);
    int launches = 0;
    if (FileExists(log)) {
        const std::string tid = std::to_string(GetWindowThreadProcessId(ghost, nullptr));
        for (const std::string& line : ReadAllLines(log))
            if (SecondField(line) == tid)
                ++launches;
    }
    ASSERT_TRUE(launches >= 1 && launches <= 3) << "the failing helper was launched " << launches << " times in 20 s";
    ASSERT_FALSE(dg.exited()) << "the app died while its helper kept failing";
}

TEST(Lifecycle, Info_window_handles_a_dpi_change)
{
    settings::EnsureGlobalEnabled();
    Process dg;
    Finally cleanup([&] { Cleanup(dg, nullptr); });

    dg = Process::Start(Bin(L"DeGhoster.exe"));
    HWND host = WaitFor([] { return FindWindowW(kHostClass, nullptr); }, 15000);
    ASSERT_TRUE(host != nullptr) << "the host window never appeared";

    PostMessageW(host, WM_COMMAND, kIdcInfo, 0);
    HWND info = WaitFor([] { return FindWindowW(kInfoClass, nullptr); }, 10000);
    ASSERT_TRUE(info != nullptr) << "the About window never appeared";

    SendDpiChanged(info);
    ASSERT_TRUE(IsWindow(info)) << "the About window did not survive the DPI change";

    // Close it the way the OK button does.
    PostMessageW(info, WM_COMMAND, IDOK, 0);
    ASSERT_TRUE(WaitUntil([] { return FindWindowW(kInfoClass, nullptr) == nullptr; }, 10000, kPollMs))
        << "the About window did not close";
    ASSERT_FALSE(dg.exited()) << "closing the About window took the app down";
}

TEST(Lifecycle, A_hung_target_does_not_wedge_the_engine)
{
    settings::EnsureGlobalEnabled();
    const std::wstring title = L"DGHHUNG-" + NewGuid();
    Process sim, dg;
    bool suspended = false;
    Finally cleanup([&] {
        if (suspended && sim)
            Resume(sim);
        Cleanup(dg, &sim);
    });

    sim = Process::Start(Bin(L"GhostSim64.exe"), L"--title \"" + title + L"\" --timeout 180");
    HWND ghost = WaitFor([&] { return FindWindowW(kGhostClass, title.c_str()); }, 8000);
    ASSERT_TRUE(ghost != nullptr) << "the ghost simulator window was not found";

    dg = Process::Start(Bin(L"DeGhoster.exe"));
    HWND host = WaitFor([] { return FindWindowW(kHostClass, nullptr); }, 15000);
    ASSERT_TRUE(host != nullptr) << "the host window never appeared";
    ASSERT_TRUE(WaitUntil([&] { return Cloaked(ghost) != 0; }, 25000, kPollMs)) << "the ghost was not cloaked";

    // Freeze the target: the hook lives on its thread, so with the thread
    // suspended nothing will ever answer a cloak command. This is the case
    // the whole design is built around - every command is posted, never
    // sent, so a wedged target must not take the host with it.
    Suspend(sim);
    suspended = true;

    // Ask for a state change the target now cannot carry out.
    PostMessageW(host, WM_COMMAND, kIdcPower, 0);

    // Longer than the 3s pending timeout, so the unanswered request has to
    // be expired and re-driven at least twice.
    SleepMs(8000);
    ASSERT_FALSE(dg.exited()) << "the host died while its target was hung";
    ASSERT_TRUE(IsWindow(host)) << "the host window was lost while its target was hung";
    ASSERT_NE(0, Cloaked(ghost)); // frozen: still exactly as it was

    // Thaw it: the retry that expirePending keeps re-driving now gets through.
    Resume(sim);
    suspended = false;
    ASSERT_TRUE(WaitUntil([&] { return Cloaked(ghost) == 0; }, 20000, kPollMs))
        << "the engine did not catch up once the target responded again";
}
