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

#pragma once
#include <windows.h>
#include <magnification.h>
#include <shellapi.h>
#include <tlhelp32.h>
#include <uxtheme.h>

// Win32 calls whose failure paths no test can bring about on demand go through
// these pointers. They hold the real functions; the unit tests swap in failing
// ones to reach those paths. Only a test build (DEGHOSTER_TEST_HOOKS) has them: a
// release calls Windows directly and never fails on purpose.
namespace sys {
#ifdef DEGHOSTER_TEST_HOOKS
extern decltype(&::CreateDIBSection) CreateDIBSection;
extern decltype(&::CreateToolhelp32Snapshot) CreateToolhelp32Snapshot;
extern decltype(&::GetThemeColor) GetThemeColor;
extern decltype(&::MagInitialize) MagInitialize;
extern decltype(&::RegCreateKeyExW) RegCreateKeyExW;
extern decltype(&::RegEnumValueW) RegEnumValueW;
extern decltype(&::RegOpenKeyExW) RegOpenKeyExW;
extern decltype(&::SetWindowsHookExW) SetWindowsHookExW;
extern decltype(&::ShellExecuteW) ShellExecuteW;

// The same for the app as a whole, which the integration tests start as a
// process of its own: DEGHOSTER_TEST_FAULTS="name[:count],..." makes the named
// step fail (the first <count> times, or always). Never set outside the tests.
bool Fault(const wchar_t* name);
#else
using ::CreateDIBSection;
using ::CreateToolhelp32Snapshot;
using ::GetThemeColor;
using ::MagInitialize;
using ::RegCreateKeyExW;
using ::RegEnumValueW;
using ::RegOpenKeyExW;
using ::SetWindowsHookExW;
using ::ShellExecuteW;
inline bool Fault(const wchar_t*)
{
    return false;
}
#endif
} // namespace sys
