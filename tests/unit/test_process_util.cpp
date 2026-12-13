// Copyright (c) Emmo Emminghaus. SPDX-License-Identifier: AGPL-3.0-or-later
#include "support.h"

TEST(ProcessUtil, Basics)
{

    const std::wstring dir = proc::ExeDir();
    EXPECT_TRUE(!dir.empty() && dir.back() == L'\\') << "ExeDir ends in a backslash";
    EXPECT_TRUE(GetFileAttributesW((dir + L"DeGhoster.Hook64.dll").c_str()) != INVALID_FILE_ATTRIBUTES)
        << "ExeDir points at the build output";

    // WindowTitle must stay RAW: the localized placeholder would end up in the
    // registry opt-out key and be invalidated by a UI-language change.
    const wchar_t* cls = L"DeGhosterTitleProbe";
    WNDCLASSEXW wc{sizeof(wc)};
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = cls;
    RegisterClassExW(&wc);
    HWND named =
        CreateWindowExW(0, cls, L"ProbeTitle", WS_POPUP, 0, 0, 10, 10, nullptr, nullptr, wc.hInstance, nullptr);
    HWND blank = CreateWindowExW(0, cls, L"", WS_POPUP, 0, 0, 10, 10, nullptr, nullptr, wc.hInstance, nullptr);
    EXPECT_TRUE(proc::WindowTitle(named) == L"ProbeTitle") << "WindowTitle returns the title";
    EXPECT_TRUE(proc::WindowTitle(blank).empty()) << "WindowTitle leaves an untitled window empty";

    std::wstring exeName, exePath;
    proc::ResolveHostExe(GetCurrentProcessId(), exeName, exePath);
    EXPECT_TRUE(_wcsicmp(exeName.c_str(), L"deghoster_unit_tests.exe") == 0) << "ResolveHostExe finds our own image";
    EXPECT_TRUE(!exePath.empty()) << "ResolveHostExe returns a full path";
    proc::ResolveHostExe(0xFFFFFFFCu, exeName, exePath);
    EXPECT_TRUE(exeName == L"?") << "ResolveHostExe marks an unknown pid";

    // The per-program opt-out key.
    std::wstring program;
    proc::ResolveHostExe(GetCurrentProcessId(), exeName, exePath, &program);
    EXPECT_TRUE(program == exePath) << "an unpackaged program is keyed by its full path";
    proc::ResolveHostExe(0xFFFFFFFCu, exeName, exePath, &program);
    EXPECT_TRUE(program == L"?") << "an unreadable process is the unknown program";

    struct {
        const wchar_t* path;
        const wchar_t* key;
        const char* what;
    } cases[] = {
        {L"C:\\Program Files (x86)\\AnyDesk\\AnyDesk.exe", L"C:\\Program Files (x86)\\AnyDesk\\AnyDesk.exe",
         "a normal program keeps its full path"},
        {L"C:\\Program Files\\WindowsApps\\5319275A.WhatsAppDesktop_2.2637.100.0_x64__cv1g1gvanyjgm\\WhatsApp.Root.exe",
         L"5319275A.WhatsAppDesktop_cv1g1gvanyjgm\\WhatsApp.Root.exe",
         "a Store app is keyed by its package family, without version and architecture"},
        {L"D:\\WindowsApps\\Pkg.Name_1.0.0.0_neutral_split.scale-200_pub123\\sub\\App.exe",
         L"Pkg.Name_pub123\\sub\\App.exe", "a Store app on another drive, with a resource id and a subfolder"},
        {L"C:\\Program Files\\WindowsApps\\NotAPackageFolder\\App.exe",
         L"C:\\Program Files\\WindowsApps\\NotAPackageFolder\\App.exe",
         "a WindowsApps folder that is no package name keeps the full path"},
        {L"C:\\Users\\u\\AppData\\Local\\Discord\\app-1.0.9187\\Discord.exe",
         L"C:\\Users\\u\\AppData\\Local\\Discord\\app\\Discord.exe", "a Squirrel version folder is reduced to app"},
        {L"C:\\Users\\u\\AppData\\Local\\slack\\App-4.41.105-beta2\\slack.exe",
         L"C:\\Users\\u\\AppData\\Local\\slack\\app\\slack.exe",
         "a Squirrel prerelease folder, in any case, is reduced as well"},
        {L"C:\\Tools\\app-foo\\x.exe", L"C:\\Tools\\app-foo\\x.exe", "app-<not a version> is left alone"},
        {L"C:\\Tools\\app-\\x.exe", L"C:\\Tools\\app-\\x.exe", "a bare app- is left alone"},
        {L"C:\\Tools\\app-1.\\x.exe", L"C:\\Tools\\app-1.\\x.exe", "a version with a trailing dot is left alone"},
        {L"C:\\Tools\\myapp-1.0\\x.exe", L"C:\\Tools\\myapp-1.0\\x.exe", "only a folder named app-<version> counts"},
        {L"C:\\Tools\\app-1.0\\bin\\x.exe", L"C:\\Tools\\app-1.0\\bin\\x.exe",
         "the version folder must hold the exe itself"},
        {L"", L"?", "no path is the unknown program"},
    };
    for (const auto& c : cases)
        EXPECT_TRUE(proc::ProgramKeyFromPath(c.path) == c.key) << c.what;

    // For every Store app running right now, the key Windows' package identity
    // gives must equal the one read from its path, which is what old opt-outs
    // migrate from.
    int packaged = 0, agree = 0;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap != INVALID_HANDLE_VALUE) {
        PROCESSENTRY32W e{sizeof(e)};
        for (BOOL ok = Process32FirstW(snap, &e); ok; ok = Process32NextW(snap, &e)) {
            proc::ResolveHostExe(e.th32ProcessID, exeName, exePath, &program);
            if (exePath.find(L"\\WindowsApps\\") == std::wstring::npos)
                continue;
            ++packaged;
            if (program == proc::ProgramKeyFromPath(exePath))
                ++agree;
        }
        CloseHandle(snap);
    }
    if (packaged)
        EXPECT_TRUE(agree == packaged) << "package identity and path give the same key for running Store apps";
    else
        std::printf("  [skip] no Store app running to compare package identity with the path\n");

    EXPECT_TRUE(!proc::IsWow64(GetCurrentProcessId())) << "the x64 test process is not WOW64";
    EXPECT_TRUE(!proc::IsWow64(0xFFFFFFFCu)) << "IsWow64 is false for an unknown pid";

    if (named)
        DestroyWindow(named);
    if (blank)
        DestroyWindow(blank);
}

static HANDLE WINAPI SnapshotFails(DWORD, DWORD)
{
    return INVALID_HANDLE_VALUE;
}

TEST(ProcessUtil, ProcessFailure)
{
    EXPECT_TRUE(proc::ProgramKeyFromPath(L"C:\\Tools\\app--1\\x.exe") == L"C:\\Tools\\app--1\\x.exe")
        << "a version that starts with a dash is left alone";
    EXPECT_TRUE(proc::ProgramKeyFromPath(L"C:\\Tools\\app-1-\\x.exe") == L"C:\\Tools\\app-1-\\x.exe")
        << "a bare trailing dash is left alone";
    EXPECT_TRUE(proc::ProgramKeyFromPath(L"C:\\Tools\\app-1-b_2\\x.exe") == L"C:\\Tools\\app-1-b_2\\x.exe")
        << "a prerelease tag with other characters is left alone";

    sys::CreateToolhelp32Snapshot = SnapshotFails;
    EXPECT_TRUE(!proc::HelperRunning()) << "no process list: no helper seen";
    sys::CreateToolhelp32Snapshot = ::CreateToolhelp32Snapshot;

    // A helper process nobody may open (an empty DACL) is none of ours.
    const std::wstring dir = proc::ExeDir() + L"locked-test\\";
    const std::wstring copy = dir + L"DeGhoster.Helper64.exe";
    CreateDirectoryW(dir.c_str(), nullptr);
    if (Check(CopyFileW((proc::ExeDir() + L"FailingHelper64.exe").c_str(), copy.c_str(), FALSE) != FALSE,
              "stand-in helper copied")) {
        SECURITY_DESCRIPTOR sd;
        InitializeSecurityDescriptor(&sd, SECURITY_DESCRIPTOR_REVISION);
        ACL acl;
        InitializeAcl(&acl, sizeof(acl), ACL_REVISION);
        SetSecurityDescriptorDacl(&sd, TRUE, &acl, FALSE);
        SECURITY_ATTRIBUTES sa{sizeof(sa), &sd, FALSE};
        SetEnvironmentVariableW(L"DEGHOSTER_TEST_HELPER_STALL", L"1");
        std::wstring cmd = L"\"" + copy + L"\" 0 0 0";
        std::vector<wchar_t> buf(cmd.begin(), cmd.end());
        buf.push_back(L'\0');
        STARTUPINFOW si{sizeof(si)};
        PROCESS_INFORMATION pi{};
        const BOOL started =
            CreateProcessW(nullptr, buf.data(), &sa, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
        SetEnvironmentVariableW(L"DEGHOSTER_TEST_HELPER_STALL", nullptr);
        if (Check(started != FALSE, "a locked helper-named process starts")) {
            Sleep(200);
            // A process with the debug privilege (an elevated build server) opens it anyway.
            HANDLE probe = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pi.dwProcessId);
            if (probe) {
                CloseHandle(probe);
                std::printf("  [skip] this process may open any process\n");
            } else {
                EXPECT_TRUE(!proc::HelperRunning()) << "a helper process that cannot be opened is not counted";
            }
            TerminateProcess(pi.hProcess, 0);
            WaitForSingleObject(pi.hProcess, 5000);
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
        }
    }
    DeleteFileW(copy.c_str());
    DeleteFileW((dir + L"FailingHelper.log").c_str());
    RemoveDirectoryW(dir.c_str());

    cursorimg::Image img;
    img.w = 1;
    img.h = 1;
    img.hot = POINT{0, 0};
    img.px = {0};
    img.xr = {0xFFFFFFFFu};
    cursorimg::AddOutline(img, 0);
    EXPECT_TRUE(img.w == 3 && img.h == 3) << "an outline radius below 1 is taken as 1";
}
