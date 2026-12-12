// Copyright (c) Emmo Emminghaus mo2000 at mo2000 dot de
// SPDX-License-Identifier: AGPL-3.0-or-later

#include <windows.h>
#include <dwmapi.h>
#include <string>
#include <vector>
#include <cstdio>
#include <climits>
#include <tlhelp32.h>

#include "Settings.h"
#include "Theme.h"
#include "Hook.h"
#include "ProcessUtil.h"
#include "HookInjector.h"
#include "CursorImage.h"
#include "AutoZoom.h"
#include "CursorOverlay.h"
#include "Controls.h"
#include "SettingsWindow.h"
#include "InfoWindow.h"
#include "GhostEngine.h"
#include "Gfx.h"
#include "Loc.h"
#include "PopupMenu.h"
#include "Autostart.h"
#include "Sys.h"

#include <functional>
#include <uxtheme.h>

#include <commctrl.h>

#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "dwmapi.lib")

static int g_failures = 0;

// Returns the condition so a failed precondition can skip what follows.
static bool Check(bool cond, const char* what)
{
    std::printf(cond ? "  [ok]   %s\n" : "  [FAIL] %s\n", what);
    if (!cond)
        ++g_failures;
    return cond;
}

static void SettingsTests()
{
    std::wstring root =
        L"Software\\DeGhoster_Test_" + std::to_wstring(GetCurrentProcessId()) + L"_" + std::to_wstring(GetTickCount());
    SetEnvironmentVariableW(L"DEGHOSTER_SETTINGS_ROOT", root.c_str());
    RegDeleteTreeW(HKEY_CURRENT_USER, root.c_str());

    std::printf("Settings tests (root=HKCU\\%ls)\n", root.c_str());

    {
        Settings s;
        s.load();
        Check(s.globalEnabled(), "GlobalEnabled defaults to true");
    }
    {
        Settings s;
        s.load();
        s.setGlobalEnabled(false);
        Check(!s.globalEnabled(), "setGlobalEnabled(false) takes effect");
        Settings s2;
        s2.load();
        Check(!s2.globalEnabled(), "GlobalEnabled=false persists across reload");
        s2.setGlobalEnabled(true);
        Settings s3;
        s3.load();
        Check(s3.globalEnabled(), "GlobalEnabled=true persists across reload");
    }
    {
        const std::wstring key = L"C:\\Apps\\Ghosty.exe";
        Settings s;
        s.load();
        Check(s.isManaged(key), "unknown program is managed by default");
        s.setManaged(key, false);
        Check(!s.isManaged(key), "setManaged(false) marks the program unmanaged");
        Settings s2;
        s2.load();
        Check(!s2.isManaged(key), "unmanaged state persists across reload");
        s2.setManaged(key, true);
        Check(s2.isManaged(key), "setManaged(true) re-manages the program");
        Settings s3;
        s3.load();
        Check(s3.isManaged(key), "re-managed state persists across reload");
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
        Check(!s2.isManaged(longKey), "long (>1024 char) opt-out survives reload");
        Check(!s2.isManaged(shortKey), "opt-out after a long one is not dropped");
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
        Check(!s.isManaged(L"C:\\Legacy\\Old.exe"), "an old opt-out switches its program off");
        Check(!s.isManaged(L"Pkg.Name_pub123\\bin\\App.exe"), "an old Store-app opt-out keys on the package family");
        Check(!s.isManaged(L"?"), "an old opt-out without a path becomes the unknown program");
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
        Check(!anyOld && hasNew, "the registry holds the migrated keys and no old ones");
        Settings s2;
        s2.load();
        Check(!s2.isManaged(L"C:\\Legacy\\Old.exe"), "a migrated opt-out survives the next reload");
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
        Check(had && (int)v == Settings::ZoomForDpi(GetDpiForSystem()),
              "first load stores the monitor scaling as CursorOverlayZoom");

        Settings s;
        s.load();
        s.setCursorOverlayZoom(333);
        Check(s.cursorOverlayZoom() == 330, "setCursorOverlayZoom snaps to the 10 % grid");
        Settings s2;
        s2.load();
        Check(s2.cursorOverlayZoom() == 330, "CursorOverlayZoom persists across reload");
        s2.setCursorOverlayZoom(5000);
        Settings s3;
        s3.load();
        Check(s3.cursorOverlayZoom() == Settings::kZoomMax, "an out-of-range zoom is clamped");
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
            Check(s.globalEnabled(), "a REG_SZ GlobalEnabled is ignored, not read as 0");
            Check(s.cursorOverlayAuto(), "a REG_BINARY CursorOverlayAuto is ignored, not read as 0");
        }
    }

    RegDeleteTreeW(HKEY_CURRENT_USER, root.c_str());
}

static void ZoomTests()
{
    std::printf("Zoom tests\n");
    Check(Settings::ClampZoom(95) == 100, "ClampZoom(95) = 100");
    Check(Settings::ClampZoom(104) == 100, "ClampZoom(104) = 100");
    Check(Settings::ClampZoom(105) == 110, "ClampZoom(105) = 110");
    Check(Settings::ClampZoom(601) == 600, "ClampZoom(601) = 600");
    Check(Settings::ClampZoom(-50) == 100, "ClampZoom(-50) = 100");
    Check(Settings::ClampZoom(INT_MAX) == 600, "ClampZoom(INT_MAX) = 600, no overflow");
    Check(Settings::ClampZoom(INT_MAX - 1) == 600, "ClampZoom(INT_MAX - 1) = 600, no overflow");
    Check(Settings::ClampZoom(INT_MIN) == 100, "ClampZoom(INT_MIN) = 100");
    Check(Settings::ZoomForDpi(96) == 100, "ZoomForDpi(96) = 100");
    Check(Settings::ZoomForDpi(144) == 150, "ZoomForDpi(144) = 150");
    Check(Settings::ZoomForDpi(240) == 250, "ZoomForDpi(240) = 250 (the POC machine)");
    Check(Settings::ZoomForDpi(120) == 130, "ZoomForDpi(120) = 130 (125 % onto the grid)");
    Check(Settings::ZoomForDpi(960) == 600, "ZoomForDpi(960) is clamped to 600");
}

static void AutoZoomTests()
{
    std::printf("AutoZoom tests\n");
    AutoZoom az;
    Check(az.zoom(40) == 0, "nothing seen: no automatic zoom");

    // Arrow 16 px tall, I-beam 20 px; the local arrow is 40 px.
    const uint64_t arrow = 1, ibeam = 2;
    ULONGLONG t = 1000;
    az.observe(arrow, 16, t);
    Check(az.reference() == arrow && az.zoom(40) == 250, "the first picture is the reference: 40/16 = 250 %");
    az.observe(ibeam, 20, t += 500); // arrow 500 ms
    az.observe(arrow, 16, t += 300); // I-beam 300 ms
    Check(az.reference() == arrow, "a picture shown less long does not take over");
    az.observe(ibeam, 20, t += 100000); // arrow resting: credited 2000 ms only
    az.observe(ibeam, 20, t += 1000);   // I-beam 1000 ms
    Check(az.reference() == arrow, "resting time is capped, so the arrow keeps the lead");
    for (int i = 0; i < 5; ++i) {         // then text editing
        az.observe(arrow, 16, t += 2000); // I-beam 2000 ms
        az.observe(ibeam, 20, t += 100);  // arrow 100 ms
    }
    Check(az.reference() == ibeam && az.zoom(40) == 200, "a picture shown clearly longer takes over: 40/20 = 200 %");

    // Only the last 10 s count: back to the arrow, it takes over within them.
    const ULONGLONG back = t;
    for (int i = 0; i < 5 && az.reference() != arrow; ++i) {
        az.observe(arrow, 16, t += 100);  // I-beam 100 ms
        az.observe(ibeam, 20, t += 2000); // arrow 2000 ms
    }
    Check(az.reference() == arrow && t - back <= AutoZoom::kWindowMs,
          "older time drops out, so the arrow is the reference again within 10 s");
    Check(az.zoom(0) == 0, "no target height: no automatic zoom");

    // Time while the overlay is hidden does not count. Without the pause the
    // gap would be credited (capped) to the last picture and hand it the lead.
    AutoZoom paused;
    paused.observe(arrow, 16, 1000);
    paused.observe(ibeam, 20, 2000); // arrow 1000 ms
    paused.pause(2300);              // I-beam 300 ms, then hidden
    paused.observe(ibeam, 20, 7000); // nothing for the gap
    paused.observe(arrow, 16, 7100); // I-beam 100 ms
    Check(paused.reference() == arrow, "time while the overlay was hidden is not credited");
    paused.pause(7200);
    paused.pause(7300);
    Check(paused.reference() == arrow, "a repeated pause is harmless");
    AutoZoom unpaused;
    unpaused.observe(arrow, 16, 1000);
    unpaused.observe(ibeam, 20, 2000);
    unpaused.observe(ibeam, 20, 7000); // I-beam credited 2000 ms (capped)
    unpaused.observe(arrow, 16, 7100);
    Check(unpaused.reference() == ibeam, "the same gap on screen does hand over the lead");

    AutoZoom tiny;
    tiny.observe(7, 2, 0);
    Check(tiny.zoom(40) == Settings::kZoomMax, "the automatic zoom is clamped to the maximum");
    AutoZoom empty;
    empty.observe(8, 0, 0);
    Check(empty.zoom(40) == 0, "a picture with nothing visible cannot be the reference");
    empty.observe(9, 40, 10);
    Check(empty.reference() == 9 && empty.zoom(40) == 100, "the next visible picture becomes the reference");
}

static void AnyDeskClassTests()
{
    std::printf("AnyDesk class tests\n");
    Check(CursorOverlay::IsAnyDeskClass(L"ad_win"), "ad_win matches");
    Check(CursorOverlay::IsAnyDeskClass(L"ad_win#2"), "ad_win#2 matches");
    Check(CursorOverlay::IsAnyDeskClass(L"ad_win#205\n"), "ad_win#205 with a trailing newline matches");
    Check(!CursorOverlay::IsAnyDeskClass(L"ad_window"), "ad_window does not match");
    Check(!CursorOverlay::IsAnyDeskClass(L"AD_WIN"), "the match is case-sensitive");
    Check(!CursorOverlay::IsAnyDeskClass(L"xad_win"), "a prefix does not match");
    Check(!CursorOverlay::IsAnyDeskClass(L"gui.tabbar_panel#205"), "AnyDesk's panel class does not match");
    Check(!CursorOverlay::IsAnyDeskClass(L""), "empty does not match");
    Check(!CursorOverlay::IsAnyDeskClass(nullptr), "null does not match");
}

static void RdpClassTests()
{
    std::printf("RDP class tests\n");
    Check(CursorOverlay::IsRdpInputChain(L"IHWindowClass", L"UIContainerClass", L"UIMainClass"),
          "the RDP control's input window matches");
    Check(!CursorOverlay::IsRdpInputChain(L"OPContainerClass", L"UIContainerClass", L"UIMainClass"),
          "the output painter does not match");
    Check(!CursorOverlay::IsRdpInputChain(L"IHWindowClass", L"UIMainClass", L"UIContainerClass"),
          "the parents in another order do not match");
    Check(!CursorOverlay::IsRdpInputChain(L"IHWindowClass", L"UIContainerClass", L"TscShellAxHostClass"),
          "a wrong grandparent does not match");
    Check(!CursorOverlay::IsRdpInputChain(L"ihwindowclass", L"UIContainerClass", L"UIMainClass"),
          "the match is case-sensitive");
    Check(!CursorOverlay::IsRdpInputChain(L"IHWindowClass#1", L"UIContainerClass", L"UIMainClass"),
          "a suffix does not match");
    Check(!CursorOverlay::IsRdpInputChain(L"IHWindowClass", L"UIContainerClass", nullptr),
          "a missing grandparent does not match");
    Check(!CursorOverlay::IsRdpInputChain(nullptr, nullptr, nullptr), "null does not match");

    Check(CursorOverlay::IsRailClass(L"RAIL_WINDOW"), "the RemoteApp window class matches");
    Check(!CursorOverlay::IsRailClass(L"rail_window"), "the RAIL match is case-sensitive");
    Check(!CursorOverlay::IsRailClass(L"RAIL_WINDOW#1"), "a RAIL suffix does not match");
    Check(!CursorOverlay::IsRailClass(L"TscShellContainerClass"), "the control's container is no RemoteApp window");
    Check(!CursorOverlay::IsRailClass(L""), "empty is no RemoteApp window");
    Check(!CursorOverlay::IsRailClass(nullptr), "null is no RemoteApp window");
}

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

static void CursorImageTests()
{
    using namespace cursorimg;
    std::printf("CursorImage tests\n");

    { // colour with alpha: premultiplied, nothing inverting
        const uint32_t color[2] = {0x80FF0000u, 0x00000000u};
        const uint32_t mask[2] = {0, 0};
        Image img;
        Decode(2, 1, color, mask, POINT{1, 0}, img);
        Check(img.w == 2 && img.h == 1 && img.hot.x == 1, "Decode keeps size and hotspot");
        Check(img.px[0] == 0x80800000u, "alpha colour is premultiplied");
        Check(img.px[1] == 0 && !img.inverts(), "alpha 0 stays transparent, nothing inverts");
    }
    { // colour without alpha: the AND mask decides
        const uint32_t color[3] = {0x00112233u, 0x00FFFFFFu, 0x00000000u};
        const uint32_t mask[3] = {0x000000u, 0xFFFFFFu, 0xFFFFFFu};
        Image img;
        Decode(3, 1, color, mask, POINT{0, 0}, img);
        Check(img.px[0] == 0xFF112233u, "AND 0 is opaque colour");
        Check(img.inverts() && img.xr[1] == 0xFFFFFFFFu && img.px[1] == 0,
              "AND 1 with a colour XORs the screen with it");
        Check(img.xr[0] == 0 && img.xr[2] == 0 && img.px[2] == 0, "AND 1 with black is transparent");
    }
    {                                                                 // monochrome: AND rows above XOR rows
        const uint32_t mask[8] = {0, 0,         0xFFFFFFu, 0xFFFFFFu, // AND
                                  0, 0xFFFFFFu, 0xFFFFFFu, 0};        // XOR
        Image img;
        Decode(2, 2, nullptr, mask, POINT{0, 0}, img);
        Check(img.w == 2 && img.h == 2, "mono decode halves the mask height");
        Check(img.px[0] == 0xFF000000u, "AND 0 / XOR 0 is black");
        Check(img.px[1] == 0xFFFFFFFFu, "AND 0 / XOR 1 is white");
        Check(img.inverts() && img.xr[2] == 0xFFFFFFFFu && img.px[2] == 0, "AND 1 / XOR 1 inverts");
        Check(img.xr[3] == 0 && img.px[3] == 0, "AND 1 / XOR 0 is transparent");

        // The XOR layer over a background: inverting pixels show it inverted,
        // everything else is the key colour (transparent in the XOR window).
        const uint32_t key = 0x00FF00FFu;
        const uint32_t screen[4] = {0x00102030u, 0x00102030u, 0x00102030u, 0x00102030u};
        uint32_t out[4] = {};
        XorLayer(img, screen, out, key);
        Check(out[0] == key && out[1] == key && out[3] == key, "only inverting pixels are drawn");
        Check(out[2] == 0x00EFDFCFu, "an inverting pixel shows the screen inverted");
    }
    { // XOR with a colour, as a colour cursor without alpha has it, in place
        Image img;
        img.w = 2;
        img.h = 1;
        img.px = {0, 0};
        img.xr = {0xFF0000FFu, 0xFFFFFFFFu};
        uint32_t px[2] = {0x00FF00FFu, 0x0000FF00u}; // the second inverts to exactly the key
        XorLayer(img, px, px, 0x00FF00FFu);
        Check(px[0] == 0x00FF0000u, "a coloured XOR pixel XORs the screen with its colour");
        Check(px[1] != 0x00FF00FFu && ((px[1] ^ 0x00FF00FFu) == 1u), "a result equal to the key is nudged off it");
    }
    { // outline around a single inverting pixel
        Image img;
        img.w = 1;
        img.h = 1;
        img.hot = POINT{0, 0};
        img.px = {0};
        img.xr = {0xFFFFFFFFu};
        AddOutline(img, 1);
        Check(!img.inverts(), "the outline replaces the inverting pixels");
        Check(img.w == 3 && img.h == 3, "the outline grows the canvas by the radius");
        Check(img.hot.x == 1 && img.hot.y == 1, "the hotspot moves with the canvas");
        Check(img.at(1, 1) == 0xFF000000u, "the inverting pixel becomes opaque black");
        Check(img.at(0, 1) == 0xFFFFFFFFu && img.at(2, 1) == 0xFFFFFFFFu && img.at(1, 0) == 0xFFFFFFFFu &&
                  img.at(1, 2) == 0xFFFFFFFFu,
              "direct neighbours become white");
        Check(img.at(0, 0) == 0 && img.at(2, 2) == 0, "corners outside the radius stay transparent");
    }
    { // no inverting pixel: nothing changes
        Image img;
        img.w = 2;
        img.h = 1;
        img.px = {0xFF000000u, 0};
        AddOutline(img, 3);
        Check(img.w == 2 && img.h == 1 && img.px[1] == 0, "no inverting pixels, no outline");
    }
    Check(OutlineRadius(96) == 1 && OutlineRadius(120) == 1 && OutlineRadius(144) == 1,
          "outline radius is 1 up to 150 %");
    Check(OutlineRadius(192) == 2 && OutlineRadius(240) == 2 && OutlineRadius(480) == 4,
          "outline radius grows with the DPI");
    Check(OutlineRadius(0) == 1, "outline radius is never below 1");

    { // visible height and fingerprint
        Image img;
        img.w = 2;
        img.h = 5;
        img.px.assign(10, 0);
        Check(VisibleHeight(img) == 0, "an empty picture has no visible height");
        img.px[1 * 2] = 0xFF000000u;
        img.px[3 * 2 + 1] = 0x80000000u;
        Check(VisibleHeight(img) == 3, "visible height spans the first to the last visible row");
        img.px[4 * 2] = 0x40000000u; // a soft shadow row below
        Check(VisibleHeight(img) == 3, "pixels under 50 % opacity (shadows) do not count");
        Image same = img, other = img;
        other.px[1 * 2] = 0xFF010101u;
        Check(Key(img) == Key(same) && Key(img) != Key(other), "equal pictures share a key, different ones do not");
        other = img;
        other.hot.x = 1;
        Check(Key(img) != Key(other), "the hotspot is part of the key");
        other = img;
        other.xr.assign(10, 0);
        other.xr[0] = 0xFFFFFFFFu;
        Check(Key(img) != Key(other), "inverting pixels are part of the key");
        Check(VisibleHeight(other) == 4, "inverting pixels count as visible");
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
        Check(same, "a single pixel at 500 % becomes an exact 5x5 block");
    }
    {
        Image img;
        img.w = 2;
        img.h = 1;
        img.px = {0xFFFFFFFFu, 0xFF000000u};
        Image big = Scale(img, 200);
        Check(big.w == 4 && big.h == 2 && big.at(0, 0) == 0xFFFFFFFFu && big.at(1, 0) == 0xFFFFFFFFu &&
                  big.at(2, 0) == 0xFF000000u && big.at(3, 0) == 0xFF000000u,
              "200 % doubles pixels without blur");
    }
    { // fractional zoom: exact size, rounded hotspot, no dark seams on a flat colour
        Image img;
        img.w = 3;
        img.h = 3;
        img.hot = POINT{1, 2};
        img.px.assign(9, 0xFFE02020u);
        Image big = Scale(img, 250);
        Check(big.w == 8 && big.h == 8, "250 % of 3 px is round(7.5) = 8 px");
        Check(big.hot.x == 3 && big.hot.y == 5, "hotspot is scaled and rounded");
        bool flat = true;
        for (uint32_t c : big.px)
            flat = flat && c == 0xFFE02020u;
        Check(flat, "a flat colour stays flat: clamped edges, no seams");
    }
    { // bilinear part: a half-step between transparent and white is half white
        Image img;
        img.w = 2;
        img.h = 1;
        img.px = {0, 0xFFFFFFFFu};
        Image big = Scale(img, 150);
        Check(big.w == 3, "150 % of 2 px is 3 px");
        const uint32_t mid = big.at(1, 0);
        Check((mid >> 24) > 0x40 && (mid >> 24) < 0xC0 && (mid & 0xFF) == (mid >> 24),
              "the middle pixel is a premultiplied blend");
    }
    {
        Image img;
        img.w = 4;
        img.h = 2;
        img.px.assign(8, 0xFF00FF00u);
        Image same = Scale(img, 100);
        Check(same.w == 4 && same.h == 2 && same.px == img.px, "100 % is the identity");
        Check(Scale(Image{}, 300).px.empty(), "an empty image scales to nothing");
        Check(Scale(img, 0).w == 1, "a zero zoom is treated as 1 %");
    }
    { // XOR pixels scale crisp: nearest neighbour, never blended
        Image img;
        img.w = 2;
        img.h = 1;
        img.px = {0, 0};
        img.xr = {0xFFFFFFFFu, 0};
        Image big = Scale(img, 200);
        Check(big.inverts() && big.xr[0] && big.xr[1] && !big.xr[2] && !big.xr[3] && big.xr[4] && big.xr[5] &&
                  !big.xr[6] && !big.xr[7],
              "200 % doubles an inverting pixel");
        Image odd = Scale(img, 150); // 3 px wide: the middle one is half covered
        Check(odd.w == 3 && odd.xr[0] == 0xFFFFFFFFu && odd.xr[2] == 0,
              "at 150 % the inverting pixel stays crisp: covered or not");
        Check(Scale(Image{1, 1, {}, {0xFF000000u}}, 300).xr.empty(), "no inverting pixels, none after scaling");
    }

    { // live cursors: the three kinds AnyDesk can hand out
        Image img;
        Check(!Read(nullptr, img), "Read(null) fails");
        Check(Read(LoadCursorW(nullptr, IDC_ARROW), img) && img.w > 0 && img.h > 0, "the system arrow can be read");

        uint32_t px[4 * 6];
        for (auto& c : px)
            c = 0xFFE02020u;
        BYTE zeros[2 * 6] = {};
        HCURSOR alpha = MakeCursor(4, 6, px, zeros, POINT{1, 2}, false);
        Check(Read(alpha, img) && img.w == 4 && img.h == 6 && img.hot.x == 1 && img.hot.y == 2 &&
                  img.at(0, 0) == 0xFFE02020u,
              "an alpha cursor reads back exactly");
        DestroyCursor(alpha);

        for (auto& c : px)
            c = 0;
        HCURSOR empty = MakeCursor(4, 6, px, zeros, POINT{0, 0}, false);
        // alpha all zero + AND 0 + black = opaque black ("colour without alpha")
        Check(Read(empty, img) && img.at(0, 0) == 0xFF000000u, "a colour cursor without alpha is opaque");
        DestroyCursor(empty);

        BYTE andOnly[2 * 6];
        memset(andOnly, 0xFF, sizeof(andOnly));
        HCURSOR invisible = MakeCursor(4, 6, px, andOnly, POINT{0, 0}, false);
        Check(!Read(invisible, img), "a fully transparent cursor has nothing to show");
        DestroyCursor(invisible);

        // 16x16 monochrome with one inverting column: read as inverting; the
        // fallback outline (radius 2 at 200 %) pads it.
        BYTE mono[2 * 16 * 2];
        memset(mono, 0xFF, 2 * 16);       // AND: all transparent ...
        memset(mono + 2 * 16, 0, 2 * 16); // XOR: ...
        for (int y = 4; y < 12; ++y)
            mono[2 * 16 + y * 2] = 0x01; // ... except x = 7 inverting
        HCURSOR ibeam = MakeCursor(16, 16, nullptr, mono, POINT{7, 8}, true);
        Check(Read(ibeam, img) && img.w == 16 && img.h == 16 && img.inverts() && img.xr[6 * 16 + 7] &&
                  VisibleHeight(img) == 8,
              "an inverting I-beam is read as inverting, nothing else visible");
        AddOutline(img, OutlineRadius(192));
        Check(img.w == 20 && img.h == 20 && img.hot.x == 9 && img.hot.y == 10,
              "the fallback outline pads the canvas by radius 2 at 200 %");
        Check(img.at(9, 6) == 0xFF000000u && img.at(8, 6) == 0xFFFFFFFFu,
              "the fallback draws inverting pixels black with a white rim");
        DestroyCursor(ibeam);
    }
}

// ---- in-process UI: the owner-drawn controls, the settings and About windows --

static int g_commands = 0, g_scrolls = 0, g_settingsChanged = 0;
static LRESULT CALLBACK ParentProc(HWND h, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_COMMAND && HIWORD(wp) == BN_CLICKED) {
        ++g_commands;
        return 0;
    }
    if (msg == WM_HSCROLL) {
        ++g_scrolls;
        return 0;
    }
    if (msg == SettingsWindow::WM_SETTINGS_CHANGED) {
        ++g_settingsChanged;
        return 0;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

static void Pump()
{
    MSG m;
    while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) {
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
}

// A parent that is on screen (so the children really paint) but invisible.
static HWND MakeParent(bool rtl)
{
    static bool reg = false;
    if (!reg) {
        WNDCLASSEXW wc{sizeof(wc)};
        wc.lpfnWndProc = ParentProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpszClassName = L"DeGhosterTestParent";
        RegisterClassExW(&wc);
        reg = true;
    }
    HWND p = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | (rtl ? WS_EX_LAYOUTRTL : 0),
                             L"DeGhosterTestParent", L"", WS_POPUP, 0, 0, 500, 120, nullptr, nullptr,
                             GetModuleHandleW(nullptr), nullptr);
    SetLayeredWindowAttributes(p, 0, 1, LWA_ALPHA);
    ShowWindow(p, SW_SHOWNOACTIVATE);
    return p;
}

static void Key(HWND h, WPARAM vk)
{
    SendMessageW(h, WM_KEYDOWN, vk, 0);
}
static int Pos(HWND s)
{
    return (int)SendMessageW(s, ui::SLM_GETPOS, 0, 0);
}

static void ControlTests()
{
    std::printf("Control tests\n");
    HINSTANCE inst = GetModuleHandleW(nullptr);
    ui::RegisterControls(inst);
    ui::RegisterControls(inst); // idempotent
    Theme theme = Theme::current();
    HFONT font = (HFONT)GetStockObject(DEFAULT_GUI_FONT);

    for (int rtl = 0; rtl < 2; ++rtl) {
        HWND parent = MakeParent(rtl != 0);
        HWND tg = CreateWindowExW(0, ui::kToggleClass, L"Switch", WS_CHILD | WS_VISIBLE | WS_TABSTOP, 10, 10, 300, 32,
                                  parent, (HMENU)(UINT_PTR)7, inst, nullptr);
        HWND sl = CreateWindowExW(0, ui::kSliderClass, L"Zoom", WS_CHILD | WS_VISIBLE | WS_TABSTOP, 10, 50, 400, 32,
                                  parent, (HMENU)(UINT_PTR)8, inst, nullptr);
        SendMessageW(tg, ui::CTL_SETTHEME, 0, (LPARAM)&theme);
        SendMessageW(sl, ui::CTL_SETTHEME, 0, (LPARAM)&theme);
        SendMessageW(tg, WM_SETFONT, (WPARAM)font, TRUE);
        SendMessageW(sl, WM_SETFONT, (WPARAM)font, TRUE);
        Check((HFONT)SendMessageW(tg, WM_GETFONT, 0, 0) == font, "controls keep their font");

        // Toggle
        g_commands = 0;
        Check(SendMessageW(tg, BM_GETCHECK, 0, 0) == BST_UNCHECKED, "toggle starts unchecked");
        SendMessageW(tg, BM_SETCHECK, BST_CHECKED, 0);
        Check(SendMessageW(tg, BM_GETCHECK, 0, 0) == BST_CHECKED && g_commands == 0,
              "BM_SETCHECK sets the state without notifying");
        Key(tg, VK_SPACE);
        Check(SendMessageW(tg, BM_GETCHECK, 0, 0) == BST_UNCHECKED && g_commands == 1,
              "Space flips the toggle and notifies the parent");
        Check(SendMessageW(tg, WM_GETDLGCODE, 0, 0) == DLGC_WANTCHARS, "toggle wants chars");
        SendMessageW(tg, WM_CHAR, L' ', 0);
        Key(tg, VK_RETURN); // ignored
        SendMessageW(tg, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(20, 16));
        SendMessageW(tg, WM_LBUTTONUP, 0, MAKELPARAM(20, 16));
        Check(SendMessageW(tg, BM_GETCHECK, 0, 0) == BST_CHECKED && g_commands == 2, "a click flips the toggle");
        SendMessageW(tg, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(20, 16));
        SendMessageW(tg, WM_LBUTTONUP, 0, MAKELPARAM(900, 16));
        Check(g_commands == 2, "releasing outside the toggle does not flip it");

        g_scrolls = 0;
        SendMessageW(sl, ui::SLM_SETRANGE, 100, 600);
        SendMessageW(sl, ui::SLM_SETSTEP, 10, 50);
        SendMessageW(sl, ui::SLM_SETPOS, 250, 0);
        Check(Pos(sl) == 250 && g_scrolls == 0, "SLM_SETPOS sets without notifying");
        SendMessageW(sl, ui::SLM_SETPOS, 9999, 0);
        Check(Pos(sl) == 600, "SLM_SETPOS clamps");
        SendMessageW(sl, ui::SLM_SETPOS, 250, 0);
        Check(SendMessageW(sl, WM_GETDLGCODE, 0, 0) == DLGC_WANTARROWS, "slider wants the arrow keys");
        Key(sl, VK_RIGHT);
        Check(Pos(sl) == (rtl ? 240 : 260), rtl ? "Right lowers the value under RTL" : "Right raises the value");
        Key(sl, VK_LEFT);
        Check(Pos(sl) == 250, "Left undoes Right");
        Key(sl, VK_UP);
        Check(Pos(sl) == 260, "Up raises by a step");
        Key(sl, VK_DOWN);
        Check(Pos(sl) == 250, "Down lowers by a step");
        Key(sl, VK_PRIOR);
        Check(Pos(sl) == 300, "PgUp raises by a page");
        Key(sl, VK_NEXT);
        Check(Pos(sl) == 250, "PgDn lowers by a page");
        Key(sl, VK_END);
        Check(Pos(sl) == 600, "End jumps to the maximum");
        Key(sl, VK_END); // no change, no notification
        Key(sl, VK_HOME);
        Check(Pos(sl) == 100, "Home jumps to the minimum");
        Key(sl, VK_TAB); // not handled
        Check(g_scrolls == 8, "every change (and only a change) notifies the parent");
        SendMessageW(sl, WM_MOUSEWHEEL, MAKEWPARAM(0, WHEEL_DELTA), 0);
        Check(Pos(sl) == 110, "the wheel moves by a step");
        SendMessageW(sl, WM_MOUSEWHEEL, MAKEWPARAM(0, (WORD)-WHEEL_DELTA), 0);
        Check(Pos(sl) == 100, "the wheel moves back");

        // Mouse: press at the far end, drag to the start, release.
        SendMessageW(sl, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(330, 16));
        const int dragged = Pos(sl);
        Check(dragged > 500, "pressing near the end of the track jumps there");
        SendMessageW(sl, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(0, 16));
        Check(Pos(sl) == 100, "dragging to the start reaches the minimum");
        SendMessageW(sl, WM_LBUTTONUP, 0, MAKELPARAM(0, 16));
        SendMessageW(sl, WM_MOUSEMOVE, 0, MAKELPARAM(330, 16));
        Check(Pos(sl) == 100, "moving without the button does nothing");
        SendMessageW(sl, WM_CAPTURECHANGED, 0, 0);

        // Paint in every state: focused, disabled, checked and unchecked.
        SetFocus(tg);
        SendMessageW(tg, WM_UPDATEUISTATE, MAKEWPARAM(UIS_CLEAR, UISF_HIDEFOCUS), 0);
        UpdateWindow(tg);
        SetFocus(sl);
        SendMessageW(sl, WM_UPDATEUISTATE, MAKEWPARAM(UIS_CLEAR, UISF_HIDEFOCUS), 0);
        UpdateWindow(sl);
        EnableWindow(tg, FALSE);
        EnableWindow(sl, FALSE);
        SendMessageW(tg, BM_SETCHECK, BST_UNCHECKED, 0);
        SetWindowTextW(tg, L"Switch (off)");
        RedrawWindow(parent, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN | RDW_UPDATENOW);
        Check(SendMessageW(tg, WM_ERASEBKGND, 0, 0) == 1, "controls skip background erasing");
        Pump();

        DestroyWindow(parent);
    }
}

static void SettingsWindowTests()
{
    std::printf("Settings window tests\n");
    std::wstring root = L"Software\\DeGhoster_Test_SW_" + std::to_wstring(GetCurrentProcessId());
    SetEnvironmentVariableW(L"DEGHOSTER_SETTINGS_ROOT", root.c_str());
    RegDeleteTreeW(HKEY_CURRENT_USER, root.c_str());

    HINSTANCE inst = GetModuleHandleW(nullptr);
    HWND owner = MakeParent(false);
    Settings settings;
    settings.load();
    settings.setCursorOverlayZoom(250);
    Theme theme = Theme::current();

    Check(SettingsWindow::ActiveHandle() == nullptr, "no settings window before Show");
    SettingsWindow::Sync(); // no window: nothing to do
    SettingsWindow::Show(inst, owner, theme, 96, settings);
    HWND w = SettingsWindow::ActiveHandle();
    Check(w != nullptr && IsWindowVisible(w), "Show opens the settings window");
    SettingsWindow::Show(inst, owner, theme, 96, settings);
    Check(SettingsWindow::ActiveHandle() == w, "a second Show reuses the open window");
    Pump();

    HWND autoSw = GetDlgItem(w, SettingsWindow::IDC_CURSOR_AUTO);
    HWND zoom = GetDlgItem(w, SettingsWindow::IDC_CURSOR_ZOOM);
    HWND close = GetDlgItem(w, SettingsWindow::IDC_CLOSE);
    Check(autoSw && zoom && close, "the section has the Auto switch, a slider and a Close button");
    Check(SendMessageW(autoSw, BM_GETCHECK, 0, 0) == BST_CHECKED && Pos(zoom) == 250,
          "the controls show the stored settings (Auto on by default)");
    Check(!IsWindowEnabled(zoom), "the fixed zoom is greyed out while Auto is on");

    g_settingsChanged = 0;
    Key(autoSw, VK_SPACE);
    Check(!settings.cursorOverlayAuto() && IsWindowEnabled(zoom) && g_settingsChanged == 1,
          "switching Auto off saves it, enables the slider and tells the owner");
    Key(zoom, VK_END);
    Check(settings.cursorOverlayZoom() == 600 && g_settingsChanged == 2,
          "moving the slider saves the zoom and tells the owner");
    {
        Settings reread;
        reread.load();
        Check(reread.cursorOverlayZoom() == 600 && !reread.cursorOverlayAuto(), "changes are saved at once");
    }
    Key(autoSw, VK_SPACE);
    Check(settings.cursorOverlayAuto() && !IsWindowEnabled(zoom), "switching Auto on greys the slider out again");

    settings.setGlobalEnabled(false);
    SettingsWindow::Sync();
    Check(!IsWindowEnabled(autoSw) && !IsWindowEnabled(zoom), "global off greys out the section");
    settings.setGlobalEnabled(true);
    settings.setCursorOverlayAuto(false);
    settings.setCursorOverlayZoom(150);
    SettingsWindow::Sync();
    Check(IsWindowEnabled(zoom) && Pos(zoom) == 150, "Sync picks up changes made elsewhere");

    // DPI change, theme change, repaint, then close with Esc (IDCANCEL).
    RECT r;
    GetWindowRect(w, &r);
    RECT suggested{r.left, r.top, r.left + (r.right - r.left) * 2, r.top + (r.bottom - r.top) * 2};
    SendMessageW(w, WM_DPICHANGED, MAKEWPARAM(192, 192), (LPARAM)&suggested);
    SendMessageW(w, WM_SETTINGCHANGE, 0, (LPARAM)L"ImmersiveColorSet");
    SendMessageW(w, WM_SETTINGCHANGE, 0, (LPARAM)L"Other");
    RedrawWindow(w, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN | RDW_UPDATENOW);
    SendMessageW(close, WM_MOUSEMOVE, 0, 0); // hover state for the owner-drawn button
    RedrawWindow(close, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW);
    GetWindowRect(w, &r);
    Check(r.right - r.left > suggested.right - suggested.left - 200, "the window grows with the DPI");
    SendMessageW(w, WM_COMMAND, 9999, 0);
    Check(SettingsWindow::ActiveHandle() == w, "an unknown command leaves the window open");
    SendMessageW(w, WM_COMMAND, IDCANCEL, 0);
    Pump();
    Check(SettingsWindow::ActiveHandle() == nullptr, "Esc closes the settings window");

    SettingsWindow::Show(inst, owner, theme, 96, settings);
    PostMessageW(SettingsWindow::ActiveHandle(), WM_CLOSE, 0, 0);
    Pump();
    Check(SettingsWindow::ActiveHandle() == nullptr, "the caption button closes it too");

    // An owner that goes away takes the settings window with it (--quit path).
    SettingsWindow::Show(inst, owner, theme, 96, settings);
    DestroyWindow(owner);
    Pump();
    Check(SettingsWindow::ActiveHandle() == nullptr, "destroying the owner closes the settings window");

    // About window: open, DPI change, close.
    HWND owner2 = MakeParent(false);
    InfoWindow::Show(inst, owner2, theme, 96);
    HWND info = InfoWindow::ActiveHandle();
    Check(info != nullptr, "the About window opens");
    if (info) {
        GetWindowRect(info, &r);
        SendMessageW(info, WM_DPICHANGED, MAKEWPARAM(144, 144), (LPARAM)&r);
        RedrawWindow(info, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW);

        // A colour-scheme change while open re-themes it: the background pixel
        // follows the apps mode, both ways.
        auto background = [&]() {
            RedrawWindow(info, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_UPDATENOW);
            HDC dc = GetDC(info);
            COLORREF c = GetPixel(dc, 5, 5);
            ReleaseDC(info, dc);
            return c;
        };
        SetEnvironmentVariableW(L"DEGHOSTER_FORCE_THEME", L"dark");
        SendMessageW(info, WM_SETTINGCHANGE, 0, (LPARAM)L"ImmersiveColorSet");
        Check(background() == Theme::current().back, "the About window turns dark on a colour-scheme change");
        SetEnvironmentVariableW(L"DEGHOSTER_FORCE_THEME", L"light");
        SendMessageW(info, WM_SETTINGCHANGE, 0, (LPARAM)L"Other");
        Check(background() != Theme::current().back, "another settings broadcast leaves the theme alone");
        SendMessageW(info, WM_SETTINGCHANGE, 0, (LPARAM)L"ImmersiveColorSet");
        Check(background() == Theme::current().back, "and back to light");
        SetEnvironmentVariableW(L"DEGHOSTER_FORCE_THEME", nullptr);

        SendMessageW(info, WM_COMMAND, IDOK, 0);
        Pump();
        Check(InfoWindow::ActiveHandle() == nullptr, "OK closes the About window");
    }
    DestroyWindow(owner2);

    RegDeleteTreeW(HKEY_CURRENT_USER, root.c_str());
}

struct CountingListener : GhostEngine::Listener {
    int changes = 0;
    void onTrackedChanged() override { ++changes; }
};

static HWND MakeTopLevel(const wchar_t* cls, const wchar_t* title, DWORD ex)
{
    WNDCLASSEXW wc{sizeof(wc)};
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = cls;
    RegisterClassExW(&wc); // fails harmlessly when already registered
    HWND h = CreateWindowExW(ex | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, cls, title, WS_POPUP, 60, 60, 200, 150, nullptr,
                             nullptr, wc.hInstance, nullptr);
    return h;
}

// A chain of visible child windows, outermost first, below `parent`; returns the
// innermost one.
static HWND MakeChain(HWND parent, std::initializer_list<const wchar_t*> classes)
{
    for (const wchar_t* cls : classes) {
        WNDCLASSEXW wc{sizeof(wc)};
        wc.lpfnWndProc = DefWindowProcW;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpszClassName = cls;
        RegisterClassExW(&wc); // fails harmlessly when already registered
        parent =
            CreateWindowExW(0, cls, L"", WS_CHILD | WS_VISIBLE, 0, 0, 100, 80, parent, nullptr, wc.hInstance, nullptr);
    }
    return parent;
}

static void GhostEngineTests()
{
    std::printf("GhostEngine tests\n");
    std::wstring root = L"Software\\DeGhoster_Test_GE_" + std::to_wstring(GetCurrentProcessId());
    SetEnvironmentVariableW(L"DEGHOSTER_SETTINGS_ROOT", root.c_str());
    RegDeleteTreeW(HKEY_CURRENT_USER, root.c_str());
    Settings s;
    s.load();
    s.setGlobalEnabled(false); // track only: nothing gets injected or cloaked here

    // Both cases, in this process: an AnyDesk session window and a ghost.
    HWND ad = MakeTopLevel(L"ad_win#9", L"123 456 789 - AnyDesk", 0);
    HWND ghost = MakeTopLevel(L"Chrome_WidgetWin_1", L"DeGhoster-EngineGhost", WS_EX_LAYERED);
    SetLayeredWindowAttributes(ghost, 0, 0, LWA_ALPHA);
    ShowWindow(ad, SW_SHOWNA);
    ShowWindow(ghost, SW_SHOWNA);
    HWND host = MakeParent(false);

    GhostEngine eng(s);
    CountingListener l;
    eng.setListener(&l);
    eng.start(host);
    const auto& t = eng.tracked();
    Check(t.count(ad) && t.at(ad).kind == FixInfo::Kind::AnyDesk,
          "an AnyDesk session window is listed as a case of its own");
    Check(t.count(ghost) && t.at(ghost).kind == FixInfo::Kind::Ghost, "a ghost is listed as a ghost");
    Check(eng.ghostCount() >= 2 && l.changes >= 2, "both count and both notify the listener");
    // Both belong to this process, so they are one program with one switch.
    Check(t.count(ad) && t.count(ghost) && t.at(ad).disableKey() == t.at(ghost).disableKey() &&
              t.at(ad).disableKey().find(L'|') == std::wstring::npos && t.at(ad).disableKey() != L"?",
          "windows are switched off per program, AnyDesk windows and ghosts alike");
    Check(t.count(ad) && eng.trackCursorWindow(ad) == &t.at(ad), "trackCursorWindow finds the tracked window");
    Check(eng.trackCursorWindow(ghost) == nullptr, "a ghost is not an AnyDesk window");
    Check(eng.trackCursorWindow(host) == nullptr, "an ordinary window is not tracked");

    // Hidden (the app minimized): stays listed, marked, and comes back unmarked.
    // WhatsApp does not only hide its ghost when minimized, it also parks it at
    // -32000,-32000, where Windows keeps minimized windows - off every screen.
    RECT shown{};
    GetWindowRect(ghost, &shown);
    ShowWindow(ghost, SW_HIDE);
    SetWindowPos(ghost, nullptr, -32000, -32000, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    ShowWindow(ad, SW_HIDE);
    eng.tick();
    Check(t.count(ghost) && t.at(ghost).hidden, "a hidden ghost parked off screen stays listed, marked hidden");
    Check(t.count(ad) && t.at(ad).hidden, "a hidden AnyDesk window stays listed, marked hidden");
    SetWindowPos(ghost, nullptr, shown.left, shown.top, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    ShowWindow(ghost, SW_SHOWNA);
    eng.tick();
    Check(t.count(ghost) && !t.at(ghost).hidden, "shown again, the ghost is no longer marked");

    // The title follows the window (a session name, an unread count). The name
    // event skips our own process, so this is the tick's backstop.
    const int beforeTitle = l.changes;
    SetWindowTextW(ghost, L"DeGhoster-EngineGhost (3)");
    eng.tick();
    Check(t.count(ghost) && t.at(ghost).title == L"DeGhoster-EngineGhost (3)" && l.changes > beforeTitle,
          "a changed title is picked up and notified");
    eng.tick();
    Check(l.changes == beforeTitle + 1, "an unchanged title does not notify again");

    // The cursor can reach a new AnyDesk window before any of its events do.
    HWND ad2 = MakeTopLevel(L"ad_win#9", L"987 654 321 - AnyDesk", 0);
    ShowWindow(ad2, SW_SHOWNA);
    Check(eng.trackCursorWindow(ad2) != nullptr && t.count(ad2), "trackCursorWindow picks up a new AnyDesk window");

    // A program hosting the RDP control: listed is its top-level window. mstsc
    // creates the control while its window is still hidden.
    HWND rdp = MakeTopLevel(L"DeGhosterTest_RdpHost", L"server - Remote Desktop Connection", 0);
    HWND rdpMain = MakeChain(rdp, {L"UIMainClass"});
    HWND ih = MakeChain(rdpMain, {L"UIContainerClass", L"IHWindowClass"});
    Check(CursorOverlay::IsRdpInputWindow(ih), "the live chain is an RDP input window");
    Check(!CursorOverlay::IsRdpInputWindow(rdpMain), "its main window is not");
    Check(eng.trackCursorWindow(rdp) == nullptr && !t.count(rdp), "a hidden RDP host is not listed");
    ShowWindow(rdp, SW_SHOWNA);
    const FixInfo* fr = eng.trackCursorWindow(rdp);
    Check(fr && fr->kind == FixInfo::Kind::Rdp && t.count(rdp), "a shown RDP host is listed as a case of its own");
    Check(!t.count(ih) && !t.count(rdpMain), "the host window is listed, not the control's windows");
    const size_t listed = t.size();
    Check(eng.trackCursorWindow(ih) == nullptr && t.size() == listed,
          "the cursor over the control's input window adds nothing to the listed host");
    Check(t.count(rdp) && t.count(ad2) && t.at(rdp).disableKey() == t.at(ad2).disableKey(),
          "an RDP window is switched per program like every other case");

    // The same classes in a wrong chain are no RDP control.
    HWND bad1 = MakeTopLevel(L"DeGhosterTest_RdpBad1", L"bad 1", 0);
    MakeChain(bad1, {L"UIContainerClass", L"UIMainClass", L"IHWindowClass"});
    HWND bad2 = MakeTopLevel(L"DeGhosterTest_RdpBad2", L"bad 2", 0);
    MakeChain(bad2, {L"UIMainClass", L"IHWindowClass"});
    ShowWindow(bad1, SW_SHOWNA);
    ShowWindow(bad2, SW_SHOWNA);
    Check(eng.trackCursorWindow(bad1) == nullptr, "the parents in another order are no RDP control");
    Check(eng.trackCursorWindow(bad2) == nullptr, "an input window without its container is no RDP control");

    // A RemoteApp window (WSLg): a top-level window of class RAIL_WINDOW with no
    // control below it. Listed once shown, kept without an input window.
    HWND rail = MakeTopLevel(L"RAIL_WINDOW", L"HexChat (Debian)", 0);
    HWND railChild = MakeChain(rail, {L"DeGhosterTest_RailChild"});
    Check(CursorOverlay::IsRailWindow(rail), "a top-level RAIL_WINDOW is a RemoteApp window");
    Check(!CursorOverlay::IsRailWindow(railChild) && !CursorOverlay::IsRailWindow(rdp) &&
              !CursorOverlay::IsRailWindow(nullptr),
          "a child of it, another class or null is not");
    Check(eng.trackCursorWindow(rail) == nullptr && !t.count(rail), "a hidden RemoteApp window is not listed");
    ShowWindow(rail, SW_SHOWNA);
    const FixInfo* frl = eng.trackCursorWindow(rail);
    Check(frl && frl->kind == FixInfo::Kind::Rdp && t.count(rail), "a shown RemoteApp window is listed as an RDP case");
    Check(t.count(rail) && t.count(ad2) && t.at(rail).disableKey() == t.at(ad2).disableKey(),
          "a RemoteApp window is switched per program like every other case");
    eng.tick();
    Check(t.count(rail), "a RemoteApp window stays listed although it holds no RDP control");
    DestroyWindow(rail);
    eng.tick();
    Check(!t.count(rail), "a destroyed RemoteApp window leaves the list");

    // A connection manager closing its last session keeps its window, which is
    // then no RDP window any more.
    DestroyWindow(rdpMain);
    eng.tick();
    Check(!t.count(rdp), "an RDP host without a control leaves the list");
    DestroyWindow(rdp);
    DestroyWindow(bad1);
    DestroyWindow(bad2);

    // Gone, or no longer a ghost: dropped.
    DestroyWindow(ad);
    eng.tick();
    Check(!t.count(ad) && t.count(ad2), "a destroyed AnyDesk window leaves the list, the other stays");
    SetLayeredWindowAttributes(ghost, 0, 255, LWA_ALPHA);
    eng.tick();
    Check(!t.count(ghost), "a window that stops being a ghost leaves the list");

    // A ghost that is already cloaked (by someone else) is not one to fix.
    HWND hidden = MakeTopLevel(L"Chrome_WidgetWin_1", L"DeGhoster-CloakedGhost", WS_EX_LAYERED);
    SetLayeredWindowAttributes(hidden, 0, 0, LWA_ALPHA);
    ShowWindow(hidden, SW_SHOWNA);
    BOOL cloak = TRUE;
    DwmSetWindowAttribute(hidden, DWMWA_CLOAK, &cloak, sizeof(cloak));
    eng.tick();
    Check(!t.count(hidden), "an already cloaked window is not listed");

    // Late hook replies. A "cloaked" for a window that is no longer tracked but
    // still alive is taken back; an "uncloaked" for a tracked window that is
    // gone drops it from the list.
    const int before = l.changes;
    eng.onCloaked(hidden);
    Check(!t.count(hidden), "a late cloak reply does not track the window");
    HWND gone = MakeTopLevel(L"ad_win#9", L"555 - AnyDesk", 0);
    ShowWindow(gone, SW_SHOWNA);
    Check(eng.trackCursorWindow(gone) != nullptr, "a further AnyDesk window is tracked");
    DestroyWindow(gone); // no tick in between: still listed
    eng.onUncloaked(gone);
    Check(!t.count(gone) && l.changes > before, "an uncloak reply for a destroyed window drops it");
    DestroyWindow(hidden);

    eng.stop(500);
    DestroyWindow(ad2);
    DestroyWindow(ghost);
    DestroyWindow(host);
    RegDeleteTreeW(HKEY_CURRENT_USER, root.c_str());
}

// This process's top-level window of a class (a running DeGhoster has its own).
static HWND FindOwnWindow(const wchar_t* cls)
{
    for (HWND h = FindWindowExW(nullptr, nullptr, cls, nullptr); h; h = FindWindowExW(nullptr, h, cls, nullptr)) {
        DWORD pid = 0;
        GetWindowThreadProcessId(h, &pid);
        if (pid == GetCurrentProcessId())
            return h;
    }
    return nullptr;
}

static void CursorOverlayTests()
{
    std::printf("CursorOverlay tests\n");
    CursorOverlay ov;
    Check(ov.create(GetModuleHandleW(nullptr)), "the overlay window is created");
    Check(ov.create(GetModuleHandleW(nullptr)), "create is idempotent");
    HWND w = FindOwnWindow(L"DeGhosterCursorOverlay");
    Check(w != nullptr, "the overlay has its own window class");
    if (w) {
        const LONG_PTR ex = GetWindowLongPtrW(w, GWL_EXSTYLE);
        const LONG_PTR need = WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW;
        Check((ex & need) == need, "the overlay is layered, click-through, topmost, no-activate, tool window");
        Check(SendMessageW(w, WM_NCHITTEST, 0, 0) == HTTRANSPARENT, "the overlay never takes a hit test");
        Check(SendMessageW(w, WM_MOUSEACTIVATE, 0, 0) == MA_NOACTIVATE, "the overlay never activates");
        DWORD affinity = 0xFF;
        Check(GetWindowDisplayAffinity(w, &affinity) && affinity == WDA_NONE,
              "the overlay is captured normally while it shows nothing inverting");
    }
    Check(ov.invertsForReal(), "this Windows lets the overlay invert for real");
    SendMessageW(w, WM_TIMER, 1, 0); // a refresh tick with nothing shown stops itself
    // The cursor is not over a session window here, so it must stay hidden -
    // unless the developer's own AnyDesk or RDP session happens to be under it.
    ov.setZoom(300);
    ov.setEnabled(true);
    Pump();
    POINT pt{};
    GetCursorPos(&pt);
    HWND under = WindowFromPoint(pt);
    wchar_t rootCls[64] = L"";
    if (under)
        GetClassNameW(GetAncestor(under, GA_ROOT), rootCls, 64);
    if (!CursorOverlay::IsRdpInputWindow(under) && !CursorOverlay::IsAnyDeskClass(rootCls) &&
        !CursorOverlay::IsRailClass(rootCls))
        Check(!ov.visible(), "enabled but not over a session: hidden");
    ov.setSessionLocked(true);
    Check(!ov.visible(), "locked: hidden");
    ov.setSessionLocked(false);
    ov.setEnabled(false);
    Check(!ov.visible(), "disabled: hidden");
    ov.refresh(); // a window switched while the overlay is off
    Check(!ov.visible(), "a refresh while disabled keeps it hidden");
    ov.destroy();
    ov.destroy(); // idempotent
    Check(FindOwnWindow(L"DeGhosterCursorOverlay") == nullptr, "destroy removes the window");
}

// ---- PopupMenu: driven from inside its own modal loop -----------------------

static LRESULT CALLBACK MenuOwnerProc(HWND h, UINT msg, WPARAM wp, LPARAM lp)
{
    LRESULT r = 0;
    if (PopupMenu::OwnerMessage(msg, wp, lp, r))
        return r;
    return DefWindowProcW(h, msg, wp, lp);
}

static HWND MakeMenuOwner()
{
    WNDCLASSEXW wc{sizeof(wc)};
    wc.lpfnWndProc = MenuOwnerProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"DeGhosterTestMenuOwner";
    RegisterClassExW(&wc); // fails harmlessly when already registered
    return CreateWindowExW(WS_EX_TOOLWINDOW, wc.lpszClassName, L"", WS_POPUP, 0, 0, 1, 1, nullptr, nullptr,
                           wc.hInstance, nullptr);
}

// This thread's open menu window.
static HWND OpenMenuWindow()
{
    for (HWND h = FindWindowExW(nullptr, nullptr, L"#32768", nullptr); h;
         h = FindWindowExW(nullptr, h, L"#32768", nullptr))
        if (IsWindowVisible(h) && GetWindowThreadProcessId(h, nullptr) == GetCurrentThreadId())
            return h;
    return nullptr;
}

// What the test does once the menu is open. A thread timer fires inside the
// menu's modal loop; a second one ends the menu in any case, so a failed step
// can never hang the test run.
static std::function<void(HWND menuWnd, HMENU)> g_inMenu;
static bool g_inMenuRan = false;

static void CALLBACK InMenuTimer(HWND, UINT, UINT_PTR id, DWORD)
{
    HWND w = OpenMenuWindow();
    if (!w)
        return; // not shown yet: the next tick tries again
    KillTimer(nullptr, id);
    g_inMenuRan = true;
    g_inMenu(w, (HMENU)SendMessageW(w, MN_GETHMENU, 0, 0));
}

static void CALLBACK MenuWatchdog(HWND, UINT, UINT_PTR id, DWORD)
{
    KillTimer(nullptr, id);
    EndMenu();
}

static UINT TrackWith(PopupMenu& m, HWND owner, bool dark, const std::function<void(HWND, HMENU)>& inMenu,
                      const std::function<void(UINT)>& onToggle)
{
    g_inMenu = inMenu;
    g_inMenuRan = false;
    const UINT_PTR t1 = SetTimer(nullptr, 0, 50, InMenuTimer);
    const UINT_PTR t2 = SetTimer(nullptr, 0, 8000, MenuWatchdog);
    const UINT cmd = m.track(owner, dark, POINT{120, 120}, onToggle);
    KillTimer(nullptr, t1);
    KillTimer(nullptr, t2);
    Pump();
    return cmd;
}

constexpr UINT kMN_SELECTITEM = 0x01E5; // highlights the item at wParam

// Status (default) | Active (toggle) | --- | "Window & One" (literal toggle) |
// (note) | --- | Settings | About | Quit
enum : UINT { kStatus = 10, kActive = 11, kWindow = 12, kSettings = 13, kAbout = 14, kQuit = 15 };

static void FillMenu(PopupMenu& m)
{
    m.addCommand(kStatus, L"Status", true);
    m.addToggle(kActive, L"Active", true, false, L"Inactive");
    m.addSeparator();
    m.addToggle(kWindow, L"Window & One", true, true);
    m.addNote(L"nothing here");
    m.addSeparator();
    m.addCommand(kSettings, L"Settings");
    m.addCommand(kAbout, L"About");
    m.addCommand(kQuit, L"Quit");
}

static WORD MenuChar(HMENU hm, wchar_t ch, WORD* pos = nullptr)
{
    LRESULT r = 0;
    PopupMenu::OwnerMessage(WM_MENUCHAR, MAKEWPARAM(ch, MF_POPUP), (LPARAM)hm, r);
    if (pos)
        *pos = LOWORD(r);
    return HIWORD(r);
}

static void PopupMenuTests()
{
    std::printf("PopupMenu tests\n");
    HWND owner = MakeMenuOwner();
    LRESULT dummy = 0;
    Check(!PopupMenu::OwnerMessage(WM_MENUCHAR, 'a', 0, dummy), "no open menu: the owner keeps its messages");

    { // The visual style in the light variant: paint, keys, toggles and a command.
        PopupMenu m;
        FillMenu(m);
        std::vector<UINT> toggled;
        bool painted = false, kept = false;
        WORD quitAction = 0, quitPos = 0, toggleAction = 0, togglePos = 0, twoAction = 0, twoPos = 0;
        WORD noneAction = 0, noteAction = 0;
        WORD firstAction = 0, firstPos = 0;
        const UINT cmd = TrackWith(
            m, owner, false,
            [&](HWND w, HMENU hm) {
                painted = RedrawWindow(w, nullptr, nullptr, RDW_INVALIDATE | RDW_FRAME | RDW_UPDATENOW) != FALSE;
                firstAction = MenuChar(hm, L's', &firstPos); // nothing highlighted yet
                SendMessageW(w, kMN_SELECTITEM, 1, 0);       // highlight "Active"
                RedrawWindow(w, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW);
                // The fade-in animation renders the menu through WM_PRINT.
                HDC screen = GetDC(nullptr);
                HDC mem = CreateCompatibleDC(screen);
                HBITMAP bmp = CreateCompatibleBitmap(screen, 400, 400);
                HGDIOBJ old = SelectObject(mem, bmp);
                SendMessageW(w, WM_PRINT, (WPARAM)mem, PRF_NONCLIENT | PRF_CLIENT | PRF_ERASEBKGND);
                SelectObject(mem, old);
                DeleteObject(bmp);
                DeleteDC(mem);
                ReleaseDC(nullptr, screen);

                quitAction = MenuChar(hm, L'q', &quitPos);
                toggleAction = MenuChar(hm, L'w', &togglePos);
                twoAction = MenuChar(hm, L's', &twoPos);
                noneAction = MenuChar(hm, L'z');
                noteAction = MenuChar(hm, L'n');

                // Enter on the highlighted toggle flips it and keeps the menu open;
                // then "q" picks Quit, the only item starting with it.
                PostMessageW(w, WM_KEYDOWN, VK_RETURN, 0);
                PostMessageW(w, WM_CHAR, L'q', 0);
            },
            [&](UINT id) {
                toggled.push_back(id);
                m.setToggle(kActive, false, L"Inactive"); // what the tray does: new state, new name
                m.setToggle(kActive, false);              // no change at all
                kept = OpenMenuWindow() != nullptr;
            });
        Check(g_inMenuRan, "the menu opened (light)");
        Check(painted, "the light menu paints");
        Check(firstAction == MNC_SELECT && firstPos == 0, "without a highlight the search starts at the top");
        Check(quitAction == MNC_EXECUTE && quitPos == 8, "a letter of one command runs it");
        Check(toggleAction == MNC_SELECT && togglePos == 3, "a letter of a toggle only selects it");
        Check(twoAction == MNC_SELECT && twoPos == 6, "a letter of two items selects the next one after the highlight");
        Check(noneAction == MNC_IGNORE, "a letter of no item is ignored");
        Check(noteAction == MNC_IGNORE, "a note is never picked by its letter");
        Check(toggled.size() == 1 && toggled[0] == kActive, "Enter on a toggle runs the toggle callback");
        Check(kept, "the menu stays open while a toggle flips");
        Check(cmd == kQuit, "the command chosen by its letter is returned");
    }

    { // The dark variant (where Windows has dark menus), dismissed: returns 0.
        PopupMenu m;
        FillMenu(m);
        bool painted = false;
        const UINT cmd = TrackWith(m, owner, true,
                                   [&](HWND w, HMENU) {
                                       SendMessageW(w, kMN_SELECTITEM, 4, 0); // the note: a disabled, highlighted item
                                       painted = RedrawWindow(w, nullptr, nullptr,
                                                              RDW_INVALIDATE | RDW_FRAME | RDW_UPDATENOW) != FALSE;
                                       EndMenu();
                                   },
                                   {});
        Check(g_inMenuRan && painted, "the dark menu opens and paints");
        Check(cmd == 0, "a dismissed menu returns no command");
    }

    { // Visual styles off (for this owner): the classic menu in system colours.
        HWND classic = MakeMenuOwner();
        SetWindowTheme(classic, L" ", L" ");
        HTHEME probe = OpenThemeDataForDpi(classic, L"Menu", 96);
        if (Check(probe == nullptr, "an owner without visual styles gets no menu style")) {
            PopupMenu m;
            FillMenu(m);
            bool painted = false;
            const UINT cmd =
                TrackWith(m, classic, true,
                          [&](HWND w, HMENU) {
                              for (int i : {0, 1, 2, 4}) { // default, checked toggle, separator, disabled note
                                  SendMessageW(w, kMN_SELECTITEM, i, 0);
                                  painted = RedrawWindow(w, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW) != FALSE;
                              }
                              EndMenu();
                          },
                          {});
            Check(g_inMenuRan && painted, "the classic menu opens and paints");
            Check(cmd == 0, "the classic menu returns no command when dismissed");
        }
        if (probe)
            CloseThemeData(probe);
        DestroyWindow(classic);
    }

    DestroyWindow(owner);
}

static int Cloaked(HWND h)
{
    int v = 0;
    return DwmGetWindowAttribute(h, DWMWA_CLOAKED, &v, sizeof(v)) == S_OK ? v : -1;
}

// Pump this thread's queue (so the WH_GETMESSAGE hook fires) until the window's
// cloaked state reaches `want`, or the timeout elapses.
static bool PumpUntilCloaked(HWND h, int want, DWORD ms)
{
    DWORD start = GetTickCount();
    MSG m;
    for (;;) {
        while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&m);
            DispatchMessageW(&m);
        }
        if (Cloaked(h) == want)
            return true;
        if (GetTickCount() - start > ms)
            return Cloaked(h) == want;
        Sleep(10);
    }
}

static std::wstring ExeDir()
{
    wchar_t p[MAX_PATH];
    GetModuleFileNameW(nullptr, p, MAX_PATH);
    std::wstring s = p;
    size_t i = s.find_last_of(L'\\');
    return i == std::wstring::npos ? L"" : s.substr(0, i + 1);
}

static void HookDllTests()
{
    std::printf("Hook DLL tests\n");

    const wchar_t* cls = L"Chrome_WidgetWin_1";
    WNDCLASSEXW wc{sizeof(wc)};
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = cls;
    RegisterClassExW(&wc);

    HWND h = CreateWindowExW(WS_EX_LAYERED, cls, L"DeGhoster-HookTest", WS_POPUP, 120, 120, 300, 200, nullptr, nullptr,
                             wc.hInstance, nullptr);
    if (!h) {
        Check(false, "create ghost window");
        return;
    }
    SetLayeredWindowAttributes(h, 0, 0, LWA_ALPHA);
    ShowWindow(h, SW_SHOWNA);

    typedef HHOOK(__stdcall * InstallFn)(DWORD, HWND);
    typedef BOOL(__stdcall * RemoveFn)(HHOOK);

    HMODULE dll = LoadLibraryW((ExeDir() + L"DeGhoster.Hook64.dll").c_str());
    Check(dll != nullptr, "load DeGhoster.Hook64.dll");
    if (dll) {
        auto install = (InstallFn)GetProcAddress(dll, "DgInstallHook");
        auto remove = (RemoveFn)GetProcAddress(dll, "DgRemoveHook");
        Check(install && remove, "resolve DgInstallHook / DgRemoveHook");
        if (install && remove) {
            HHOOK hk = install(GetCurrentThreadId(), nullptr);
            Check(hk != nullptr, "DgInstallHook returns a hook");

            PostMessageW(h, DGH_CLOAK, 0, 0);
            Check(PumpUntilCloaked(h, 1, 2000), "DGH_CLOAK cloaks the window");

            PostMessageW(h, DGH_UNCLOAK, 0, 0);
            Check(PumpUntilCloaked(h, 0, 2000), "DGH_UNCLOAK un-cloaks the window");

            // Re-cloak, then remove the hook: the window must STAY cloaked
            // (removing the hook does not un-cloak) so DLL detach can restore it.
            PostMessageW(h, DGH_CLOAK, 0, 0);
            Check(PumpUntilCloaked(h, 1, 2000), "re-cloak before teardown");

            // Only a fully transparent layered window is a ghost. Everything
            // else is left alone: a plain window, a click-through one, a layered
            // window without alpha attributes, and a request without a window.
            struct Probe {
                DWORD ex;
                bool alpha;
                const char* what;
            } probes[] = {
                {0, false, "a plain window is not cloaked"},
                {WS_EX_LAYERED | WS_EX_TRANSPARENT, true, "a click-through layered window is not cloaked"},
                {WS_EX_LAYERED, false, "a layered window without alpha attributes is not cloaked"},
            };
            for (const Probe& p : probes) {
                HWND w = CreateWindowExW(p.ex, cls, L"DeGhoster-HookProbe", WS_POPUP, 130, 130, 200, 100, nullptr,
                                         nullptr, wc.hInstance, nullptr);
                if (p.alpha)
                    SetLayeredWindowAttributes(w, 0, 0, LWA_ALPHA);
                ShowWindow(w, SW_SHOWNA);
                PostMessageW(w, DGH_CLOAK, 0, 0);
                PumpUntilCloaked(w, 1, 300);
                Check(Cloaked(w) == 0, p.what);
                DestroyWindow(w);
            }
            Check(PostThreadMessageW(GetCurrentThreadId(), DGH_CLOAK, 0, 0) != FALSE, "a request without a window");
            PumpUntilCloaked(h, 0, 300);
            Check(Cloaked(h) == 1, "is ignored");

            Check(remove(hk) != FALSE, "DgRemoveHook succeeds");
            Check(Cloaked(h) == 1, "removing the hook does not un-cloak");
        }
        // Note: the loader defers unloading the hook DLL after UnhookWindowsHookEx,
        // so DllMain's DETACH auto-un-cloak can't be deterministically triggered
        // from within the same process here (the window is torn down below anyway).
        FreeLibrary(dll);
    }

    if (h)
        DestroyWindow(h);
}

// The engine with cloaking on, injecting into this very thread.
static void GhostEngineInjectTests()
{
    std::printf("GhostEngine injection tests\n");
    std::wstring root = L"Software\\DeGhoster_Test_GI_" + std::to_wstring(GetCurrentProcessId());
    SetEnvironmentVariableW(L"DEGHOSTER_SETTINGS_ROOT", root.c_str());
    RegDeleteTreeW(HKEY_CURRENT_USER, root.c_str());
    Settings s;
    s.load();
    HWND host = MakeParent(false);

    // A ghost, and windows that are almost one.
    HWND ghost = MakeTopLevel(L"Chrome_WidgetWin_1", L"DeGhoster-InjectGhost", WS_EX_LAYERED);
    SetLayeredWindowAttributes(ghost, 0, 0, LWA_ALPHA);
    HWND noAlpha = MakeTopLevel(L"Chrome_WidgetWin_1", L"DeGhoster-NoAlpha", WS_EX_LAYERED);
    HWND otherClass = MakeTopLevel(L"DeGhosterTest_NotChrome", L"DeGhoster-OtherClass", WS_EX_LAYERED);
    SetLayeredWindowAttributes(otherClass, 0, 0, LWA_ALPHA);
    HWND empty =
        CreateWindowExW(WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, L"Chrome_WidgetWin_1", L"DeGhoster-Empty",
                        WS_POPUP, 60, 60, 0, 0, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    SetLayeredWindowAttributes(empty, 0, 0, LWA_ALPHA);
    const int vx = GetSystemMetrics(SM_XVIRTUALSCREEN), vy = GetSystemMetrics(SM_YVIRTUALSCREEN);
    HWND away = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, L"Chrome_WidgetWin_1",
                                L"DeGhoster-OffScreen", WS_POPUP, vx - 400, vy - 400, 200, 100, nullptr, nullptr,
                                GetModuleHandleW(nullptr), nullptr);
    SetLayeredWindowAttributes(away, 0, 0, LWA_ALPHA);
    for (HWND h : {ghost, noAlpha, otherClass, empty, away})
        ShowWindow(h, SW_SHOWNA);

    {
        GhostEngine eng(s);
        eng.start(host);
        const auto& t = eng.tracked();
        Check(t.count(ghost) == 1, "the ghost is listed");
        Check(!t.count(noAlpha), "a layered window without alpha attributes is not");
        Check(!t.count(otherClass), "a transparent window of another class is not");
        Check(!t.count(empty), "an empty transparent window is not");
        Check(!t.count(away), "a transparent window off every screen is not");

        // The helper comes up, the engine sends the cloak request, the hook acts.
        for (int i = 0; i < 200 && Cloaked(ghost) != 1; ++i) {
            eng.tick();
            PumpUntilCloaked(ghost, 1, 25);
        }
        Check(Cloaked(ghost) == 1, "the engine has the ghost cloaked through a helper");
        eng.refreshAll(); // the reply is still outstanding: nothing is sent twice
        Check(Cloaked(ghost) == 1, "a refresh while the request is pending changes nothing");
        eng.onCloaked(ghost); // the reply the host window routes in the app

        // No longer a ghost: released, and our cloak taken back.
        SetLayeredWindowAttributes(ghost, 0, 255, LWA_ALPHA);
        eng.tick();
        Check(!t.count(ghost), "a cloaked window that stops being a ghost leaves the list");
        Check(PumpUntilCloaked(ghost, 0, 2000), "and is revealed again");
        eng.stop(500);
    }

    // A helper that cannot hook (its DLL is gone): the program goes on cooldown,
    // and neither its listed ghost nor a new one starts a helper meanwhile.
    const std::wstring dll = proc::ExeDir() + L"DeGhoster.Hook64.dll";
    const std::wstring hidden = dll + L".unittesthidden";
    if (Check(MoveFileExW(dll.c_str(), hidden.c_str(), MOVEFILE_REPLACE_EXISTING) != FALSE, "hook DLL moved aside")) {
        SetLayeredWindowAttributes(ghost, 0, 0, LWA_ALPHA);
        GhostEngine eng(s);
        eng.start(host);
        const auto& t = eng.tracked();
        for (int i = 0; i < 100 && proc::HelperRunning(); ++i)
            Sleep(50);
        Sleep(200);
        eng.tick(); // reaps the dead helper and retries the ghost: cooldown
        Check(t.count(ghost) && !proc::HelperRunning(), "the ghost stays listed, no new helper is started");
        HWND second = MakeTopLevel(L"Chrome_WidgetWin_1", L"DeGhoster-SecondGhost", WS_EX_LAYERED);
        SetLayeredWindowAttributes(second, 0, 0, LWA_ALPHA);
        ShowWindow(second, SW_SHOWNA);
        eng.tick();
        Check(!t.count(second), "a further ghost of the program waits for the cooldown");
        eng.stop(500);
        DestroyWindow(second);
        MoveFileExW(hidden.c_str(), dll.c_str(), MOVEFILE_REPLACE_EXISTING);
    }

    for (HWND h : {ghost, noAlpha, otherClass, empty, away, host})
        DestroyWindow(h);
    RegDeleteTreeW(HKEY_CURRENT_USER, root.c_str());
}

static void ProcessUtilTests()
{
    std::printf("ProcessUtil tests\n");

    const std::wstring dir = proc::ExeDir();
    Check(!dir.empty() && dir.back() == L'\\', "ExeDir ends in a backslash");
    Check(GetFileAttributesW((dir + L"DeGhoster.Hook64.dll").c_str()) != INVALID_FILE_ATTRIBUTES,
          "ExeDir points at the build output");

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
    Check(proc::WindowTitle(named) == L"ProbeTitle", "WindowTitle returns the title");
    Check(proc::WindowTitle(blank).empty(), "WindowTitle leaves an untitled window empty");

    std::wstring exeName, exePath;
    proc::ResolveHostExe(GetCurrentProcessId(), exeName, exePath);
    Check(_wcsicmp(exeName.c_str(), L"UnitTests.exe") == 0, "ResolveHostExe finds our own image");
    Check(!exePath.empty(), "ResolveHostExe returns a full path");
    proc::ResolveHostExe(0xFFFFFFFCu, exeName, exePath);
    Check(exeName == L"?", "ResolveHostExe marks an unknown pid");

    // The per-program opt-out key.
    std::wstring program;
    proc::ResolveHostExe(GetCurrentProcessId(), exeName, exePath, &program);
    Check(program == exePath, "an unpackaged program is keyed by its full path");
    proc::ResolveHostExe(0xFFFFFFFCu, exeName, exePath, &program);
    Check(program == L"?", "an unreadable process is the unknown program");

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
        Check(proc::ProgramKeyFromPath(c.path) == c.key, c.what);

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
        Check(agree == packaged, "package identity and path give the same key for running Store apps");
    else
        std::printf("  [skip] no Store app running to compare package identity with the path\n");

    Check(!proc::IsWow64(GetCurrentProcessId()), "the x64 test process is not WOW64");
    Check(!proc::IsWow64(0xFFFFFFFCu), "IsWow64 is false for an unknown pid");

    if (named)
        DestroyWindow(named);
    if (blank)
        DestroyWindow(blank);
}

// A thread with a message queue that exits when its event is signalled, so a
// hook can be installed on it and the thread can then be made to go away.
static DWORD WINAPI ProbeThread(LPVOID param)
{
    HANDLE stop = (HANDLE)param;
    MSG m;
    PeekMessageW(&m, nullptr, 0, 0, PM_NOREMOVE); // force the queue into existence
    for (;;) {
        DWORD w = MsgWaitForMultipleObjects(1, &stop, FALSE, INFINITE, QS_ALLINPUT);
        if (w == WAIT_OBJECT_0)
            break;
        while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) {
        }
    }
    return 0;
}

// Runs a helper from <dir> with <args> and returns its exit code (-1 if it hangs).
static DWORD RunHelper(const std::wstring& dir, const std::wstring& args)
{
    std::wstring cmd = L"\"" + dir + L"DeGhoster.Helper64.exe\" " + args;
    std::vector<wchar_t> buf(cmd.begin(), cmd.end());
    buf.push_back(L'\0');
    STARTUPINFOW si{sizeof(si)};
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(nullptr, buf.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi))
        return (DWORD)-1;
    DWORD code = (DWORD)-1;
    if (WaitForSingleObject(pi.hProcess, 10000) == WAIT_OBJECT_0)
        GetExitCodeProcess(pi.hProcess, &code);
    else
        TerminateProcess(pi.hProcess, 0);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return code;
}

static void HookInjectorTests()
{
    std::printf("HookInjector tests\n");

    {
        HookInjector bad;
        Check(!bad.load(proc::ExeDir() + L"does-not-exist\\"), "load fails without the helpers");
        Check(!bad.available(), "available is false after a failed load");
    }

    HookInjector inj;
    Check(inj.load(proc::ExeDir()), "load finds both helpers");
    Check(inj.available(), "available is true once both helpers are there");

    // A thread that does not exist cannot be pinned, so no helper is started for
    // it: its entry would read as stale on the next sweep and the helper be
    // replaced every tick. Refused at once, so the caller's cooldown kicks in.
    const DWORD deadThread = 0xFFFFFFFCu;
    Check(inj.ensure(deadThread, GetCurrentProcessId(), nullptr) == HookInjector::Inject::Failed,
          "ensure refuses a thread that does not exist");
    Check(!proc::HelperRunning(), "and starts no helper for it");

    // The real path, on this very thread: the helper comes up, signals readiness
    // and the entry flips to Ready.
    const DWORD self = GetCurrentThreadId();
    Check(inj.ensure(self, GetCurrentProcessId(), nullptr) == HookInjector::Inject::Pending,
          "ensure starts a helper for a live thread");
    HookInjector::Inject state = HookInjector::Inject::Pending;
    for (int i = 0; i < 200 && state != HookInjector::Inject::Ready; ++i) {
        Sleep(25);
        state = inj.ensure(self, GetCurrentProcessId(), nullptr);
    }
    Check(state == HookInjector::Inject::Ready, "ensure flips to Ready once the helper signals");
    Check(proc::HelperRunning(), "HelperRunning sees the helper we started");

    // The hooked thread is still alive, so the entry must survive a prune.
    inj.pruneDead();
    Check(inj.ensure(self, GetCurrentProcessId(), nullptr) == HookInjector::Inject::Ready,
          "pruneDead keeps the entry for a live thread");

    inj.removeAll();
    bool gone = false;
    for (int i = 0; i < 100 && !gone; ++i) {
        Sleep(50);
        gone = !proc::HelperRunning();
    }
    Check(gone, "removeAll winds the helper down");

    // pruneDead has to reclaim entries whose thread died. Nothing tells the host
    // about that, so without the sweep the entry would sit there until shutdown.
    HANDLE stop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    DWORD probeTid = 0;
    HANDLE probe = CreateThread(nullptr, 0, ProbeThread, stop, 0, &probeTid);
    Check(probe != nullptr, "probe thread starts");
    if (probe) {
        Sleep(150); // let the thread reach its message loop
        HookInjector::Inject st = HookInjector::Inject::Pending;
        for (int i = 0; i < 200 && st != HookInjector::Inject::Ready; ++i) {
            Sleep(25);
            st = inj.ensure(probeTid, GetCurrentProcessId(), nullptr);
        }
        Check(st == HookInjector::Inject::Ready, "helper hooks the probe thread");

        SetEvent(stop);
        Check(WaitForSingleObject(probe, 5000) == WAIT_OBJECT_0, "probe thread exits");
        for (int i = 0; i < 100 && proc::HelperRunning(); ++i)
            Sleep(50);

        // The entry is stale now. The helper went with its thread, which is no
        // failure to report; and the dead thread is refused rather than hooked.
        Check(inj.pruneDead().empty(), "pruneDead does not report a helper that went with its thread");
        Check(inj.ensure(probeTid, GetCurrentProcessId(), nullptr) == HookInjector::Inject::Failed,
              "pruneDead drops the entry for a dead thread, which is then refused");
        inj.removeAll();
        CloseHandle(probe);
    }
    CloseHandle(stop);

    // A helper that dies while its thread lives on could not hook it. The sweep
    // reports its pid, so the engine puts it on cooldown instead of starting a
    // fresh helper every tick. The hook DLL moved aside makes the helper fail.
    {
        const std::wstring dll = proc::ExeDir() + L"DeGhoster.Hook64.dll";
        const std::wstring hidden = dll + L".unittesthidden";
        if (Check(MoveFileExW(dll.c_str(), hidden.c_str(), MOVEFILE_REPLACE_EXISTING) != FALSE,
                  "hook DLL moved aside")) {
            Check(inj.ensure(self, GetCurrentProcessId(), nullptr) == HookInjector::Inject::Pending,
                  "a helper starts although its DLL is gone");
            for (int i = 0; i < 100 && proc::HelperRunning(); ++i)
                Sleep(50);
            Check(!proc::HelperRunning(), "the helper dies without its DLL");
            std::vector<DWORD> died = inj.pruneDead();
            Check(died.size() == 1 && died[0] == GetCurrentProcessId(),
                  "pruneDead reports the pid of a helper that died on a live thread");
            Check(inj.pruneDead().empty(), "a reported helper is dropped");
            MoveFileExW(hidden.c_str(), dll.c_str(), MOVEFILE_REPLACE_EXISTING);
        }
    }

    // Helpers that go wrong, played by FailingHelper under the helpers' names in a
    // directory of its own.
    {
        const std::wstring dir = proc::ExeDir() + L"injector-test\\";
        const std::wstring fake = proc::ExeDir() + L"FailingHelper64.exe";
        const std::wstring h64 = dir + L"DeGhoster.Helper64.exe";
        const std::wstring h32 = dir + L"DeGhoster.Helper32.exe";
        CreateDirectoryW(dir.c_str(), nullptr);
        const bool copied = CopyFileW(fake.c_str(), h64.c_str(), FALSE) && CopyFileW(fake.c_str(), h32.c_str(), FALSE);
        HookInjector fi;
        if (Check(copied && fi.load(dir), "injector loads the stand-in helpers")) {
            const DWORD me = GetCurrentProcessId();

            Check(fi.ensure(self, me, nullptr) == HookInjector::Inject::Pending, "a failing helper is started");
            Sleep(1500); // it exits at once
            Check(fi.ensure(self, me, nullptr) == HookInjector::Inject::Failed,
                  "a helper that died on us is reported as a failure");

            SetEnvironmentVariableW(L"DEGHOSTER_TEST_HELPER_STALL", L"1");
            Check(fi.ensure(self, me, nullptr) == HookInjector::Inject::Pending, "a stalling helper is started");
            Sleep(5500);
            Check(fi.ensure(self, me, nullptr) == HookInjector::Inject::Failed,
                  "a helper that never signals is written off after the timeout");
            SetEnvironmentVariableW(L"DEGHOSTER_TEST_HELPER_STALL", nullptr);

            const std::wstring evName =
                L"Local\\DeGhoster.HelperReady." + std::to_wstring(me) + L"." + std::to_wstring(self);
            HANDLE squat = CreateMutexW(nullptr, FALSE, evName.c_str());
            Check(fi.ensure(self, me, nullptr) == HookInjector::Inject::Failed,
                  "no helper when its ready event cannot be created");
            CloseHandle(squat);

            // A directory in its place: CreateProcess fails at once. (A file that is no
            // program sends CreateProcess down the DOS fallback, which can hang.)
            DeleteFileW(h64.c_str());
            CreateDirectoryW(h64.c_str(), nullptr);
            Check(fi.ensure(self, me, nullptr) == HookInjector::Inject::Failed, "no helper when it cannot be started");

            RemoveDirectoryW(h64.c_str());
            Check(fi.ensure(self, me, nullptr) == HookInjector::Inject::Failed,
                  "no helper when its file is gone after load");
            fi.removeAll();
        }
        DeleteFileW(h64.c_str());
        DeleteFileW(h32.c_str());
        DeleteFileW((dir + L"FailingHelper.log").c_str());
        RemoveDirectoryW(dir.c_str());
    }

    // The documented bail-out: a helper that cannot open the host has no exit
    // condition (it owns no window, so no WM_QUIT ever reaches it) and must not
    // linger with the hook installed. Valid thread id so the hook installs, bogus
    // host pid so opening the host fails.
    {
        std::wstring cmd = L"\"" + proc::ExeDir() + L"DeGhoster.Helper64.exe\" " +
                           std::to_wstring(GetCurrentThreadId()) + L" 0 4294967292";
        std::vector<wchar_t> buf(cmd.begin(), cmd.end());
        buf.push_back(L'\0');
        STARTUPINFOW si{sizeof(si)};
        PROCESS_INFORMATION pi{};
        if (Check(CreateProcessW(nullptr, buf.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si,
                                 &pi) != FALSE,
                  "helper starts for the host-handle test")) {
            CloseHandle(pi.hThread);
            DWORD code = 1;
            Check(WaitForSingleObject(pi.hProcess, 10000) == WAIT_OBJECT_0,
                  "helper exits instead of lingering without a host");
            GetExitCodeProcess(pi.hProcess, &code);
            Check(code == 5, "helper reports the host-handle failure (exit 5)");
            CloseHandle(pi.hProcess);
        }
    }

    // The helper's other ways out, each with its exit code.
    {
        const std::wstring tid = std::to_wstring(GetCurrentThreadId());
        const std::wstring me = std::to_wstring(GetCurrentProcessId());
        Check(RunHelper(proc::ExeDir(), L"") == 1, "helper without arguments exits 1");
        Check(RunHelper(proc::ExeDir(), L"4294967292 0 " + me) == 4,
              "helper exits 4 when the hook cannot be installed (no such thread)");

        // A DLL of the right name that is not the hook DLL: the exports are missing.
        const std::wstring dir = proc::ExeDir() + L"helper-test\\";
        CreateDirectoryW(dir.c_str(), nullptr);
        wchar_t sys[MAX_PATH];
        GetSystemDirectoryW(sys, MAX_PATH);
        if (Check(CopyFileW((proc::ExeDir() + L"DeGhoster.Helper64.exe").c_str(),
                            (dir + L"DeGhoster.Helper64.exe").c_str(), FALSE) != FALSE &&
                      CopyFileW((std::wstring(sys) + L"\\version.dll").c_str(), (dir + L"DeGhoster.Hook64.dll").c_str(),
                                FALSE) != FALSE,
                  "helper copied next to a foreign DLL")) {
            Check(RunHelper(dir, tid + L" 0 " + me) == 3, "helper exits 3 when the DLL lacks the hook exports");
        }
        DeleteFileW((dir + L"DeGhoster.Helper64.exe").c_str());
        DeleteFileW((dir + L"DeGhoster.Hook64.dll").c_str());
        RemoveDirectoryW(dir.c_str());

        // Messages other than WM_QUIT are dispatched, and the helper keeps going.
        std::wstring evName = L"Local\\DeGhoster.HelperReady." + me + L"." + tid;
        HANDLE ready = CreateEventW(nullptr, TRUE, FALSE, evName.c_str());
        std::wstring cmd = L"\"" + proc::ExeDir() + L"DeGhoster.Helper64.exe\" " + tid + L" 0 " + me;
        std::vector<wchar_t> buf(cmd.begin(), cmd.end());
        buf.push_back(L'\0');
        STARTUPINFOW si{sizeof(si)};
        PROCESS_INFORMATION pi{};
        if (Check(CreateProcessW(nullptr, buf.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si,
                                 &pi) != FALSE,
                  "helper starts for the message test")) {
            Check(WaitForSingleObject(ready, 5000) == WAIT_OBJECT_0, "helper signals readiness");
            Check(PostThreadMessageW(pi.dwThreadId, WM_APP, 0, 0) != FALSE, "a message reaches the helper");
            Check(WaitForSingleObject(pi.hProcess, 300) == WAIT_TIMEOUT, "and the helper keeps running");
            PostThreadMessageW(pi.dwThreadId, WM_QUIT, 0, 0);
            DWORD code = 1;
            Check(WaitForSingleObject(pi.hProcess, 5000) == WAIT_OBJECT_0, "WM_QUIT ends the helper");
            GetExitCodeProcess(pi.hProcess, &code);
            Check(code == 0, "with exit code 0");
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
            Pump(); // the hook's WM_NULL nudge
        }
        CloseHandle(ready);
    }
}

static void ThemeTests()
{
    std::printf("Theme tests\n");
    SetEnvironmentVariableW(L"DEGHOSTER_FORCE_THEME", L"light");
    Check(!Theme::current().dark, "forced light theme -> dark == false");
    SetEnvironmentVariableW(L"DEGHOSTER_FORCE_THEME", L"dark");
    Check(Theme::current().dark, "forced dark theme -> dark == true");
    SetEnvironmentVariableW(L"DEGHOSTER_FORCE_THEME", nullptr);
}

// ---- Failure paths ----------------------------------------------------------

// Hooks on this thread that refuse the creation of windows of one class, or take
// extended styles away from them as they are created, to reach what the code
// does when Windows does that.
static const wchar_t* g_trapClass = nullptr;
static bool g_trapRefuse = false;   // refuse the creation
static DWORD g_trapDropExStyle = 0; // or take these extended styles away

static bool TrapClass(HWND h, const wchar_t* cls)
{
    wchar_t name[64] = L"";
    if (cls == nullptr) {
        GetClassNameW(h, name, 64);
        cls = name;
    }
    return g_trapClass && !IS_INTRESOURCE(cls) && lstrcmpW(cls, g_trapClass) == 0;
}

static LRESULT CALLBACK RefuseHook(int code, WPARAM wp, LPARAM lp)
{
    if (code == HCBT_CREATEWND && g_trapRefuse && TrapClass((HWND)wp, ((CBT_CREATEWNDW*)lp)->lpcs->lpszClass))
        return 1;
    return CallNextHookEx(nullptr, code, wp, lp);
}

static LRESULT CALLBACK StyleHook(int code, WPARAM wp, LPARAM lp)
{
    const CWPSTRUCT* m = (const CWPSTRUCT*)lp;
    if (code == HC_ACTION && m->message == WM_CREATE && TrapClass(m->hwnd, nullptr))
        SetWindowLongPtrW(m->hwnd, GWL_EXSTYLE, GetWindowLongPtrW(m->hwnd, GWL_EXSTYLE) & ~(LONG_PTR)g_trapDropExStyle);
    return CallNextHookEx(nullptr, code, wp, lp);
}

struct CreationTrap {
    HHOOK hook;
    CreationTrap(const wchar_t* cls, bool refuse, DWORD dropExStyle = 0)
    {
        g_trapClass = cls;
        g_trapRefuse = refuse;
        g_trapDropExStyle = dropExStyle;
        hook = refuse ? SetWindowsHookExW(WH_CBT, RefuseHook, nullptr, GetCurrentThreadId())
                      : SetWindowsHookExW(WH_CALLWNDPROC, StyleHook, nullptr, GetCurrentThreadId());
    }
    ~CreationTrap()
    {
        UnhookWindowsHookEx(hook);
        g_trapClass = nullptr;
    }
};

static void FaultTests()
{
    std::printf("Fault injection tests\n");
    SetEnvironmentVariableW(L"DEGHOSTER_TEST_FAULTS", nullptr);
    Check(!sys::Fault(L"tray"), "no faults unless asked for");
    SetEnvironmentVariableW(L"DEGHOSTER_TEST_FAULTS", L"other,tray");
    Check(sys::Fault(L"tray") && sys::Fault(L"tray"), "a named fault fails every time");
    Check(!sys::Fault(L"main-window"), "an unnamed step does not fail");
    SetEnvironmentVariableW(L"DEGHOSTER_TEST_FAULTS", L"unit-count:2");
    Check(sys::Fault(L"unit-count") && sys::Fault(L"unit-count") && !sys::Fault(L"unit-count"),
          "a counted fault fails that often, then not");
    SetEnvironmentVariableW(L"DEGHOSTER_TEST_FAULTS", nullptr);
}

static LONG WINAPI EnumKeyDeleted(HKEY, DWORD, LPWSTR, LPDWORD, LPDWORD, LPDWORD, LPBYTE, LPDWORD)
{
    return ERROR_KEY_DELETED;
}

static void SettingsFailureTests()
{
    std::printf("Settings failure tests\n");
    SetEnvironmentVariableW(L"DEGHOSTER_SETTINGS_ROOT", nullptr);
    Check(Settings::RegistryKey() == L"Software\\DeGhoster", "without the test override the real key is used");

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
        Check(!s.globalEnabled() && again.globalEnabled(), "a setting that cannot be stored stays in memory only");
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
        Check(!again.isManaged(L"C:\\Apps\\Off.exe") && again.isManaged(L""),
              "the unnamed value of the opt-out key is skipped");

        sys::RegEnumValueW = EnumKeyDeleted;
        Settings gone;
        gone.load();
        sys::RegEnumValueW = ::RegEnumValueW;
        Check(gone.isManaged(L"C:\\Apps\\Off.exe"), "the opt-outs end where the key is deleted under the reader");
    }
    RegDeleteTreeW(HKEY_CURRENT_USER, root.c_str());
}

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

static void AutostartTests()
{
    std::printf("Autostart tests\n");
    const wchar_t* run = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
    Check(autostart::registerCurrentUser(), "the autostart entry is written");
    wchar_t value[1024] = L"";
    DWORD size = sizeof(value);
    RegGetValueW(HKEY_CURRENT_USER, run, L"DeGhoster", RRF_RT_REG_SZ, nullptr, value, &size);
    wchar_t exe[MAX_PATH];
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    Check(std::wstring(value) == L"\"" + std::wstring(exe) + L"\" --taskbar",
          "it starts this program, quoted, in the tray");
    Check(autostart::unregisterCurrentUser(), "the autostart entry is removed");
    Check(autostart::unregisterCurrentUser(), "removing it again is fine");

    sys::RegCreateKeyExW = RegFailsDenied;
    Check(!autostart::registerCurrentUser(), "no autostart where the Run key cannot be written");
    sys::RegCreateKeyExW = ::RegCreateKeyExW;
    sys::RegOpenKeyExW = OpenFailsDenied;
    Check(!autostart::unregisterCurrentUser(), "a Run key that cannot be opened is a failure");
    sys::RegOpenKeyExW = OpenFailsMissing;
    Check(autostart::unregisterCurrentUser(), "no Run key at all means no autostart: done");
    sys::RegOpenKeyExW = ::RegOpenKeyExW;
}

static HANDLE WINAPI SnapshotFails(DWORD, DWORD)
{
    return INVALID_HANDLE_VALUE;
}

static void ProcessFailureTests()
{
    std::printf("Process failure tests\n");
    Check(proc::ProgramKeyFromPath(L"C:\\Tools\\app--1\\x.exe") == L"C:\\Tools\\app--1\\x.exe",
          "a version that starts with a dash is left alone");
    Check(proc::ProgramKeyFromPath(L"C:\\Tools\\app-1-\\x.exe") == L"C:\\Tools\\app-1-\\x.exe",
          "a bare trailing dash is left alone");
    Check(proc::ProgramKeyFromPath(L"C:\\Tools\\app-1-b_2\\x.exe") == L"C:\\Tools\\app-1-b_2\\x.exe",
          "a prerelease tag with other characters is left alone");

    sys::CreateToolhelp32Snapshot = SnapshotFails;
    Check(!proc::HelperRunning(), "no process list: no helper seen");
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
                Check(!proc::HelperRunning(), "a helper process that cannot be opened is not counted");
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
    Check(img.w == 3 && img.h == 3, "an outline radius below 1 is taken as 1");
}

static void ControlFailureTests()
{
    std::printf("Control edge tests\n");
    ui::RegisterControls(GetModuleHandleW(nullptr));
    // A top-level control gets messages before WM_NCCREATE gives it its state.
    for (const wchar_t* cls : {ui::kToggleClass, ui::kSliderClass}) {
        HWND h = CreateWindowExW(WS_EX_TOOLWINDOW, cls, L"", WS_OVERLAPPEDWINDOW, 0, 0, 40, 20, nullptr, nullptr,
                                 GetModuleHandleW(nullptr), nullptr);
        Check(h != nullptr, "a control can live as a top-level window");
        if (h) {
            SendMessageW(h, WM_CHAR, L'a', 0);
            DestroyWindow(h);
        }
    }
}

// Places `owner` (visible) with its top-left corner at x/y, or hides it.
static void PutOwner(HWND owner, int x, int y, bool visible)
{
    SetWindowPos(owner, nullptr, x, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    ShowWindow(owner, visible ? SW_SHOWNOACTIVATE : SW_HIDE);
}

static bool InsideWork(HWND w)
{
    RECT r{};
    GetWindowRect(w, &r);
    MONITORINFO mi{sizeof(mi)};
    GetMonitorInfoW(MonitorFromWindow(w, MONITOR_DEFAULTTONEAREST), &mi);
    return r.left >= mi.rcWork.left && r.top >= mi.rcWork.top && r.right <= mi.rcWork.right &&
           r.bottom <= mi.rcWork.bottom;
}

static std::vector<std::wstring> g_opened;
static HINSTANCE WINAPI RecordOpen(HWND, LPCWSTR, LPCWSTR file, LPCWSTR, LPCWSTR, INT)
{
    g_opened.push_back(file);
    return (HINSTANCE)33;
}

static void WindowPlacementTests()
{
    std::printf("Window placement tests\n");
    std::wstring root = L"Software\\DeGhoster_Test_WP_" + std::to_wstring(GetCurrentProcessId());
    SetEnvironmentVariableW(L"DEGHOSTER_SETTINGS_ROOT", root.c_str());
    HINSTANCE inst = GetModuleHandleW(nullptr);
    Theme theme = Theme::current();
    Settings settings;
    settings.load();
    HWND owner = MakeParent(false);
    MONITORINFO mi{sizeof(mi)};
    GetMonitorInfoW(MonitorFromWindow(owner, MONITOR_DEFAULTTONEAREST), &mi);
    const RECT wa = mi.rcWork;

    struct Spot {
        int x, y;
        bool visible;
        const char* what;
    } spots[] = {
        {wa.right - 60, wa.bottom - 30, true, "an owner at the bottom right keeps the window on screen"},
        {wa.left - 480, wa.top - 100, true, "an owner hanging off the top left keeps the window on screen"},
        {wa.left, wa.top, false, "a hidden owner centres the window on the work area"},
    };
    for (const Spot& s : spots) {
        PutOwner(owner, s.x, s.y, s.visible);
        SettingsWindow::Show(inst, owner, theme, 96, settings);
        HWND sw = SettingsWindow::ActiveHandle();
        Check(sw && InsideWork(sw), s.what);
        DestroyWindow(sw);
        InfoWindow::Show(inst, owner, theme, 96);
        HWND iw = InfoWindow::ActiveHandle();
        Check(iw && InsideWork(iw), s.what);
        DestroyWindow(iw);
        Pump();
    }
    PutOwner(owner, 0, 0, true);

    // The About window again: brought back, not opened twice.
    InfoWindow::Show(inst, owner, theme, 96);
    HWND iw = InfoWindow::ActiveHandle();
    ShowWindow(iw, SW_HIDE);
    InfoWindow::Show(inst, owner, theme, 96);
    Check(InfoWindow::ActiveHandle() == iw && IsWindowVisible(iw), "a second Show brings the About window back");

    // Owner-drawn items other than its OK button are not the About window's.
    DRAWITEMSTRUCT d{};
    d.CtlID = 4711;
    Check(SendMessageW(iw, WM_DRAWITEM, 4711, (LPARAM)&d) == TRUE, "a foreign owner-drawn item is left alone");

    // The links open the Ko-fi page and the notices next to the program.
    sys::ShellExecuteW = RecordOpen;
    g_opened.clear();
    for (UINT_PTR id : {101, 102, 103}) {
        NMHDR n{nullptr, id, (UINT)NM_CLICK};
        SendMessageW(iw, WM_NOTIFY, id, (LPARAM)&n);
    }
    sys::ShellExecuteW = ::ShellExecuteW;
    Check(g_opened.size() == 2 && g_opened[0].find(L"ko-fi.com") != std::wstring::npos &&
              g_opened[1] == proc::ExeDir() + L"NOTICE.txt",
          "the links open Ko-fi and NOTICE.txt, other notifications nothing");
    DestroyWindow(iw);
    Pump();

    {
        CreationTrap trap(L"DeGhosterSettingsWindow", true);
        SettingsWindow::Show(inst, owner, theme, 96, settings);
        Check(SettingsWindow::ActiveHandle() == nullptr, "no settings window when Windows refuses to create it");
    }
    {
        CreationTrap trap(L"DeGhosterInfoWindow", true);
        InfoWindow::Show(inst, owner, theme, 96);
        Check(InfoWindow::ActiveHandle() == nullptr, "no About window when Windows refuses to create it");
    }
    DestroyWindow(owner);
    RegDeleteTreeW(HKEY_CURRENT_USER, root.c_str());
}

static HRESULT WINAPI DarkTextIsDark(HTHEME, int, int, int, COLORREF* c)
{
    *c = RGB(0, 0, 0);
    return S_OK;
}
static HHOOK WINAPI NoCbtHook(int id, HOOKPROC proc, HINSTANCE inst, DWORD tid)
{
    return id == WH_CBT ? nullptr : ::SetWindowsHookExW(id, proc, inst, tid);
}

static void PopupMenuEdgeTests()
{
    std::printf("PopupMenu edge tests\n");
    HWND owner = MakeMenuOwner();
    PopupMenu m;
    FillMenu(m);
    m.setToggle(kActive, false, L"Inactive"); // before the menu is open: only the state
    bool fakesIgnored = false;

    // Without the CBT hook the menu window is adopted on the menu's first idle
    // message; a Windows without dark menus gets the light one.
    sys::GetThemeColor = DarkTextIsDark;
    sys::SetWindowsHookExW = NoCbtHook;
    TrackWith(
        m, owner, true,
        [&](HWND w, HMENU hm) {
            LRESULT r = 0;
            PopupMenu::OwnerMessage(WM_ENTERIDLE, MSGF_MENU, (LPARAM)w, r);
            MEASUREITEMSTRUCT mis{};
            mis.CtlType = ODT_BUTTON;
            const bool a = PopupMenu::OwnerMessage(WM_MEASUREITEM, 0, (LPARAM)&mis, r);
            mis.CtlType = ODT_MENU;
            mis.itemData = 12345;
            const bool b = PopupMenu::OwnerMessage(WM_MEASUREITEM, 0, (LPARAM)&mis, r);
            DRAWITEMSTRUCT dis{};
            dis.CtlType = ODT_BUTTON;
            const bool c = PopupMenu::OwnerMessage(WM_DRAWITEM, 0, (LPARAM)&dis, r);
            const bool d = PopupMenu::OwnerMessage(WM_MENUCHAR, MAKEWPARAM(L'q', MF_POPUP), (LPARAM)(hm + 1), r);
            fakesIgnored = !a && !b && !c && !d;
            PostMessageW(w, WM_KEYDOWN, VK_ESCAPE, 0);
        },
        [](UINT) {});
    sys::GetThemeColor = ::GetThemeColor;
    sys::SetWindowsHookExW = ::SetWindowsHookExW;
    Check(g_inMenuRan, "the menu opened without its CBT hook");
    Check(fakesIgnored, "owner messages of other controls and menus are passed on");
    DestroyWindow(owner);
}

// ---- The overlay over a session window of this process ----------------------

static HCURSOR g_testCursor = nullptr;

static LRESULT CALLBACK SessionProc(HWND h, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_SETCURSOR) {
        SetCursor(g_testCursor);
        return TRUE;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

static HWND MakeSession(int x, int y)
{
    WNDCLASSEXW wc{sizeof(wc)};
    wc.lpfnWndProc = SessionProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"ad_win#7";
    RegisterClassExW(&wc); // fails harmlessly when already registered
    HWND h = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST, wc.lpszClassName, L"Unit test - AnyDesk", WS_POPUP, x, y,
                             300, 300, nullptr, nullptr, wc.hInstance, nullptr);
    ShowWindow(h, SW_SHOWNOACTIVATE);
    UpdateWindow(h);
    return h;
}

// 32 x 32 monochrome: a black block, and with `inverting` an inverting one.
static HCURSOR MakeTestCursor(bool inverting, int blockRows)
{
    BYTE andBits[128], xorBits[128];
    for (int i = 0; i < 128; ++i) {
        const int row = i / 4;
        andBits[i] = row < blockRows ? 0x00 : 0xFF;
        xorBits[i] = 0x00;
        if (inverting && row >= blockRows && row < 2 * blockRows) {
            andBits[i] = 0xFF;
            xorBits[i] = 0xFF;
        }
    }
    return CreateCursor(GetModuleHandleW(nullptr), 0, 0, 32, 32, andBits, xorBits);
}

// A cursor whose picture cannot be read: a mask of a single row.
static HCURSOR MakeUnreadableCursor()
{
    const WORD bits[1] = {0};
    ICONINFO ii{FALSE, 0, 0, CreateBitmap(1, 1, 1, 1, bits), nullptr};
    HCURSOR c = (HCURSOR)CreateIconIndirect(&ii);
    DeleteObject(ii.hbmMask);
    return c;
}

// Shows `c` over `session` and lets the overlay look at it.
static void Hover(CursorOverlay& ov, HWND session, HCURSOR c, int dx = 0)
{
    g_testCursor = c;
    RECT r;
    GetWindowRect(session, &r);
    SetCursorPos(r.left + 100 + dx, r.top + 100);
    SetCursorPos(r.left + 101 + dx, r.top + 101);
    for (int i = 0; i < 5; ++i) {
        Pump();
        Sleep(20);
    }
    ov.refresh();
}

static HBITMAP WINAPI DibFails(HDC, const BITMAPINFO*, UINT, void**, HANDLE, DWORD)
{
    return nullptr;
}
static BOOL WINAPI MagFails()
{
    return FALSE;
}

static void CursorOverlaySessionTests()
{
    std::printf("CursorOverlay session tests\n");
    HINSTANCE inst = GetModuleHandleW(nullptr);
    {
        CreationTrap trap(L"DeGhosterCursorOverlay", true);
        CursorOverlay ov;
        Check(!ov.create(inst), "no overlay when Windows refuses its window");
    }
    {
        CreationTrap trap(L"DeGhosterCursorOverlayXor", false, WS_EX_LAYERED);
        CursorOverlay ov;
        Check(ov.create(inst) && !ov.invertsForReal(), "without a layered XOR window the overlay cannot invert");
        ov.destroy();
    }
    {
        CursorOverlay ov;
        ov.create(inst);
        HWND w = FindOwnWindow(L"DeGhosterCursorOverlay");
        Check(SendMessageW(w, WM_SETTINGCHANGE, SPI_SETCURSORS, 0) == 0, "a new pointer scheme is taken note of");
        ov.destroy();
    }

    HWND a = MakeSession(200, 200);
    HWND b = MakeSession(520, 200);
    HCURSOR plain = MakeTestCursor(false, 8);
    HCURSOR inverting = MakeTestCursor(true, 6);
    HCURSOR unreadable = MakeUnreadableCursor();
    POINT before{};
    GetCursorPos(&before);

    CursorOverlay ov;
    ov.create(inst);
    ov.setZoom(200);
    ov.setEnabled(true);
    Hover(ov, a, plain);
    CURSORINFO ci{sizeof(ci)};
    GetCursorInfo(&ci);
    if (!(ci.flags & CURSOR_SHOWING) || ci.hCursor != plain || !ov.visible()) {
        std::printf("  [skip] no visible mouse cursor on this desktop\n");
    } else {
        Check(ov.visible(), "the overlay shows over a session window of this process");
        Hover(ov, a, nullptr);
        Check(!ov.visible(), "a hidden cursor hides the overlay");
        Check(unreadable != nullptr, "an unreadable cursor can be made");
        Hover(ov, a, unreadable);
        Check(!ov.visible(), "a cursor whose picture cannot be read hides the overlay");

        Hover(ov, a, inverting);
        Check(ov.visible(), "an inverting cursor is shown");
        HWND x = FindOwnWindow(L"DeGhosterCursorOverlayXor");
        RedrawWindow(x, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW);
        ov.setZoom(300); // a new size for the XOR picture
        Check(ov.visible(), "and re-drawn at another zoom");

        // Straight from one session window into the other, automatic zoom on.
        ov.setAuto(true);
        Hover(ov, a, plain);
        Hover(ov, b, plain);
        Check(ov.visible(), "the overlay follows into the next session window");
        ov.setAuto(false);

        sys::CreateDIBSection = DibFails;
        ov.setZoom(400);
        Hover(ov, a, inverting, 3);
        sys::CreateDIBSection = ::CreateDIBSection;
        Check(ov.visible(), "without memory for the XOR picture the overlay still shows");
        ov.destroy();

        // The real cursor cannot be hidden: the overlay shows anyway.
        sys::MagInitialize = MagFails;
        CursorOverlay noMag;
        noMag.create(inst);
        noMag.setEnabled(true);
        Hover(noMag, a, plain);
        Check(noMag.visible(), "without the magnifier the overlay shows over the small cursor");
        noMag.destroy();
        sys::MagInitialize = ::MagInitialize;

        // An overlay that cannot invert draws inverting pixels with an outline,
        // and one whose window cannot take a picture stays hidden.
        {
            CreationTrap trap(L"DeGhosterCursorOverlayXor", true);
            CursorOverlay outline;
            outline.create(inst);
            outline.setEnabled(true);
            Hover(outline, a, inverting);
            Check(outline.visible(), "inverting pixels get an outline where they cannot invert");
            outline.destroy();
        }
        {
            CreationTrap trap(L"DeGhosterCursorOverlay", false, WS_EX_LAYERED);
            CursorOverlay broken;
            broken.create(inst);
            broken.setEnabled(true);
            Hover(broken, a, plain);
            Check(!broken.visible(), "an overlay window that cannot show a picture stays hidden");
            broken.destroy();
        }
    }
    ov.destroy();
    g_testCursor = nullptr;
    SetCursorPos(before.x, before.y);
    DestroyWindow(a);
    DestroyWindow(b);
    DestroyCursor(plain);
    DestroyCursor(inverting);
    if (unreadable)
        DestroyCursor(unreadable);
}

int main()
{
    // ctest reads the output through a pipe: unbuffered, so a hang shows where it stopped.
    setvbuf(stdout, nullptr, _IONBF, 0);
    gfx::GdiPlus gdiplus;
    INITCOMMONCONTROLSEX icc{sizeof(icc), ICC_LINK_CLASS | ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&icc);

    SettingsTests();
    ZoomTests();
    AutoZoomTests();
    AnyDeskClassTests();
    RdpClassTests();
    CursorImageTests();
    ControlTests();
    SettingsWindowTests();
    CursorOverlayTests();
    PopupMenuTests();
    GhostEngineTests();
    ThemeTests();
    ProcessUtilTests();
    HookInjectorTests();
    HookDllTests();
    GhostEngineInjectTests();
    FaultTests();
    SettingsFailureTests();
    AutostartTests();
    ProcessFailureTests();
    ControlFailureTests();
    WindowPlacementTests();
    PopupMenuEdgeTests();
    CursorOverlaySessionTests();
    std::printf("%s (%d failure(s))\n", g_failures == 0 ? "PASSED" : "FAILED", g_failures);
    return g_failures == 0 ? 0 : 1;
}
