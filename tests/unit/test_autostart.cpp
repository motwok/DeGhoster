// Copyright (c) Emmo Emminghaus. SPDX-License-Identifier: AGPL-3.0-or-later
#include "support.h"

static LONG WINAPI RegFailsDenied(HKEY, LPCWSTR, DWORD, LPWSTR, DWORD, REGSAM, const LPSECURITY_ATTRIBUTES, PHKEY,
                                  LPDWORD)
{
    return ERROR_ACCESS_DENIED;
}
static LONG WINAPI OpenFailsDenied(HKEY, LPCWSTR, DWORD, REGSAM, PHKEY)
{
    return ERROR_ACCESS_DENIED;
}
static LONG WINAPI OpenFailsMissing(HKEY, LPCWSTR, DWORD, REGSAM, PHKEY)
{
    return ERROR_FILE_NOT_FOUND;
}

TEST(Autostart, Basics)
{
    const wchar_t* run = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
    EXPECT_TRUE(autostart::registerCurrentUser()) << "the autostart entry is written";
    wchar_t value[1024] = L"";
    DWORD size = sizeof(value);
    RegGetValueW(HKEY_CURRENT_USER, run, L"DeGhoster", RRF_RT_REG_SZ, nullptr, value, &size);
    wchar_t exe[MAX_PATH];
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    EXPECT_TRUE(std::wstring(value) == L"\"" + std::wstring(exe) + L"\" --taskbar")
        << "it starts this program, quoted, in the tray";
    EXPECT_TRUE(autostart::unregisterCurrentUser()) << "the autostart entry is removed";
    EXPECT_TRUE(autostart::unregisterCurrentUser()) << "removing it again is fine";

    sys::RegCreateKeyExW = RegFailsDenied;
    EXPECT_TRUE(!autostart::registerCurrentUser()) << "no autostart where the Run key cannot be written";
    sys::RegCreateKeyExW = ::RegCreateKeyExW;
    sys::RegOpenKeyExW = OpenFailsDenied;
    EXPECT_TRUE(!autostart::unregisterCurrentUser()) << "a Run key that cannot be opened is a failure";
    sys::RegOpenKeyExW = OpenFailsMissing;
    EXPECT_TRUE(autostart::unregisterCurrentUser()) << "no Run key at all means no autostart: done";
    sys::RegOpenKeyExW = ::RegOpenKeyExW;
}
