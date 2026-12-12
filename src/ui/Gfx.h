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

namespace gfx {

void DrawGlyph(HDC hdc, RECT rc, const wchar_t* glyph, COLORREF color, int pxSize);
void FillCircle(HDC hdc, RECT rc, BYTE alpha, COLORREF color);
// A pill (rectangle with fully rounded ends), filled or as an outline.
void FillPill(HDC hdc, RECT rc, COLORREF color);
void StrokePill(HDC hdc, RECT rc, COLORREF color, float width);

class GdiPlus {
public:
    GdiPlus();
    ~GdiPlus();
    GdiPlus(const GdiPlus&) = delete;
    GdiPlus& operator=(const GdiPlus&) = delete;

private:
    ULONG_PTR token_ = 0;
};

} // namespace gfx
