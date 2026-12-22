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

#include <initguid.h> // the property ids are defined here
#include "Accessible.h"

#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "oleacc.lib")

namespace ui::acc {

namespace {
// Kept until the process ends.
IAccPropServices* Services()
{
    static IAccPropServices* s = nullptr;
    if (!s)
        CoCreateInstance(CLSID_AccPropServices, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&s));
    return s;
}
} // namespace

void Set(HWND h, const MSAAPROPID& what, long value)
{
    VARIANT v{};
    v.vt = VT_I4;
    v.lVal = value;
    if (IAccPropServices* s = Services())
        s->SetHwndProp(h, (DWORD)OBJID_CLIENT, CHILDID_SELF, what, v);
}

void Set(HWND h, const MSAAPROPID& what, const wchar_t* text)
{
    if (IAccPropServices* s = Services())
        s->SetHwndPropStr(h, (DWORD)OBJID_CLIENT, CHILDID_SELF, what, text);
}

void Clear(HWND h)
{
    const MSAAPROPID all[] = {PROPID_ACC_ROLE, PROPID_ACC_STATE, PROPID_ACC_VALUE, PROPID_ACC_DESCRIPTION};
    if (IAccPropServices* s = Services())
        s->ClearHwndProps(h, (DWORD)OBJID_CLIENT, CHILDID_SELF, all, ARRAYSIZE(all));
}

} // namespace ui::acc
