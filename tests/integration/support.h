// Copyright (c) Emmo Emminghaus. SPDX-License-Identifier: AGPL-3.0-or-later
// Shared helpers of the integration tests. They drive the real programs of the build
// (DeGhoster, the helpers, the simulators) and global state of the session (windows by
// class, HKCU, injection across processes), so they run one at a time.
#pragma once

#include <windows.h>
#include <dwmapi.h>
#include <objbase.h>
#include <tlhelp32.h>

#include <chrono>
#include <functional>
#include <map>
#include <string>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

// Tests in a suite whose name ends in "Interactive" need a visible mouse cursor and
// real input; ctest runs them as the test "interactive" (the build server has neither).

namespace itest {

// The finished programs of this build (DEGHOSTER_OUTPUT_DIR).
inline std::wstring BinDir()
{
    return DEGHOSTER_BIN_DIR;
}

inline std::wstring Bin(const std::wstring& name)
{
    return BinDir() + L"\\" + name;
}

inline bool FileExists(const std::wstring& path)
{
    const DWORD a = GetFileAttributesW(path.c_str());
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

inline std::wstring NewGuid()
{
    GUID g{};
    CoCreateGuid(&g);
    wchar_t buf[40];
    swprintf_s(buf, L"%08lx%04hx%04hx%02x%02x%02x%02x%02x%02x%02x%02x", g.Data1, g.Data2, g.Data3, g.Data4[0],
               g.Data4[1], g.Data4[2], g.Data4[3], g.Data4[4], g.Data4[5], g.Data4[6], g.Data4[7]);
    return buf;
}

inline std::string Narrow(const std::wstring& w)
{
    if (w.empty())
        return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), s.data(), n, nullptr, nullptr);
    return s;
}

// ---- A throwaway registry root ---------------------------------------------------------
//
// DeGhoster reads its root from DEGHOSTER_SETTINGS_ROOT, so pointing every process the
// tests start at a per-run key leaves the user's own settings untouched. Toggling an eye
// writes an opt-out for the simulator's program, which would otherwise switch that
// program off for real. The key goes when the run ends; leftovers of a run that was
// killed are swept up at the start.
namespace settings {

inline constexpr wchar_t kEnvVar[] = L"DEGHOSTER_SETTINGS_ROOT";
inline constexpr wchar_t kPrefix[] = L"DeGhoster_ITest_";

inline const std::wstring& Root()
{
    static const std::wstring root = std::wstring(L"Software\\") + kPrefix + NewGuid();
    return root;
}

// Removes every per-program opt-out from the run's root.
inline void ResetOptOuts()
{
    RegDeleteTreeW(HKEY_CURRENT_USER, (Root() + L"\\Disabled").c_str());
}

// The master switch defaults to on when absent; force it on so a leftover value
// cannot switch neutralization off for a test.
inline void EnsureGlobalEnabled()
{
    HKEY k = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, Root().c_str(), 0, nullptr, 0, KEY_WRITE, nullptr, &k, nullptr) ==
        ERROR_SUCCESS) {
        const DWORD one = 1;
        RegSetValueExW(k, L"GlobalEnabled", 0, REG_DWORD, (const BYTE*)&one, sizeof(one));
        RegCloseKey(k);
    }
}

inline DWORD ReadDword(const std::wstring& name, DWORD fallback = 0)
{
    DWORD v = 0, size = sizeof(v);
    if (RegGetValueW(HKEY_CURRENT_USER, Root().c_str(), name.c_str(), RRF_RT_REG_DWORD, nullptr, &v, &size) ==
        ERROR_SUCCESS)
        return v;
    return fallback;
}

inline void DeleteRoot()
{
    RegDeleteTreeW(HKEY_CURRENT_USER, Root().c_str());
}

inline void SweepLeftovers()
{
    HKEY sw = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software", 0, KEY_READ | KEY_WRITE, &sw) != ERROR_SUCCESS)
        return;
    std::vector<std::wstring> stale;
    wchar_t name[256];
    for (DWORD i = 0;; ++i) {
        DWORD len = 256;
        if (RegEnumKeyExW(sw, i, name, &len, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS)
            break;
        if (_wcsnicmp(name, kPrefix, wcslen(kPrefix)) == 0)
            stale.push_back(name);
    }
    for (const auto& s : stale)
        RegDeleteTreeW(sw, s.c_str());
    RegCloseKey(sw);
}

} // namespace settings

// ---- Waiting ---------------------------------------------------------------------------

inline void SleepMs(DWORD ms)
{
    std::this_thread::sleep_for(std::chrono::milliseconds(ms));
}

// Polls `cond` every `pollMs` until it holds or `timeoutMs` elapses; asks once more at the end.
inline bool WaitUntil(const std::function<bool()>& cond, DWORD timeoutMs, DWORD pollMs = 200)
{
    const ULONGLONG end = GetTickCount64() + timeoutMs;
    do {
        if (cond())
            return true;
        SleepMs(pollMs);
    } while (GetTickCount64() < end);
    return cond();
}

// Polls `get` every 100 ms until it returns a window or `timeoutMs` elapses.
inline HWND WaitFor(const std::function<HWND()>& get, DWORD timeoutMs)
{
    HWND h = nullptr;
    WaitUntil([&] { return (h = get()) != nullptr; }, timeoutMs, 100);
    return h;
}

// DWMWA_CLOAKED of a window: 0 when shown, the cloak reason otherwise, -1 if unreadable.
inline int Cloaked(HWND h)
{
    int v = 0;
    return SUCCEEDED(DwmGetWindowAttribute(h, DWMWA_CLOAKED, &v, sizeof(v))) ? v : -1;
}

// ---- Processes -------------------------------------------------------------------------

// The ids of the running processes with this image name (e.g. L"DeGhoster.Helper64.exe").
inline std::vector<DWORD> ProcessesByName(const std::wstring& exeName)
{
    std::vector<DWORD> ids;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE)
        return ids;
    PROCESSENTRY32W pe{sizeof(pe)};
    for (BOOL ok = Process32FirstW(snap, &pe); ok; ok = Process32NextW(snap, &pe))
        if (_wcsicmp(pe.szExeFile, exeName.c_str()) == 0)
            ids.push_back(pe.th32ProcessID);
    CloseHandle(snap);
    return ids;
}

// Either bitness can be in play: the host injects through a helper matching the target.
inline std::vector<DWORD> HelperProcesses()
{
    auto ids = ProcessesByName(L"DeGhoster.Helper32.exe");
    auto more = ProcessesByName(L"DeGhoster.Helper64.exe");
    ids.insert(ids.end(), more.begin(), more.end());
    return ids;
}

inline void KillPid(DWORD pid, DWORD waitMs = 5000)
{
    HANDLE h = OpenProcess(PROCESS_TERMINATE | SYNCHRONIZE, FALSE, pid);
    if (!h)
        return;
    TerminateProcess(h, 1);
    WaitForSingleObject(h, waitMs);
    CloseHandle(h);
}

// Kills a process and everything it started (children first).
inline void KillTree(DWORD pid)
{
    std::vector<DWORD> children;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap != INVALID_HANDLE_VALUE) {
        PROCESSENTRY32W pe{sizeof(pe)};
        for (BOOL ok = Process32FirstW(snap, &pe); ok; ok = Process32NextW(snap, &pe))
            if (pe.th32ParentProcessID == pid && pe.th32ProcessID != pid)
                children.push_back(pe.th32ProcessID);
        CloseHandle(snap);
    }
    for (DWORD c : children)
        KillTree(c);
    KillPid(pid);
}

// A started program. Not killed on destruction: each test cleans up explicitly, in the
// order it needs (often the host first, so its helpers can unhook on their own).
class Process {
public:
    Process() = default;
    Process(const Process&) = delete;
    Process& operator=(const Process&) = delete;
    Process(Process&& o) noexcept : h_(o.h_), pid_(o.pid_) { o.h_ = nullptr, o.pid_ = 0; }
    Process& operator=(Process&& o) noexcept
    {
        if (this != &o) {
            close();
            h_ = o.h_, pid_ = o.pid_;
            o.h_ = nullptr, o.pid_ = 0;
        }
        return *this;
    }
    ~Process() { close(); }

    struct Options {
        std::wstring workDir;                     // default: the folder of the exe
        std::map<std::wstring, std::wstring> env; // added to the inherited environment
        bool hidden = false;                      // CREATE_NO_WINDOW
        bool settingsRoot = true;                 // point it at the throwaway registry root
    };

    // Starts `exe` with `args`. A DeGhoster.exe starts without any per-program opt-out:
    // every test's simulator is the same program, and one a test left switched off would
    // switch it off for every later test.
    static Process Start(const std::wstring& exe, const std::wstring& args, const Options& o)
    {
        Process p;
        std::wstring cmd = L"\"" + exe + L"\"" + (args.empty() ? L"" : L" " + args);
        std::vector<wchar_t> buf(cmd.begin(), cmd.end());
        buf.push_back(L'\0');

        std::map<std::wstring, std::wstring> env = o.env;
        if (o.settingsRoot) {
            env[settings::kEnvVar] = settings::Root();
            const size_t slash = exe.find_last_of(L"\\/");
            if (_wcsicmp(exe.substr(slash == std::wstring::npos ? 0 : slash + 1).c_str(), L"DeGhoster.exe") == 0)
                settings::ResetOptOuts();
        }
        std::vector<wchar_t> block = EnvironmentBlock(env);

        std::wstring dir = o.workDir;
        if (dir.empty()) {
            const size_t slash = exe.find_last_of(L"\\/");
            dir = slash == std::wstring::npos ? L"." : exe.substr(0, slash);
        }
        STARTUPINFOW si{sizeof(si)};
        PROCESS_INFORMATION pi{};
        const DWORD flags = CREATE_UNICODE_ENVIRONMENT | (o.hidden ? CREATE_NO_WINDOW : 0);
        if (CreateProcessW(nullptr, buf.data(), nullptr, nullptr, FALSE, flags, block.data(), dir.c_str(), &si, &pi)) {
            CloseHandle(pi.hThread);
            p.h_ = pi.hProcess;
            p.pid_ = pi.dwProcessId;
        }
        return p;
    }

    static Process Start(const std::wstring& exe, const std::wstring& args = L"")
    {
        return Start(exe, args, Options{});
    }

    explicit operator bool() const { return h_ != nullptr; }
    DWORD id() const { return pid_; }
    HANDLE handle() const { return h_; }
    bool exited() const { return !h_ || WaitForSingleObject(h_, 0) == WAIT_OBJECT_0; }
    bool wait(DWORD ms) const { return !h_ || WaitForSingleObject(h_, ms) == WAIT_OBJECT_0; }
    DWORD exitCode() const
    {
        DWORD c = STILL_ACTIVE;
        if (h_)
            GetExitCodeProcess(h_, &c);
        return c;
    }
    // Ends only this process, not what it started (its helpers then clean up on their own).
    void kill() const
    {
        if (h_ && !exited()) {
            TerminateProcess(h_, 1);
            WaitForSingleObject(h_, 5000);
        }
    }
    // Ends this process and everything it started.
    void killTree() const
    {
        if (h_ && !exited())
            KillTree(pid_);
    }

private:
    static std::vector<wchar_t> EnvironmentBlock(const std::map<std::wstring, std::wstring>& extra)
    {
        // The inherited environment, with `extra` replacing or adding entries.
        std::map<std::wstring, std::wstring, bool (*)(const std::wstring&, const std::wstring&)> vars(
            [](const std::wstring& a, const std::wstring& b) { return _wcsicmp(a.c_str(), b.c_str()) < 0; });
        wchar_t* env = GetEnvironmentStringsW();
        for (const wchar_t* e = env; *e; e += wcslen(e) + 1) {
            std::wstring kv = e;
            const size_t eq = kv.find(L'=', 1); // entries like "=C:=C:\" start with '='
            if (eq != std::wstring::npos)
                vars[kv.substr(0, eq)] = kv.substr(eq + 1);
        }
        FreeEnvironmentStringsW(env);
        for (const auto& [k, v] : extra)
            vars[k] = v;
        std::vector<wchar_t> block;
        for (const auto& [k, v] : vars) {
            std::wstring kv = k + L"=" + v;
            block.insert(block.end(), kv.begin(), kv.end());
            block.push_back(L'\0');
        }
        block.push_back(L'\0');
        return block;
    }

    void close()
    {
        if (h_)
            CloseHandle(h_);
        h_ = nullptr;
        pid_ = 0;
    }

    HANDLE h_ = nullptr;
    DWORD pid_ = 0;
};

// Runs a program to its end (at most `timeoutMs`) and returns its exit code and output
// (stdout and stderr). Exit code -1: it did not end in time and was killed.
struct RunResult {
    int code = -1;
    std::string output;
};

inline RunResult Run(const std::wstring& exe, const std::wstring& args, DWORD timeoutMs = 60000,
                     const std::map<std::wstring, std::wstring>& env = {})
{
    RunResult r;
    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    HANDLE rd = nullptr, wr = nullptr;
    if (!CreatePipe(&rd, &wr, &sa, 0))
        return r;
    SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);

    std::map<std::wstring, std::wstring> vars = env;
    vars[settings::kEnvVar] = settings::Root();
    std::wstring block;
    {
        wchar_t* e = GetEnvironmentStringsW();
        std::map<std::wstring, std::wstring> all;
        for (const wchar_t* p = e; *p; p += wcslen(p) + 1) {
            std::wstring kv = p;
            const size_t eq = kv.find(L'=', 1);
            if (eq != std::wstring::npos)
                all[kv.substr(0, eq)] = kv.substr(eq + 1);
        }
        FreeEnvironmentStringsW(e);
        for (const auto& [k, v] : vars)
            all[k] = v;
        for (const auto& [k, v] : all)
            block += k + L"=" + v + L'\0';
        block += L'\0';
    }

    std::wstring cmd = L"\"" + exe + L"\"" + (args.empty() ? L"" : L" " + args);
    std::vector<wchar_t> buf(cmd.begin(), cmd.end());
    buf.push_back(L'\0');
    STARTUPINFOW si{sizeof(si)};
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = wr;
    si.hStdError = wr;
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    PROCESS_INFORMATION pi{};
    const BOOL ok = CreateProcessW(nullptr, buf.data(), nullptr, nullptr, TRUE,
                                   CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT, block.data(), nullptr, &si, &pi);
    CloseHandle(wr);
    if (!ok) {
        CloseHandle(rd);
        return r;
    }
    CloseHandle(pi.hThread);
    std::thread reader([&] {
        char chunk[4096];
        DWORD n = 0;
        while (ReadFile(rd, chunk, sizeof(chunk), &n, nullptr) && n)
            r.output.append(chunk, n);
    });
    if (WaitForSingleObject(pi.hProcess, timeoutMs) != WAIT_OBJECT_0) {
        TerminateProcess(pi.hProcess, 1);
        WaitForSingleObject(pi.hProcess, 5000);
        r.code = -1;
    } else {
        DWORD c = 0;
        GetExitCodeProcess(pi.hProcess, &c);
        r.code = (int)c;
    }
    reader.join();
    CloseHandle(rd);
    CloseHandle(pi.hProcess);
    return r;
}

} // namespace itest
