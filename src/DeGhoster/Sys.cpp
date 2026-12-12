// Copyright (c) Emmo Emminghaus mo2000 at mo2000 dot de
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU Affero General Public License as published
// by the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
// GNU Affero General Public License for more details.
//
// You should have received a copy of the GNU Affero General Public License
// along with this program.  If not, see <https://www.gnu.org/licenses/>.
//
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "Sys.h"

#include <string>
#include <unordered_map>
#include <wchar.h>

#ifdef DEGHOSTER_TEST_HOOKS
namespace sys {
decltype(&::CreateDIBSection) CreateDIBSection = ::CreateDIBSection;
decltype(&::CreateToolhelp32Snapshot) CreateToolhelp32Snapshot = ::CreateToolhelp32Snapshot;
decltype(&::GetThemeColor) GetThemeColor = ::GetThemeColor;
decltype(&::MagInitialize) MagInitialize = ::MagInitialize;
decltype(&::RegCreateKeyExW) RegCreateKeyExW = ::RegCreateKeyExW;
decltype(&::RegEnumValueW) RegEnumValueW = ::RegEnumValueW;
decltype(&::RegOpenKeyExW) RegOpenKeyExW = ::RegOpenKeyExW;
decltype(&::SetWindowsHookExW) SetWindowsHookExW = ::SetWindowsHookExW;
decltype(&::ShellExecuteW) ShellExecuteW = ::ShellExecuteW;

bool Fault(const wchar_t* name)
{
    wchar_t buf[256] = L"";
    GetEnvironmentVariableW(L"DEGHOSTER_TEST_FAULTS", buf, ARRAYSIZE(buf));
    static std::unordered_map<std::wstring, int> used; // failures so far, per name
    wchar_t* ctx = nullptr;
    for (wchar_t* tok = wcstok_s(buf, L",", &ctx); tok; tok = wcstok_s(nullptr, L",", &ctx)) {
        wchar_t* colon = wcschr(tok, L':');
        if (colon)
            *colon = L'\0';
        if (lstrcmpW(tok, name) == 0)
            return !colon || used[name]++ < _wtoi(colon + 1);
    }
    return false;
}
} // namespace sys
#endif
