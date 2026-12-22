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

namespace ui {

// Brings the keyboard focus back to the control that had it when a window is
// activated again. DefWindowProc puts it on the window itself instead, where no
// key does anything until Tab starts over at the first control.
class FocusKeeper {
public:
    // The control that gets the focus next time.
    void set(HWND control) { last_ = control; }

    // Give it every message of the window first; true: handled.
    bool handle(HWND window, UINT msg, WPARAM wp)
    {
        const bool leaving =
            (msg == WM_ACTIVATE && LOWORD(wp) == WA_INACTIVE) || (msg == WM_SYSCOMMAND && (wp & 0xFFF0) == SC_MINIMIZE);
        if (leaving && IsChild(window, GetFocus()))
            last_ = GetFocus();
        // A hidden window can be active too (it owns the tray menu). Its controls
        // must not get keys nobody can see the effect of.
        if (msg != WM_SETFOCUS || !IsWindowVisible(window))
            return false;
        SetFocus(IsWindowEnabled(last_) ? last_ : GetNextDlgTabItem(window, nullptr, FALSE));
        return true;
    }

private:
    HWND last_ = nullptr;
};

} // namespace ui
