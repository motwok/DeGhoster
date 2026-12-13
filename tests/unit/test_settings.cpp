// Copyright (c) Emmo Emminghaus. SPDX-License-Identifier: AGPL-3.0-or-later
#include "support.h"

TEST(Settings, Basics)
{
    std::wstring root =
        L"Software\\DeGhoster_Test_" + std::to_wstring(GetCurrentProcessId()) + L"_" + std::to_wstring(GetTickCount());
    SetEnvironmentVariableW(L"DEGHOSTER_SETTINGS_ROOT", root.c_str());
    RegDeleteTreeW(HKEY_CURRENT_USER, root.c_str());

    {
        Settings s;
        s.load();
        EXPECT_TRUE(s.globalEnabled()) << "GlobalEnabled defaults to true";
    }
    {
        Settings s;
        s.load();
        s.setGlobalEnabled(false);
        EXPECT_TRUE(!s.globalEnabled()) << "setGlobalEnabled(false) takes effect";
        Settings s2;
        s2.load();
        EXPECT_TRUE(!s2.globalEnabled()) << "GlobalEnabled=false persists across reload";
        s2.setGlobalEnabled(true);
        Settings s3;
        s3.load();
        EXPECT_TRUE(s3.globalEnabled()) << "GlobalEnabled=true persists across reload";
    }
    {
        const std::wstring key = L"C:\\Apps\\Ghosty.exe";
        Settings s;
        s.load();
        EXPECT_TRUE(s.isManaged(key)) << "unknown program is managed by default";
        s.setManaged(key, false);
        EXPECT_TRUE(!s.isManaged(key)) << "setManaged(false) marks the program unmanaged";
        Settings s2;
        s2.load();
        EXPECT_TRUE(!s2.isManaged(key)) << "unmanaged state persists across reload";
        s2.setManaged(key, true);
        EXPECT_TRUE(s2.isManaged(key)) << "setManaged(true) re-manages the program";
        Settings s3;
        s3.load();
        EXPECT_TRUE(s3.isManaged(key)) << "re-managed state persists across reload";
    }
    {
        // A value name longer than the old fixed 1024-wchar buffer used to make
        // RegEnumValueW return ERROR_MORE_DATA and cut the enumeration short,
        // silently dropping this opt-out (and any after it) on reload.
        const std::wstring longKey = L"C:\\Apps\\" + std::wstring(2000, L'x') + L"\\Ghosty.exe";
        const std::wstring shortKey = L"C:\\Apps\\Other.exe";
        Settings s;
        s.load();
        s.setManaged(longKey, false);
        s.setManaged(shortKey, false);
        Settings s2;
        s2.load();
        EXPECT_TRUE(!s2.isManaged(longKey)) << "long (>1024 char) opt-out survives reload";
        EXPECT_TRUE(!s2.isManaged(shortKey)) << "opt-out after a long one is not dropped";
    }
    {
        // Opt-outs from before the per-program switch ("<exe path>|<title>") turn
        // into the program's key, in memory and in the registry.
        const std::wstring dis = root + L"\\Disabled";
        HKEY k;
        if (Check(RegCreateKeyExW(HKEY_CURRENT_USER, dis.c_str(), 0, nullptr, 0, KEY_WRITE, nullptr, &k, nullptr) ==
                      ERROR_SUCCESS,
                  "open Disabled for writing")) {
            const wchar_t* old[] = {
                L"C:\\Legacy\\Old.exe|Some title",
                L"C:\\Program Files\\WindowsApps\\Pkg.Name_1.2.3.4_x64__pub123\\bin\\App.exe|T",
                L"|untitled from an unreadable process",
            };
            for (const wchar_t* n : old)
                RegSetValueExW(k, n, 0, REG_SZ, (const BYTE*)L"t", 2 * sizeof(wchar_t));
            RegCloseKey(k);
        }
        Settings s;
        s.load();
        EXPECT_TRUE(!s.isManaged(L"C:\\Legacy\\Old.exe")) << "an old opt-out switches its program off";
        EXPECT_TRUE(!s.isManaged(L"Pkg.Name_pub123\\bin\\App.exe"))
            << "an old Store-app opt-out keys on the package family";
        EXPECT_TRUE(!s.isManaged(L"?")) << "an old opt-out without a path becomes the unknown program";
        bool anyOld = false, hasNew = false;
        if (RegOpenKeyExW(HKEY_CURRENT_USER, dis.c_str(), 0, KEY_READ, &k) == ERROR_SUCCESS) {
            wchar_t n[4096];
            for (DWORD i = 0;; ++i) {
                DWORD len = ARRAYSIZE(n);
                if (RegEnumValueW(k, i, n, &len, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS)
                    break;
                if (wcschr(n, L'|'))
                    anyOld = true;
                if (lstrcmpW(n, L"C:\\Legacy\\Old.exe") == 0)
                    hasNew = true;
            }
            RegCloseKey(k);
        }
        EXPECT_TRUE(!anyOld && hasNew) << "the registry holds the migrated keys and no old ones";
        Settings s2;
        s2.load();
        EXPECT_TRUE(!s2.isManaged(L"C:\\Legacy\\Old.exe")) << "a migrated opt-out survives the next reload";
    }

    {
        // First start: the zoom comes from the monitor scaling and is written
        // back at once, so a later change of the scaling cannot move it.
        HKEY k;
        DWORD v = 0, sz = sizeof(v);
        bool had = RegOpenKeyExW(HKEY_CURRENT_USER, root.c_str(), 0, KEY_READ, &k) == ERROR_SUCCESS &&
                   RegQueryValueExW(k, L"CursorOverlayZoom", nullptr, nullptr, (LPBYTE)&v, &sz) == ERROR_SUCCESS;
        if (had)
            RegCloseKey(k);
        EXPECT_TRUE(had && (int)v == Settings::ZoomForDpi(GetDpiForSystem()))
            << "first load stores the monitor scaling as CursorOverlayZoom";

        Settings s;
        s.load();
        s.setCursorOverlayZoom(333);
        EXPECT_TRUE(s.cursorOverlayZoom() == 330) << "setCursorOverlayZoom snaps to the 10 % grid";
        Settings s2;
        s2.load();
        EXPECT_TRUE(s2.cursorOverlayZoom() == 330) << "CursorOverlayZoom persists across reload";
        s2.setCursorOverlayZoom(5000);
        Settings s3;
        s3.load();
        EXPECT_TRUE(s3.cursorOverlayZoom() == Settings::kZoomMax) << "an out-of-range zoom is clamped";
    }
    {
        // Only a REG_DWORD counts. An empty string is two zero bytes and used to be
        // read as 0, which switched DeGhoster off.
        HKEY k;
        if (Check(RegCreateKeyExW(HKEY_CURRENT_USER, root.c_str(), 0, nullptr, 0, KEY_WRITE, nullptr, &k, nullptr) ==
                      ERROR_SUCCESS,
                  "open the test root for writing")) {
            const wchar_t empty[] = L"";
            RegSetValueExW(k, L"GlobalEnabled", 0, REG_SZ, (const BYTE*)empty, sizeof(empty));
            const BYTE zero = 0;
            RegSetValueExW(k, L"CursorOverlayAuto", 0, REG_BINARY, &zero, 1);
            RegCloseKey(k);
            Settings s;
            s.load();
            EXPECT_TRUE(s.globalEnabled()) << "a REG_SZ GlobalEnabled is ignored, not read as 0";
            EXPECT_TRUE(s.cursorOverlayAuto()) << "a REG_BINARY CursorOverlayAuto is ignored, not read as 0";
        }
    }

    RegDeleteTreeW(HKEY_CURRENT_USER, root.c_str());
}

static LONG WINAPI EnumKeyDeleted(HKEY, DWORD, LPWSTR, LPDWORD, LPDWORD, LPDWORD, LPBYTE, LPDWORD)
{
    return ERROR_KEY_DELETED;
}

TEST(Settings, SettingsFailure)
{
    SetEnvironmentVariableW(L"DEGHOSTER_SETTINGS_ROOT", nullptr);
    EXPECT_TRUE(Settings::RegistryKey() == L"Software\\DeGhoster") << "without the test override the real key is used";

    // Below a volatile key no lasting key can be created, so nothing is stored.
    const std::wstring vol = L"Software\\DeGhoster_Test_Vol_" + std::to_wstring(GetCurrentProcessId());
    HKEY k = nullptr;
    RegCreateKeyExW(HKEY_CURRENT_USER, vol.c_str(), 0, nullptr, REG_OPTION_VOLATILE, KEY_WRITE, nullptr, &k, nullptr);
    if (k)
        RegCloseKey(k);
    SetEnvironmentVariableW(L"DEGHOSTER_SETTINGS_ROOT", (vol + L"\\Settings").c_str());
    {
        Settings s;
        s.load();
        s.setGlobalEnabled(false);
        Settings again;
        again.load();
        EXPECT_TRUE(!s.globalEnabled() && again.globalEnabled())
            << "a setting that cannot be stored stays in memory only";
    }
    RegDeleteTreeW(HKEY_CURRENT_USER, vol.c_str());

    const std::wstring root = L"Software\\DeGhoster_Test_SF_" + std::to_wstring(GetCurrentProcessId());
    SetEnvironmentVariableW(L"DEGHOSTER_SETTINGS_ROOT", root.c_str());
    RegDeleteTreeW(HKEY_CURRENT_USER, root.c_str());
    {
        Settings s;
        s.load();
        s.setManaged(L"C:\\Apps\\Off.exe", false);
        // The key's unnamed value is no opt-out.
        HKEY d = nullptr;
        RegOpenKeyExW(HKEY_CURRENT_USER, (root + L"\\Disabled").c_str(), 0, KEY_SET_VALUE, &d);
        RegSetValueExW(d, nullptr, 0, REG_SZ, (const BYTE*)L"x", 4);
        RegCloseKey(d);
        Settings again;
        again.load();
        EXPECT_TRUE(!again.isManaged(L"C:\\Apps\\Off.exe") && again.isManaged(L""))
            << "the unnamed value of the opt-out key is skipped";

        sys::RegEnumValueW = EnumKeyDeleted;
        Settings gone;
        gone.load();
        sys::RegEnumValueW = ::RegEnumValueW;
        EXPECT_TRUE(gone.isManaged(L"C:\\Apps\\Off.exe"))
            << "the opt-outs end where the key is deleted under the reader";
    }
    RegDeleteTreeW(HKEY_CURRENT_USER, root.c_str());
}
