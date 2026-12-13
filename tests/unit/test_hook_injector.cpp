// Copyright (c) Emmo Emminghaus. SPDX-License-Identifier: AGPL-3.0-or-later
#include "support.h"

TEST(HookInjector, HookDll)
{

    const wchar_t* cls = L"Chrome_WidgetWin_1";
    WNDCLASSEXW wc{sizeof(wc)};
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = cls;
    RegisterClassExW(&wc);

    HWND h = CreateWindowExW(WS_EX_LAYERED, cls, L"DeGhoster-HookTest", WS_POPUP, 120, 120, 300, 200, nullptr, nullptr,
                             wc.hInstance, nullptr);
    if (!h) {
        EXPECT_TRUE(false) << "create ghost window";
        return;
    }
    SetLayeredWindowAttributes(h, 0, 0, LWA_ALPHA);
    ShowWindow(h, SW_SHOWNA);

    typedef HHOOK(__stdcall * InstallFn)(DWORD, HWND);
    typedef BOOL(__stdcall * RemoveFn)(HHOOK);

    HMODULE dll = LoadLibraryW((ExeDir() + L"DeGhoster.Hook64.dll").c_str());
    EXPECT_TRUE(dll != nullptr) << "load DeGhoster.Hook64.dll";
    if (dll) {
        auto install = (InstallFn)GetProcAddress(dll, "DgInstallHook");
        auto remove = (RemoveFn)GetProcAddress(dll, "DgRemoveHook");
        EXPECT_TRUE(install && remove) << "resolve DgInstallHook / DgRemoveHook";
        if (install && remove) {
            HHOOK hk = install(GetCurrentThreadId(), nullptr);
            EXPECT_TRUE(hk != nullptr) << "DgInstallHook returns a hook";

            PostMessageW(h, DGH_CLOAK, 0, 0);
            EXPECT_TRUE(PumpUntilCloaked(h, 1, 2000)) << "DGH_CLOAK cloaks the window";

            PostMessageW(h, DGH_UNCLOAK, 0, 0);
            EXPECT_TRUE(PumpUntilCloaked(h, 0, 2000)) << "DGH_UNCLOAK un-cloaks the window";

            // Re-cloak, then remove the hook: the window must STAY cloaked
            // (removing the hook does not un-cloak) so DLL detach can restore it.
            PostMessageW(h, DGH_CLOAK, 0, 0);
            EXPECT_TRUE(PumpUntilCloaked(h, 1, 2000)) << "re-cloak before teardown";

            // Only a fully transparent layered window is a ghost. Everything
            // else is left alone: a plain window, a click-through one, a layered
            // window without alpha attributes, and a request without a window.
            struct Probe {
                DWORD ex;
                bool alpha;
                const char* what;
            } probes[] = {
                {0, false, "a plain window is not cloaked"},
                {WS_EX_LAYERED | WS_EX_TRANSPARENT, true, "a click-through layered window is not cloaked"},
                {WS_EX_LAYERED, false, "a layered window without alpha attributes is not cloaked"},
            };
            for (const Probe& p : probes) {
                HWND w = CreateWindowExW(p.ex, cls, L"DeGhoster-HookProbe", WS_POPUP, 130, 130, 200, 100, nullptr,
                                         nullptr, wc.hInstance, nullptr);
                if (p.alpha)
                    SetLayeredWindowAttributes(w, 0, 0, LWA_ALPHA);
                ShowWindow(w, SW_SHOWNA);
                PostMessageW(w, DGH_CLOAK, 0, 0);
                PumpUntilCloaked(w, 1, 300);
                EXPECT_TRUE(Cloaked(w) == 0) << p.what;
                DestroyWindow(w);
            }
            EXPECT_TRUE(PostThreadMessageW(GetCurrentThreadId(), DGH_CLOAK, 0, 0) != FALSE)
                << "a request without a window";
            PumpUntilCloaked(h, 0, 300);
            EXPECT_TRUE(Cloaked(h) == 1) << "is ignored";

            EXPECT_TRUE(remove(hk) != FALSE) << "DgRemoveHook succeeds";
            EXPECT_TRUE(Cloaked(h) == 1) << "removing the hook does not un-cloak";
        }
        // Note: the loader defers unloading the hook DLL after UnhookWindowsHookEx,
        // so DllMain's DETACH auto-un-cloak can't be deterministically triggered
        // from within the same process here (the window is torn down below anyway).
        FreeLibrary(dll);
    }

    if (h)
        DestroyWindow(h);
}

// A thread with a message queue that exits when its event is signalled, so a
// hook can be installed on it and the thread can then be made to go away.
static DWORD WINAPI ProbeThread(LPVOID param)
{
    HANDLE stop = (HANDLE)param;
    MSG m;
    PeekMessageW(&m, nullptr, 0, 0, PM_NOREMOVE); // force the queue into existence
    for (;;) {
        DWORD w = MsgWaitForMultipleObjects(1, &stop, FALSE, INFINITE, QS_ALLINPUT);
        if (w == WAIT_OBJECT_0)
            break;
        while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) {
        }
    }
    return 0;
}

// Runs a helper from <dir> with <args> and returns its exit code (-1 if it hangs).
static DWORD RunHelper(const std::wstring& dir, const std::wstring& args)
{
    std::wstring cmd = L"\"" + dir + L"DeGhoster.Helper64.exe\" " + args;
    std::vector<wchar_t> buf(cmd.begin(), cmd.end());
    buf.push_back(L'\0');
    STARTUPINFOW si{sizeof(si)};
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(nullptr, buf.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi))
        return (DWORD)-1;
    DWORD code = (DWORD)-1;
    if (WaitForSingleObject(pi.hProcess, 10000) == WAIT_OBJECT_0)
        GetExitCodeProcess(pi.hProcess, &code);
    else
        TerminateProcess(pi.hProcess, 0);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return code;
}

TEST(HookInjector, Basics)
{

    {
        HookInjector bad;
        EXPECT_TRUE(!bad.load(proc::ExeDir() + L"does-not-exist\\")) << "load fails without the helpers";
        EXPECT_TRUE(!bad.available()) << "available is false after a failed load";
    }

    HookInjector inj;
    EXPECT_TRUE(inj.load(proc::ExeDir())) << "load finds both helpers";
    EXPECT_TRUE(inj.available()) << "available is true once both helpers are there";

    // A thread that does not exist cannot be pinned, so no helper is started for
    // it: its entry would read as stale on the next sweep and the helper be
    // replaced every tick. Refused at once, so the caller's cooldown kicks in.
    const DWORD deadThread = 0xFFFFFFFCu;
    EXPECT_TRUE(inj.ensure(deadThread, GetCurrentProcessId(), nullptr) == HookInjector::Inject::Failed)
        << "ensure refuses a thread that does not exist";
    EXPECT_TRUE(!proc::HelperRunning()) << "and starts no helper for it";

    // The real path, on this very thread: the helper comes up, signals readiness
    // and the entry flips to Ready.
    const DWORD self = GetCurrentThreadId();
    EXPECT_TRUE(inj.ensure(self, GetCurrentProcessId(), nullptr) == HookInjector::Inject::Pending)
        << "ensure starts a helper for a live thread";
    HookInjector::Inject state = HookInjector::Inject::Pending;
    for (int i = 0; i < 200 && state != HookInjector::Inject::Ready; ++i) {
        Sleep(25);
        state = inj.ensure(self, GetCurrentProcessId(), nullptr);
    }
    EXPECT_TRUE(state == HookInjector::Inject::Ready) << "ensure flips to Ready once the helper signals";
    EXPECT_TRUE(proc::HelperRunning()) << "HelperRunning sees the helper we started";

    // The hooked thread is still alive, so the entry must survive a prune.
    inj.pruneDead();
    EXPECT_TRUE(inj.ensure(self, GetCurrentProcessId(), nullptr) == HookInjector::Inject::Ready)
        << "pruneDead keeps the entry for a live thread";

    inj.removeAll();
    bool gone = false;
    for (int i = 0; i < 100 && !gone; ++i) {
        Sleep(50);
        gone = !proc::HelperRunning();
    }
    EXPECT_TRUE(gone) << "removeAll winds the helper down";

    // pruneDead has to reclaim entries whose thread died. Nothing tells the host
    // about that, so without the sweep the entry would sit there until shutdown.
    HANDLE stop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    DWORD probeTid = 0;
    HANDLE probe = CreateThread(nullptr, 0, ProbeThread, stop, 0, &probeTid);
    EXPECT_TRUE(probe != nullptr) << "probe thread starts";
    if (probe) {
        Sleep(150); // let the thread reach its message loop
        HookInjector::Inject st = HookInjector::Inject::Pending;
        for (int i = 0; i < 200 && st != HookInjector::Inject::Ready; ++i) {
            Sleep(25);
            st = inj.ensure(probeTid, GetCurrentProcessId(), nullptr);
        }
        EXPECT_TRUE(st == HookInjector::Inject::Ready) << "helper hooks the probe thread";

        SetEvent(stop);
        EXPECT_TRUE(WaitForSingleObject(probe, 5000) == WAIT_OBJECT_0) << "probe thread exits";
        for (int i = 0; i < 100 && proc::HelperRunning(); ++i)
            Sleep(50);

        // The entry is stale now. The helper went with its thread, which is no
        // failure to report; and the dead thread is refused rather than hooked.
        EXPECT_TRUE(inj.pruneDead().empty()) << "pruneDead does not report a helper that went with its thread";
        EXPECT_TRUE(inj.ensure(probeTid, GetCurrentProcessId(), nullptr) == HookInjector::Inject::Failed)
            << "pruneDead drops the entry for a dead thread, which is then refused";
        inj.removeAll();
        CloseHandle(probe);
    }
    CloseHandle(stop);

    // A helper that dies while its thread lives on could not hook it. The sweep
    // reports its pid, so the engine puts it on cooldown instead of starting a
    // fresh helper every tick. The hook DLL moved aside makes the helper fail.
    {
        const std::wstring dll = proc::ExeDir() + L"DeGhoster.Hook64.dll";
        const std::wstring hidden = dll + L".unittesthidden";
        if (Check(MoveFileExW(dll.c_str(), hidden.c_str(), MOVEFILE_REPLACE_EXISTING) != FALSE,
                  "hook DLL moved aside")) {
            EXPECT_TRUE(inj.ensure(self, GetCurrentProcessId(), nullptr) == HookInjector::Inject::Pending)
                << "a helper starts although its DLL is gone";
            for (int i = 0; i < 100 && proc::HelperRunning(); ++i)
                Sleep(50);
            EXPECT_TRUE(!proc::HelperRunning()) << "the helper dies without its DLL";
            std::vector<DWORD> died = inj.pruneDead();
            EXPECT_TRUE(died.size() == 1 && died[0] == GetCurrentProcessId())
                << "pruneDead reports the pid of a helper that died on a live thread";
            EXPECT_TRUE(inj.pruneDead().empty()) << "a reported helper is dropped";
            MoveFileExW(hidden.c_str(), dll.c_str(), MOVEFILE_REPLACE_EXISTING);
        }
    }

    // Helpers that go wrong, played by FailingHelper under the helpers' names in a
    // directory of its own.
    {
        const std::wstring dir = proc::ExeDir() + L"injector-test\\";
        const std::wstring fake = proc::ExeDir() + L"FailingHelper64.exe";
        const std::wstring h64 = dir + L"DeGhoster.Helper64.exe";
        const std::wstring h32 = dir + L"DeGhoster.Helper32.exe";
        CreateDirectoryW(dir.c_str(), nullptr);
        const bool copied = CopyFileW(fake.c_str(), h64.c_str(), FALSE) && CopyFileW(fake.c_str(), h32.c_str(), FALSE);
        HookInjector fi;
        if (Check(copied && fi.load(dir), "injector loads the stand-in helpers")) {
            const DWORD me = GetCurrentProcessId();

            EXPECT_TRUE(fi.ensure(self, me, nullptr) == HookInjector::Inject::Pending) << "a failing helper is started";
            Sleep(1500); // it exits at once
            EXPECT_TRUE(fi.ensure(self, me, nullptr) == HookInjector::Inject::Failed)
                << "a helper that died on us is reported as a failure";

            SetEnvironmentVariableW(L"DEGHOSTER_TEST_HELPER_STALL", L"1");
            EXPECT_TRUE(fi.ensure(self, me, nullptr) == HookInjector::Inject::Pending)
                << "a stalling helper is started";
            Sleep(5500);
            EXPECT_TRUE(fi.ensure(self, me, nullptr) == HookInjector::Inject::Failed)
                << "a helper that never signals is written off after the timeout";
            SetEnvironmentVariableW(L"DEGHOSTER_TEST_HELPER_STALL", nullptr);

            const std::wstring evName =
                L"Local\\DeGhoster.HelperReady." + std::to_wstring(me) + L"." + std::to_wstring(self);
            HANDLE squat = CreateMutexW(nullptr, FALSE, evName.c_str());
            EXPECT_TRUE(fi.ensure(self, me, nullptr) == HookInjector::Inject::Failed)
                << "no helper when its ready event cannot be created";
            CloseHandle(squat);

            // A directory in its place: CreateProcess fails at once. (A file that is no
            // program sends CreateProcess down the DOS fallback, which can hang.)
            DeleteFileW(h64.c_str());
            CreateDirectoryW(h64.c_str(), nullptr);
            EXPECT_TRUE(fi.ensure(self, me, nullptr) == HookInjector::Inject::Failed)
                << "no helper when it cannot be started";

            RemoveDirectoryW(h64.c_str());
            EXPECT_TRUE(fi.ensure(self, me, nullptr) == HookInjector::Inject::Failed)
                << "no helper when its file is gone after load";
            fi.removeAll();
        }
        DeleteFileW(h64.c_str());
        DeleteFileW(h32.c_str());
        DeleteFileW((dir + L"FailingHelper.log").c_str());
        RemoveDirectoryW(dir.c_str());
    }

    // The documented bail-out: a helper that cannot open the host has no exit
    // condition (it owns no window, so no WM_QUIT ever reaches it) and must not
    // linger with the hook installed. Valid thread id so the hook installs, bogus
    // host pid so opening the host fails.
    {
        std::wstring cmd = L"\"" + proc::ExeDir() + L"DeGhoster.Helper64.exe\" " +
                           std::to_wstring(GetCurrentThreadId()) + L" 0 4294967292";
        std::vector<wchar_t> buf(cmd.begin(), cmd.end());
        buf.push_back(L'\0');
        STARTUPINFOW si{sizeof(si)};
        PROCESS_INFORMATION pi{};
        if (Check(CreateProcessW(nullptr, buf.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si,
                                 &pi) != FALSE,
                  "helper starts for the host-handle test")) {
            CloseHandle(pi.hThread);
            DWORD code = 1;
            EXPECT_TRUE(WaitForSingleObject(pi.hProcess, 10000) == WAIT_OBJECT_0)
                << "helper exits instead of lingering without a host";
            GetExitCodeProcess(pi.hProcess, &code);
            EXPECT_TRUE(code == 5) << "helper reports the host-handle failure (exit 5)";
            CloseHandle(pi.hProcess);
        }
    }

    // The helper's other ways out, each with its exit code.
    {
        const std::wstring tid = std::to_wstring(GetCurrentThreadId());
        const std::wstring me = std::to_wstring(GetCurrentProcessId());
        EXPECT_TRUE(RunHelper(proc::ExeDir(), L"") == 1) << "helper without arguments exits 1";
        EXPECT_TRUE(RunHelper(proc::ExeDir(), L"4294967292 0 " + me) == 4)
            << "helper exits 4 when the hook cannot be installed (no such thread)";

        // A DLL of the right name that is not the hook DLL: the exports are missing.
        const std::wstring dir = proc::ExeDir() + L"helper-test\\";
        CreateDirectoryW(dir.c_str(), nullptr);
        wchar_t sys[MAX_PATH];
        GetSystemDirectoryW(sys, MAX_PATH);
        if (Check(CopyFileW((proc::ExeDir() + L"DeGhoster.Helper64.exe").c_str(),
                            (dir + L"DeGhoster.Helper64.exe").c_str(), FALSE) != FALSE &&
                      CopyFileW((std::wstring(sys) + L"\\version.dll").c_str(), (dir + L"DeGhoster.Hook64.dll").c_str(),
                                FALSE) != FALSE,
                  "helper copied next to a foreign DLL")) {
            EXPECT_TRUE(RunHelper(dir, tid + L" 0 " + me) == 3) << "helper exits 3 when the DLL lacks the hook exports";
        }
        DeleteFileW((dir + L"DeGhoster.Helper64.exe").c_str());
        DeleteFileW((dir + L"DeGhoster.Hook64.dll").c_str());
        RemoveDirectoryW(dir.c_str());

        // Messages other than WM_QUIT are dispatched, and the helper keeps going.
        std::wstring evName = L"Local\\DeGhoster.HelperReady." + me + L"." + tid;
        HANDLE ready = CreateEventW(nullptr, TRUE, FALSE, evName.c_str());
        std::wstring cmd = L"\"" + proc::ExeDir() + L"DeGhoster.Helper64.exe\" " + tid + L" 0 " + me;
        std::vector<wchar_t> buf(cmd.begin(), cmd.end());
        buf.push_back(L'\0');
        STARTUPINFOW si{sizeof(si)};
        PROCESS_INFORMATION pi{};
        if (Check(CreateProcessW(nullptr, buf.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si,
                                 &pi) != FALSE,
                  "helper starts for the message test")) {
            EXPECT_TRUE(WaitForSingleObject(ready, 5000) == WAIT_OBJECT_0) << "helper signals readiness";
            EXPECT_TRUE(PostThreadMessageW(pi.dwThreadId, WM_APP, 0, 0) != FALSE) << "a message reaches the helper";
            EXPECT_TRUE(WaitForSingleObject(pi.hProcess, 300) == WAIT_TIMEOUT) << "and the helper keeps running";
            PostThreadMessageW(pi.dwThreadId, WM_QUIT, 0, 0);
            DWORD code = 1;
            EXPECT_TRUE(WaitForSingleObject(pi.hProcess, 5000) == WAIT_OBJECT_0) << "WM_QUIT ends the helper";
            GetExitCodeProcess(pi.hProcess, &code);
            EXPECT_TRUE(code == 0) << "with exit code 0";
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
            Pump(); // the hook's WM_NULL nudge
        }
        CloseHandle(ready);
    }
}
