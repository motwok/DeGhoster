// Copyright (c) Emmo Emminghaus. SPDX-License-Identifier: AGPL-3.0-or-later
#include "support.h"

static HCURSOR MakeCursor(int w, int h, const uint32_t* argb, const BYTE* andBits, POINT hot, bool mono)
{
    HBITMAP color = nullptr;
    if (!mono) {
        BITMAPINFO bi{};
        bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
        bi.bmiHeader.biWidth = w;
        bi.bmiHeader.biHeight = -h;
        bi.bmiHeader.biPlanes = 1;
        bi.bmiHeader.biBitCount = 32;
        bi.bmiHeader.biCompression = BI_RGB;
        void* bits = nullptr;
        HDC dc = GetDC(nullptr);
        color = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
        ReleaseDC(nullptr, dc);
        memcpy(bits, argb, (size_t)w * h * 4);
    }
    HBITMAP mask = CreateBitmap(w, mono ? h * 2 : h, 1, 1, andBits);
    ICONINFO ii{FALSE, (DWORD)hot.x, (DWORD)hot.y, mask, color};
    HCURSOR c = (HCURSOR)CreateIconIndirect(&ii);
    if (color)
        DeleteObject(color);
    DeleteObject(mask);
    return c;
}

TEST(CursorImage, Basics)
{
    using namespace cursorimg;

    { // colour with alpha: premultiplied, nothing inverting
        const uint32_t color[2] = {0x80FF0000u, 0x00000000u};
        const uint32_t mask[2] = {0, 0};
        Image img;
        Decode(2, 1, color, mask, POINT{1, 0}, img);
        EXPECT_TRUE(img.w == 2 && img.h == 1 && img.hot.x == 1) << "Decode keeps size and hotspot";
        EXPECT_TRUE(img.px[0] == 0x80800000u) << "alpha colour is premultiplied";
        EXPECT_TRUE(img.px[1] == 0 && !img.inverts()) << "alpha 0 stays transparent, nothing inverts";
    }
    { // colour without alpha: the AND mask decides
        const uint32_t color[3] = {0x00112233u, 0x00FFFFFFu, 0x00000000u};
        const uint32_t mask[3] = {0x000000u, 0xFFFFFFu, 0xFFFFFFu};
        Image img;
        Decode(3, 1, color, mask, POINT{0, 0}, img);
        EXPECT_TRUE(img.px[0] == 0xFF112233u) << "AND 0 is opaque colour";
        EXPECT_TRUE(img.inverts() && img.xr[1] == 0xFFFFFFFFu && img.px[1] == 0)
            << "AND 1 with a colour XORs the screen with it";
        EXPECT_TRUE(img.xr[0] == 0 && img.xr[2] == 0 && img.px[2] == 0) << "AND 1 with black is transparent";
    }
    {                                                                 // monochrome: AND rows above XOR rows
        const uint32_t mask[8] = {0, 0,         0xFFFFFFu, 0xFFFFFFu, // AND
                                  0, 0xFFFFFFu, 0xFFFFFFu, 0};        // XOR
        Image img;
        Decode(2, 2, nullptr, mask, POINT{0, 0}, img);
        EXPECT_TRUE(img.w == 2 && img.h == 2) << "mono decode halves the mask height";
        EXPECT_TRUE(img.px[0] == 0xFF000000u) << "AND 0 / XOR 0 is black";
        EXPECT_TRUE(img.px[1] == 0xFFFFFFFFu) << "AND 0 / XOR 1 is white";
        EXPECT_TRUE(img.inverts() && img.xr[2] == 0xFFFFFFFFu && img.px[2] == 0) << "AND 1 / XOR 1 inverts";
        EXPECT_TRUE(img.xr[3] == 0 && img.px[3] == 0) << "AND 1 / XOR 0 is transparent";

        // The XOR layer over a background: inverting pixels show it inverted,
        // everything else is the key colour (transparent in the XOR window).
        const uint32_t key = 0x00FF00FFu;
        const uint32_t screen[4] = {0x00102030u, 0x00102030u, 0x00102030u, 0x00102030u};
        uint32_t out[4] = {};
        XorLayer(img, screen, out, key);
        EXPECT_TRUE(out[0] == key && out[1] == key && out[3] == key) << "only inverting pixels are drawn";
        EXPECT_TRUE(out[2] == 0x00EFDFCFu) << "an inverting pixel shows the screen inverted";
    }
    { // XOR with a colour, as a colour cursor without alpha has it, in place
        Image img;
        img.w = 2;
        img.h = 1;
        img.px = {0, 0};
        img.xr = {0xFF0000FFu, 0xFFFFFFFFu};
        uint32_t px[2] = {0x00FF00FFu, 0x0000FF00u}; // the second inverts to exactly the key
        XorLayer(img, px, px, 0x00FF00FFu);
        EXPECT_TRUE(px[0] == 0x00FF0000u) << "a coloured XOR pixel XORs the screen with its colour";
        EXPECT_TRUE(px[1] != 0x00FF00FFu && ((px[1] ^ 0x00FF00FFu) == 1u))
            << "a result equal to the key is nudged off it";
    }
    { // outline around a single inverting pixel
        Image img;
        img.w = 1;
        img.h = 1;
        img.hot = POINT{0, 0};
        img.px = {0};
        img.xr = {0xFFFFFFFFu};
        AddOutline(img, 1);
        EXPECT_TRUE(!img.inverts()) << "the outline replaces the inverting pixels";
        EXPECT_TRUE(img.w == 3 && img.h == 3) << "the outline grows the canvas by the radius";
        EXPECT_TRUE(img.hot.x == 1 && img.hot.y == 1) << "the hotspot moves with the canvas";
        EXPECT_TRUE(img.at(1, 1) == 0xFF000000u) << "the inverting pixel becomes opaque black";
        EXPECT_TRUE(img.at(0, 1) == 0xFFFFFFFFu && img.at(2, 1) == 0xFFFFFFFFu && img.at(1, 0) == 0xFFFFFFFFu &&
                    img.at(1, 2) == 0xFFFFFFFFu)
            << "direct neighbours become white";
        EXPECT_TRUE(img.at(0, 0) == 0 && img.at(2, 2) == 0) << "corners outside the radius stay transparent";
    }
    { // no inverting pixel: nothing changes
        Image img;
        img.w = 2;
        img.h = 1;
        img.px = {0xFF000000u, 0};
        AddOutline(img, 3);
        EXPECT_TRUE(img.w == 2 && img.h == 1 && img.px[1] == 0) << "no inverting pixels, no outline";
    }
    EXPECT_TRUE(OutlineRadius(96) == 1 && OutlineRadius(120) == 1 && OutlineRadius(144) == 1)
        << "outline radius is 1 up to 150 %";
    EXPECT_TRUE(OutlineRadius(192) == 2 && OutlineRadius(240) == 2 && OutlineRadius(480) == 4)
        << "outline radius grows with the DPI";
    EXPECT_TRUE(OutlineRadius(0) == 1) << "outline radius is never below 1";

    { // visible height and fingerprint
        Image img;
        img.w = 2;
        img.h = 5;
        img.px.assign(10, 0);
        EXPECT_TRUE(VisibleHeight(img) == 0) << "an empty picture has no visible height";
        img.px[1 * 2] = 0xFF000000u;
        img.px[3 * 2 + 1] = 0x80000000u;
        EXPECT_TRUE(VisibleHeight(img) == 3) << "visible height spans the first to the last visible row";
        img.px[4 * 2] = 0x40000000u; // a soft shadow row below
        EXPECT_TRUE(VisibleHeight(img) == 3) << "pixels under 50 % opacity (shadows) do not count";
        Image same = img, other = img;
        other.px[1 * 2] = 0xFF010101u;
        EXPECT_TRUE(Key(img) == Key(same) && Key(img) != Key(other))
            << "equal pictures share a key, different ones do not";
        other = img;
        other.hot.x = 1;
        EXPECT_TRUE(Key(img) != Key(other)) << "the hotspot is part of the key";
        other = img;
        other.xr.assign(10, 0);
        other.xr[0] = 0xFFFFFFFFu;
        EXPECT_TRUE(Key(img) != Key(other)) << "inverting pixels are part of the key";
        EXPECT_TRUE(VisibleHeight(other) == 4) << "inverting pixels count as visible";
    }

    { // integer zoom is exact nearest neighbour: one pixel -> a 5x5 block
        Image img;
        img.w = 1;
        img.h = 1;
        img.px = {0xFF102030u};
        Image big = Scale(img, 500);
        bool same = big.w == 5 && big.h == 5;
        for (uint32_t c : big.px)
            same = same && c == 0xFF102030u;
        EXPECT_TRUE(same) << "a single pixel at 500 % becomes an exact 5x5 block";
    }
    {
        Image img;
        img.w = 2;
        img.h = 1;
        img.px = {0xFFFFFFFFu, 0xFF000000u};
        Image big = Scale(img, 200);
        EXPECT_TRUE(big.w == 4 && big.h == 2 && big.at(0, 0) == 0xFFFFFFFFu && big.at(1, 0) == 0xFFFFFFFFu &&
                    big.at(2, 0) == 0xFF000000u && big.at(3, 0) == 0xFF000000u)
            << "200 % doubles pixels without blur";
    }
    { // fractional zoom: exact size, rounded hotspot, no dark seams on a flat colour
        Image img;
        img.w = 3;
        img.h = 3;
        img.hot = POINT{1, 2};
        img.px.assign(9, 0xFFE02020u);
        Image big = Scale(img, 250);
        EXPECT_TRUE(big.w == 8 && big.h == 8) << "250 % of 3 px is round(7.5) = 8 px";
        EXPECT_TRUE(big.hot.x == 3 && big.hot.y == 5) << "hotspot is scaled and rounded";
        bool flat = true;
        for (uint32_t c : big.px)
            flat = flat && c == 0xFFE02020u;
        EXPECT_TRUE(flat) << "a flat colour stays flat: clamped edges, no seams";
    }
    { // bilinear part: a half-step between transparent and white is half white
        Image img;
        img.w = 2;
        img.h = 1;
        img.px = {0, 0xFFFFFFFFu};
        Image big = Scale(img, 150);
        EXPECT_TRUE(big.w == 3) << "150 % of 2 px is 3 px";
        const uint32_t mid = big.at(1, 0);
        EXPECT_TRUE((mid >> 24) > 0x40 && (mid >> 24) < 0xC0 && (mid & 0xFF) == (mid >> 24))
            << "the middle pixel is a premultiplied blend";
    }
    {
        Image img;
        img.w = 4;
        img.h = 2;
        img.px.assign(8, 0xFF00FF00u);
        Image same = Scale(img, 100);
        EXPECT_TRUE(same.w == 4 && same.h == 2 && same.px == img.px) << "100 % is the identity";
        EXPECT_TRUE(Scale(Image{}, 300).px.empty()) << "an empty image scales to nothing";
        EXPECT_TRUE(Scale(img, 0).w == 1) << "a zero zoom is treated as 1 %";
    }
    { // XOR pixels scale crisp: nearest neighbour, never blended
        Image img;
        img.w = 2;
        img.h = 1;
        img.px = {0, 0};
        img.xr = {0xFFFFFFFFu, 0};
        Image big = Scale(img, 200);
        EXPECT_TRUE(big.inverts() && big.xr[0] && big.xr[1] && !big.xr[2] && !big.xr[3] && big.xr[4] && big.xr[5] &&
                    !big.xr[6] && !big.xr[7])
            << "200 % doubles an inverting pixel";
        Image odd = Scale(img, 150); // 3 px wide: the middle one is half covered
        EXPECT_TRUE(odd.w == 3 && odd.xr[0] == 0xFFFFFFFFu && odd.xr[2] == 0)
            << "at 150 % the inverting pixel stays crisp: covered or not";
        EXPECT_TRUE(Scale(Image{1, 1, {}, {0xFF000000u}}, 300).xr.empty()) << "no inverting pixels, none after scaling";
    }

    { // live cursors: the three kinds AnyDesk can hand out
        Image img;
        EXPECT_TRUE(!Read(nullptr, img)) << "Read(null) fails";
        EXPECT_TRUE(Read(LoadCursorW(nullptr, IDC_ARROW), img) && img.w > 0 && img.h > 0)
            << "the system arrow can be read";

        uint32_t px[4 * 6];
        for (auto& c : px)
            c = 0xFFE02020u;
        BYTE zeros[2 * 6] = {};
        HCURSOR alpha = MakeCursor(4, 6, px, zeros, POINT{1, 2}, false);
        EXPECT_TRUE(Read(alpha, img) && img.w == 4 && img.h == 6 && img.hot.x == 1 && img.hot.y == 2 &&
                    img.at(0, 0) == 0xFFE02020u)
            << "an alpha cursor reads back exactly";
        DestroyCursor(alpha);

        for (auto& c : px)
            c = 0;
        HCURSOR empty = MakeCursor(4, 6, px, zeros, POINT{0, 0}, false);
        // alpha all zero + AND 0 + black = opaque black ("colour without alpha")
        EXPECT_TRUE(Read(empty, img) && img.at(0, 0) == 0xFF000000u) << "a colour cursor without alpha is opaque";
        DestroyCursor(empty);

        BYTE andOnly[2 * 6];
        memset(andOnly, 0xFF, sizeof(andOnly));
        HCURSOR invisible = MakeCursor(4, 6, px, andOnly, POINT{0, 0}, false);
        EXPECT_TRUE(!Read(invisible, img)) << "a fully transparent cursor has nothing to show";
        DestroyCursor(invisible);

        // 16x16 monochrome with one inverting column: read as inverting; the
        // fallback outline (radius 2 at 200 %) pads it.
        BYTE mono[2 * 16 * 2];
        memset(mono, 0xFF, 2 * 16);       // AND: all transparent ...
        memset(mono + 2 * 16, 0, 2 * 16); // XOR: ...
        for (int y = 4; y < 12; ++y)
            mono[2 * 16 + y * 2] = 0x01; // ... except x = 7 inverting
        HCURSOR ibeam = MakeCursor(16, 16, nullptr, mono, POINT{7, 8}, true);
        EXPECT_TRUE(Read(ibeam, img) && img.w == 16 && img.h == 16 && img.inverts() && img.xr[6 * 16 + 7] &&
                    VisibleHeight(img) == 8)
            << "an inverting I-beam is read as inverting, nothing else visible";
        AddOutline(img, OutlineRadius(192));
        EXPECT_TRUE(img.w == 20 && img.h == 20 && img.hot.x == 9 && img.hot.y == 10)
            << "the fallback outline pads the canvas by radius 2 at 200 %";
        EXPECT_TRUE(img.at(9, 6) == 0xFF000000u && img.at(8, 6) == 0xFFFFFFFFu)
            << "the fallback draws inverting pixels black with a white rim";
        DestroyCursor(ibeam);
    }
}
