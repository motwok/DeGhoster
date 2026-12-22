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

#include "MainWindow.h"
#include "AppInfo.h"
#include "SettingsWindow.h"
#include "Glyphs.h"
#include "Gfx.h"
#include "HoverButton.h"
#include "InfoWindow.h"
#include "Loc.h"
#include "PopupMenu.h"
#include "ProcessUtil.h"
#include "resource.h"
#include "Hook.h" // WM_DGH_CLOAKED / WM_DGH_UNCLOAKED
#include "Sys.h"

#include <commctrl.h>
#include <uxtheme.h>
#include <windowsx.h> // GET_X_LPARAM
#include <wtsapi32.h>
#include <algorithm>
#include <string>

#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "uxtheme.lib")
#pragma comment(lib, "wtsapi32.lib")

namespace {
constexpr wchar_t kClass[] = L"DeGhosterMainWindow";

constexpr UINT WM_TRAY = WM_APP + 0x40;
// Posted by the list subclass below when an eye was clicked or switched by key.
constexpr UINT WM_EYE_TOGGLE = WM_APP + 0x41;
constexpr UINT_PTR kListSubclassId = 1;
constexpr UINT_PTR kButtonSubclassId = 2; // 1 is the hover subclass
constexpr LPARAM kKeyRepeat = 1 << 30;    // WM_KEYDOWN: the key was down already
constexpr UINT_PTR kPendingTimer = 1;
// Re-adds the tray icon after the shell refused it (busy at logon).
constexpr UINT_PTR kTrayRetryTimer = 2;
constexpr UINT kTrayRetryMs = 2000;
constexpr int kTrayRetryMax = 30;
enum { IDC_LIST = 1001, IDC_POWER, IDC_INFO, IDC_EXIT, IDC_SETTINGS };
enum { IDM_SHOW = 2001, IDM_ACTIVE, IDM_INFO, IDM_QUIT, IDM_SETTINGS, IDM_WIN_BASE = 3000 };

// Cross-process "show yourself" ping from a second launch. RegisterWindowMessage
// returns the same value in every process for this string.
UINT showExistingMsg()
{
    static UINT m = RegisterWindowMessageW(L"DeGhoster_ShowExistingInstance");
    return m;
}
// Cross-process "quit" from the --quit switch. Unlike WM_COMMAND it can be let
// through UIPI, so it also reaches an instance running elevated.
UINT quitExistingMsg()
{
    static UINT m = RegisterWindowMessageW(L"DeGhoster_QuitExistingInstance");
    return m;
}

// Asks the dialog keyboard handling to leave Enter to the control.
bool AsksForEnter(UINT msg, LPARAM lp)
{
    return msg == WM_GETDLGCODE && lp && ((const MSG*)lp)->wParam == VK_RETURN;
}

void PostEyeToggle(HWND list, int item)
{
    LVITEMW it{};
    it.mask = LVIF_PARAM;
    it.iItem = item;
    if (ListView_GetItem(list, &it))
        PostMessageW(GetParent(list), WM_EYE_TOGGLE, (WPARAM)it.lParam, 0);
}

// Space presses a button by itself. Enter does so only for a dialog's default
// button, which an owner-drawn one cannot be, so it is handled here. A key held
// down presses once.
LRESULT CALLBACK ButtonProc(HWND h, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR)
{
    if (AsksForEnter(msg, lp))
        return DefSubclassProc(h, msg, wp, lp) | DLGC_WANTMESSAGE;
    if (msg == WM_KEYDOWN && wp == VK_RETURN) {
        if (!(lp & kKeyRepeat))
            PostMessageW(GetParent(h), WM_COMMAND, MAKEWPARAM(GetDlgCtrlID(h), BN_CLICKED), (LPARAM)h);
        return 0;
    }
    return DefSubclassProc(h, msg, wp, lp);
}

// The list view swallows the click that activates an inactive window: it emits no
// NM_CLICK for it, so the eye needed a second click whenever the window was not
// already in front. A subclass sees the raw button messages whatever the control
// decides to do with them, so one click is enough again.
//
// The refdata carries the cell the press started on (item + 1, or 0 for "not the
// eye"), so a press that drifts off the cell before release does not toggle.
//
// Space and Enter switch the eye of the selected row.
LRESULT CALLBACK ListProc(HWND h, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR ref)
{
    if (msg == WM_LBUTTONDOWN || msg == WM_LBUTTONUP) {
        LVHITTESTINFO ht{};
        ht.pt.x = GET_X_LPARAM(lp);
        ht.pt.y = GET_Y_LPARAM(lp);
        ListView_SubItemHitTest(h, &ht);
        const DWORD_PTR cell = (ht.iItem >= 0 && ht.iSubItem == 1) ? (DWORD_PTR)(ht.iItem + 1) : 0;

        if (msg == WM_LBUTTONDOWN) {
            SetWindowSubclass(h, ListProc, kListSubclassId, cell);
        } else {
            if (cell && cell == ref)
                PostEyeToggle(h, ht.iItem);
            SetWindowSubclass(h, ListProc, kListSubclassId, 0);
        }
    }
    if (AsksForEnter(msg, lp))
        return DefSubclassProc(h, msg, wp, lp) | DLGC_WANTMESSAGE;
    if ((msg == WM_KEYDOWN || msg == WM_CHAR) && (wp == VK_SPACE || wp == VK_RETURN)) {
        // The character of the key is dropped, or the list would search for it.
        if (msg == WM_KEYDOWN && !(lp & kKeyRepeat))
            PostEyeToggle(h, ListView_GetNextItem(h, -1, LVNI_SELECTED));
        return 0;
    }
    return DefSubclassProc(h, msg, wp, lp);
}

// FixInfo::title is stored raw (the engine keeps it current), so the placeholder
// for an untitled window is substituted here, at display time.
std::wstring RowLabel(const FixInfo& fi)
{
    const wchar_t* t = fi.title.empty() ? loc::t(IDS_UNTITLED) : fi.title.c_str();
    return std::wstring(t) + L" (" + fi.exeName + L")";
}
} // namespace

bool MainWindow::activateExisting()
{
    HWND h = FindWindowW(kClass, nullptr);
    if (!h)
        return false;
    PostMessageW(h, showExistingMsg(), 0, 0);
    return true;
}

bool MainWindow::requestShutdown(DWORD timeoutMs)
{
    const ULONGLONG deadline = GetTickCount64() + timeoutMs;

    if (HWND h = FindWindowW(kClass, nullptr)) {
        DWORD pid = 0;
        GetWindowThreadProcessId(h, &pid);
        HANDLE p = pid ? OpenProcess(SYNCHRONIZE, FALSE, pid) : nullptr;
        // The tray Exit path: uncloak the windows, wind the helpers down, quit.
        PostMessageW(h, WM_COMMAND, IDC_EXIT, 0);
        // UIPI drops WM_COMMAND from a caller below an elevated instance's
        // integrity; the registered message is allowed through. Whichever arrives
        // first closes the window, and the other then has no window left to reach.
        // WM_COMMAND stays for instances that predate the registered message.
        PostMessageW(h, quitExistingMsg(), 0, 0);
        if (p) {
            const ULONGLONG now = GetTickCount64();
            WaitForSingleObject(p, now < deadline ? (DWORD)(deadline - now) : 0);
            CloseHandle(p);
        }
    }

    // The helpers go away on their own once the host is gone, but until they do
    // they still hold a hook DLL open - which is the whole reason for waiting.
    while (GetTickCount64() < deadline && proc::HelperRunning())
        Sleep(100);

    return !FindWindowW(kClass, nullptr) && !proc::HelperRunning();
}

MainWindow::MainWindow() : engine_(settings_) {}

MainWindow::~MainWindow()
{
    if (uiFont_)
        DeleteObject(uiFont_);
    if (rowSizer_)
        ImageList_Destroy(rowSizer_);
}

bool MainWindow::create(HINSTANCE inst, bool startHidden)
{
    inst_ = inst;

    WNDCLASSEXW wc{sizeof(wc)};
    wc.lpfnWndProc = WndProc;
    wc.hInstance = inst;
    wc.hIcon = (HICON)LoadImageW(inst, MAKEINTRESOURCEW(IDI_APP), IMAGE_ICON, 0, 0, LR_DEFAULTSIZE);
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    wc.lpszClassName = kClass;
    RegisterClassExW(&wc);

    // Size for the primary-monitor DPI up front; GetDpiForWindow is unreliable
    // before the window is shown at a CW_USEDEFAULT position.
    dpi_ = GetDpiForSystem();
    RECT wr{0, 0, S(396), S(269)};
    AdjustWindowRectExForDpi(&wr, WS_OVERLAPPEDWINDOW, FALSE, 0, dpi_);
    int ww = wr.right - wr.left, wh = wr.bottom - wr.top;
    RECT wa{};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
    int wx = wa.left + ((wa.right - wa.left) - ww) / 2;
    int wy = wa.top + ((wa.bottom - wa.top) - wh) / 2;

    DWORD ex = loc::isRtl() ? WS_EX_LAYOUTRTL : 0;
    HWND h = sys::Fault(L"main-window") ? nullptr
                                        : CreateWindowExW(ex, kClass, app::Name, WS_OVERLAPPEDWINDOW, wx, wy, ww, wh,
                                                          nullptr, nullptr, inst, this);
    if (!h)
        return false;

    ChangeWindowMessageFilterEx(h, WM_DGH_CLOAKED, MSGFLT_ALLOW, nullptr);
    ChangeWindowMessageFilterEx(h, WM_DGH_UNCLOAKED, MSGFLT_ALLOW, nullptr);

    // Shell broadcasts this when Explorer (re)starts; we re-add the tray icon so it
    // doesn't vanish for good after an Explorer crash. Allow it through the filter
    // in case we ever run elevated.
    taskbarCreatedMsg_ = RegisterWindowMessageW(L"TaskbarCreated");
    if (taskbarCreatedMsg_)
        ChangeWindowMessageFilterEx(h, taskbarCreatedMsg_, MSGFLT_ALLOW, nullptr);
    // A second launch and the installer's --quit run at normal integrity; when we
    // run elevated, UIPI drops their messages unless they are allowed here.
    ChangeWindowMessageFilterEx(h, showExistingMsg(), MSGFLT_ALLOW, nullptr);
    ChangeWindowMessageFilterEx(h, quitExistingMsg(), MSGFLT_ALLOW, nullptr);

    applyFont();
    settings_.load();
    nameStates();
    addTray();
    applyTheme(); // before ShowWindow, so the first paint has real colours
    // Autostart (--taskbar) launches straight to the tray; the window is created
    // hidden and the user opens it from the tray icon when they want it.
    if (!startHidden) {
        SendMessageW(h, WM_CHANGEUISTATE, UIS_INITIALIZE, 0);
        ShowWindow(h, SW_SHOW);
        SetFocus(list_);
    }
    layout();
    UpdateWindow(h);

    engine_.setListener(this);
    engine_.start(h);
    // Backstop for cloak/uncloak requests the hook never answers: drop them so a
    // window can't stay stuck in "pending" forever.
    SetTimer(h, kPendingTimer, 1000, nullptr);
    // The remote cursor overlay: its own window and WinEvent subscription, and
    // lock/unlock notifications so the real cursor is restored on the lock screen.
    // Each AnyDesk and RDP window is a listed case with its own eye, like a ghost;
    // the overlay only enlarges the cursor over the windows that are switched on.
    overlay_.create(inst);
    overlay_.setWindowFilter([this](HWND root) {
        const FixInfo* fi = engine_.trackCursorWindow(root);
        return fi && settings_.isManaged(fi->disableKey());
    });
    applyCursorOverlay();
    WTSRegisterSessionNotification(h, NOTIFY_FOR_THIS_SESSION);
    updateStatus();
    // A hook DLL that will not load makes the x64 path a silent no-op: ghosts are
    // listed but never fixed, with nothing to tell the user why. Say so once.
    if (!engine_.hooksAvailable())
        warnHooksMissing();
    return true;
}

LRESULT CALLBACK MainWindow::WndProc(HWND h, UINT msg, WPARAM wp, LPARAM lp)
{
    MainWindow* self;
    if (msg == WM_NCCREATE) {
        self = static_cast<MainWindow*>(((CREATESTRUCTW*)lp)->lpCreateParams);
        self->hwnd_ = h;
        SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR)self);
    } else {
        self = (MainWindow*)GetWindowLongPtrW(h, GWLP_USERDATA);
    }
    return self ? self->handle(msg, wp, lp) : DefWindowProcW(h, msg, wp, lp);
}

void MainWindow::onCreate()
{
    // Created in the order Tab visits them. The groups keep the arrow keys within
    // the toolbar. The buttons draw only a glyph; their text is the name a screen
    // reader reads.
    DWORD bs = WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW;
    power_ = CreateWindowW(L"BUTTON", L"", bs | WS_GROUP, 0, 0, 0, 0, hwnd_, (HMENU)IDC_POWER, inst_, nullptr);
    gear_ =
        CreateWindowW(L"BUTTON", loc::t(IDS_MENU_SETTINGS), bs, 0, 0, 0, 0, hwnd_, (HMENU)IDC_SETTINGS, inst_, nullptr);
    info_ = CreateWindowW(L"BUTTON", loc::t(IDS_MENU_INFO), bs, 0, 0, 0, 0, hwnd_, (HMENU)IDC_INFO, inst_, nullptr);
    exit_ = CreateWindowW(L"BUTTON", loc::t(IDS_MENU_QUIT), bs, 0, 0, 0, 0, hwnd_, (HMENU)IDC_EXIT, inst_, nullptr);
    for (HWND b : {power_, gear_, info_, exit_}) {
        ui::EnableHover(b);
        SetWindowSubclass(b, ButtonProc, kButtonSubclassId, 0);
    }

    list_ = CreateWindowExW(0, WC_LISTVIEWW, L"",
                            // LVS_SHAREIMAGELISTS: rowSizer_ belongs to us and is freed in
                            // applyFont()/~MainWindow. Without it the control destroys the
                            // image list on teardown and those calls hit a freed handle.
                            WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_GROUP | LVS_REPORT | LVS_SINGLESEL |
                                LVS_NOSORTHEADER | LVS_SHAREIMAGELISTS,
                            0, 0, 0, 0, hwnd_, (HMENU)IDC_LIST, inst_, nullptr);
    ListView_SetExtendedListViewStyle(list_, LVS_EX_DOUBLEBUFFER);
    SetWindowSubclass(list_, ListProc, kListSubclassId, 0);
    focus_.set(list_);
    LVCOLUMNW col{};
    col.mask = LVCF_TEXT | LVCF_WIDTH;
    col.pszText = (LPWSTR)loc::t(IDS_COL_WINDOW);
    col.cx = S(300);
    ListView_InsertColumn(list_, 0, &col);
    col.mask |= LVCF_FMT;
    col.fmt = LVCFMT_CENTER;
    col.pszText = (LPWSTR)L"";
    col.cx = S(54);
    ListView_InsertColumn(list_, 1, &col);
}

void MainWindow::applyFont()
{
    if (uiFont_)
        DeleteObject(uiFont_);
    uiFont_ =
        CreateFontW(-MulDiv(9, dpi_, 72), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                    CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
    if (list_)
        SendMessageW(list_, WM_SETFONT, (WPARAM)uiFont_, TRUE);

    // Force a taller row so the per-window eye can be drawn as large as the
    // global power button. A 1px-wide (invisible) small-image list bumps the
    // list's row height without adding a real icon indent.
    if (list_) {
        HIMAGELIST old = rowSizer_;
        rowSizer_ = ImageList_Create(1, S(34), ILC_COLOR32, 1, 1);
        ListView_SetImageList(list_, rowSizer_, LVSIL_SMALL);
        if (old)
            ImageList_Destroy(old);
    }
}

void MainWindow::applyTheme()
{
    theme_ = Theme::current();
    ApplyDarkTitleBar(hwnd_, theme_.dark);
    if (list_) {
        SetWindowTheme(list_, theme_.dark ? L"DarkMode_Explorer" : L"Explorer", nullptr);
        ListView_SetBkColor(list_, theme_.listBg);
        ListView_SetTextBkColor(list_, theme_.listBg);
        ListView_SetTextColor(list_, theme_.fore);
    }
    InvalidateRect(hwnd_, nullptr, TRUE);
}

void MainWindow::layout()
{
    RECT rc;
    GetClientRect(hwnd_, &rc);
    int band = S(44), btn = S(34), pad = S(5), gap = S(2);
    MoveWindow(power_, pad, (band - btn) / 2, btn, btn, TRUE);
    MoveWindow(exit_, rc.right - pad - btn, (band - btn) / 2, btn, btn, TRUE);
    MoveWindow(info_, rc.right - pad - 2 * btn - gap, (band - btn) / 2, btn, btn, TRUE);
    MoveWindow(gear_, rc.right - pad - 3 * btn - 2 * gap, (band - btn) / 2, btn, btn, TRUE);
    MoveWindow(list_, 0, band, rc.right, rc.bottom - band, TRUE);
    sizeListColumns();
}

void MainWindow::sizeListColumns()
{
    // Base the widths on the list's own client rect, which already excludes the
    // vertical scrollbar. Using the window width instead made the columns overflow
    // (and add a horizontal scrollbar clipping the eye) once rows scrolled.
    RECT lc;
    GetClientRect(list_, &lc);
    int eye = S(54);
    int wcol = (lc.right - lc.left) - eye - S(2);
    if (wcol < S(120))
        wcol = S(120);
    ListView_SetColumnWidth(list_, 0, wcol);
    ListView_SetColumnWidth(list_, 1, eye);
}

// tracked() is an unordered_map, so iteration order is unstable and rows would
// visibly reshuffle. Sort by label (then hwnd) for a stable, predictable order,
// the same in the list and in the tray menu.
std::vector<std::pair<std::wstring, HWND>> MainWindow::sortedRows() const
{
    std::vector<std::pair<std::wstring, HWND>> rows;
    rows.reserve(engine_.tracked().size());
    for (auto& kv : engine_.tracked())
        rows.push_back({RowLabel(kv.second), kv.first});
    std::sort(rows.begin(), rows.end(), [](const auto& a, const auto& b) {
        int c = CompareStringOrdinal(a.first.c_str(), -1, b.first.c_str(), -1, TRUE);
        return c ? c == CSTR_LESS_THAN : a.second < b.second;
    });
    return rows;
}

void MainWindow::rebuildList()
{
    // Remember the selected ghost so a rebuild (fired on every add/remove) doesn't
    // drop the user's selection. If that one is gone, the row that took its place is
    // selected: without a selected row the keyboard would have nothing to act on.
    HWND selected = nullptr;
    int sel = ListView_GetNextItem(list_, -1, LVNI_SELECTED);
    if (sel >= 0) {
        LVITEMW s{};
        s.mask = LVIF_PARAM;
        s.iItem = sel;
        if (ListView_GetItem(list_, &s))
            selected = (HWND)s.lParam;
    }

    const auto rows = sortedRows();
    ListView_DeleteAllItems(list_);
    for (auto& r : rows) {
        LVITEMW it{};
        it.mask = LVIF_PARAM | LVIF_TEXT;
        it.iItem = ListView_GetItemCount(list_);
        it.lParam = (LPARAM)r.second;
        it.pszText = (LPWSTR)r.first.c_str();
        int idx = ListView_InsertItem(list_, &it);
        if (r.second == selected)
            sel = idx;
    }
    sel = std::clamp(sel, 0, std::max(0, (int)rows.size() - 1));
    ListView_SetItemState(list_, sel, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
    ListView_EnsureVisible(list_, sel, FALSE);
    nameStates();
    sizeListColumns(); // a new vertical scrollbar may have narrowed the client area
}

// The power button and the eyes show their state only as a picture. The button's
// text and the text of the eye column are never drawn, but screen readers read them.
void MainWindow::nameStates()
{
    auto name = [](bool on) { return (LPWSTR)loc::t(on ? IDS_MENU_ACTIVE : IDS_MENU_INACTIVE); };
    // Only when it changes: every new text is spoken while the button has the focus.
    wchar_t old[64] = L"";
    GetWindowTextW(power_, old, ARRAYSIZE(old));
    if (lstrcmpW(old, name(settings_.globalEnabled())) != 0)
        SetWindowTextW(power_, name(settings_.globalEnabled()));
    for (int i = 0; i < ListView_GetItemCount(list_); ++i) {
        LVITEMW it{};
        it.mask = LVIF_PARAM;
        it.iItem = i;
        ListView_GetItem(list_, &it);
        auto t = engine_.tracked().find((HWND)it.lParam);
        const bool on = t == engine_.tracked().end() || settings_.isManaged(t->second.disableKey());
        ListView_SetItemText(list_, i, 1, name(on));
    }
}

void MainWindow::updateStatus()
{
    int n = engine_.ghostCount();
    wchar_t t[128];
    wsprintfW(t, L"%s \u2014 %d %s", app::Name, n, loc::t(n == 1 ? IDS_GHOST_SINGULAR : IDS_GHOST_PLURAL));
    SetWindowTextW(hwnd_, t);
    // With no hook DLL the count is beside the point, so the tooltip carries the
    // reason nothing is being fixed instead. Every translation fits szTip.
    lstrcpynW(nid_.szTip, engine_.hooksAvailable() ? t : loc::t(IDS_HOOK_MISSING), ARRAYSIZE(nid_.szTip));
    nid_.uFlags = NIF_TIP;
    Shell_NotifyIconW(NIM_MODIFY, &nid_);
}

void MainWindow::onTrackedChanged()
{
    rebuildList();
    updateStatus();
}

void MainWindow::drawButton(const DRAWITEMSTRUCT* d)
{
    SetLayout(d->hDC, 0); // keep glyphs upright even under WS_EX_LAYOUTRTL
    RECT rc = d->rcItem;
    int w = rc.right - rc.left, hh = rc.bottom - rc.top;
    bool hot = ui::IsHot(d->hwndItem);
    bool pressed = (d->itemState & ODS_SELECTED) != 0;
    HBRUSH bg = CreateSolidBrush(theme_.back);
    FillRect(d->hDC, &rc, bg);
    DeleteObject(bg);
    int gl = (int)(std::min(w, hh) * 0.55);

    if (d->CtlID == IDC_POWER) {
        int dia = std::min(w, hh) - S(6);
        RECT c{rc.left + (w - dia) / 2, rc.top + (hh - dia) / 2, rc.left + (w - dia) / 2 + dia,
               rc.top + (hh - dia) / 2 + dia};
        bool on = settings_.globalEnabled();
        gfx::FillCircle(d->hDC, c, 255, on ? theme_.accentOn : theme_.accentOff);
        if (pressed || hot)
            gfx::FillCircle(d->hDC, c, theme_.dark ? (pressed ? 150 : 100) : (pressed ? 90 : 60), RGB(255, 255, 255));
        gfx::DrawGlyph(d->hDC, rc, glyph::Power, on ? RGB(255, 255, 255) : RGB(0, 0, 0), gl);
    } else if (d->CtlID == IDC_INFO) {
        gfx::DrawGlyph(d->hDC, rc, glyph::Info, hot ? theme_.infoHot : theme_.info, gl);
    } else if (d->CtlID == IDC_EXIT) {
        gfx::DrawGlyph(d->hDC, rc, glyph::Exit, hot ? theme_.exitHot : theme_.exit, gl);
    } else if (d->CtlID == IDC_SETTINGS) {
        gfx::DrawGlyph(d->hDC, rc, glyph::Settings, hot ? theme_.settingsHot : theme_.settings, gl);
    }

    if ((d->itemState & ODS_FOCUS) && !(d->itemState & ODS_NOFOCUSRECT)) {
        HBRUSH fr = CreateSolidBrush(theme_.fore);
        for (int i = 0; i < S(2); ++i) {
            FrameRect(d->hDC, &rc, fr);
            InflateRect(&rc, -1, -1);
        }
        DeleteObject(fr);
    }
}

LRESULT MainWindow::listCustomDraw(NMLVCUSTOMDRAW* cd)
{
    switch (cd->nmcd.dwDrawStage) {
    case CDDS_PREPAINT:
        return CDRF_NOTIFYITEMDRAW;
    case CDDS_ITEMPREPAINT: {
        bool alt = (cd->nmcd.dwItemSpec % 2) != 0;
        cd->clrTextBk = alt ? theme_.rowAlt : theme_.listBg;
        cd->clrText = rowColor((HWND)cd->nmcd.lItemlParam);
        return CDRF_NOTIFYSUBITEMDRAW;
    }
    default: { // CDDS_ITEMPREPAINT | CDDS_SUBITEM, the only other stage asked for
        if (cd->iSubItem == 1) {
            HWND ghost = (HWND)cd->nmcd.lItemlParam;
            RECT rc;
            ListView_GetSubItemRect(list_, (int)cd->nmcd.dwItemSpec, 1, LVIR_BOUNDS, &rc);
            HBRUSH bg = CreateSolidBrush((cd->nmcd.dwItemSpec % 2) ? theme_.rowAlt : theme_.listBg);
            FillRect(cd->nmcd.hdc, &rc, bg);
            DeleteObject(bg);
            auto it = engine_.tracked().find(ghost);
            bool managed = it == engine_.tracked().end() || settings_.isManaged(it->second.disableKey());
            DWORD oldLayout = GetLayout(cd->nmcd.hdc);
            // SetLayout(0) keeps the glyph upright, but it also switches the DC to
            // physical coordinates while rc came back in the mirrored logical ones.
            // Unmirrored, the eye lands on top of the title column under RTL.
            RECT dr = rc;
            if (oldLayout & LAYOUT_RTL) {
                RECT lc;
                GetClientRect(list_, &lc);
                dr.left = lc.right - rc.right;
                dr.right = lc.right - rc.left;
            }
            SetLayout(cd->nmcd.hdc, 0);
            int w = dr.right - dr.left, hh = dr.bottom - dr.top;
            int side = std::min(w, hh);
            int dia = side - S(6);
            RECT c{dr.left + (w - dia) / 2, dr.top + (hh - dia) / 2, dr.left + (w - dia) / 2 + dia,
                   dr.top + (hh - dia) / 2 + dia};
            gfx::FillCircle(cd->nmcd.hdc, c, 255, managed ? theme_.accentOn : theme_.accentOff);
            gfx::DrawGlyph(cd->nmcd.hdc, dr, managed ? glyph::Eye : glyph::EyeOff,
                           managed ? RGB(255, 255, 255) : RGB(0, 0, 0), (int)(side * 0.55));
            SetLayout(cd->nmcd.hdc, oldLayout);
            return CDRF_SKIPDEFAULT;
        }
        bool alt = (cd->nmcd.dwItemSpec % 2) != 0;
        cd->clrTextBk = alt ? theme_.rowAlt : theme_.listBg;
        cd->clrText = rowColor((HWND)cd->nmcd.lItemlParam);
        return CDRF_NEWFONT;
    }
    }
}

// A ghost its app has hidden (minimized) stays listed, greyed out.
COLORREF MainWindow::rowColor(HWND h) const
{
    auto it = engine_.tracked().find(h);
    return it != engine_.tracked().end() && it->second.hidden ? theme_.foreDim : theme_.fore;
}

void MainWindow::setGlobalEnabled(bool on)
{
    settings_.setGlobalEnabled(on);
    nameStates();
    InvalidateRect(power_, nullptr, TRUE);
    engine_.refreshAll();
    applyCursorOverlay();
    SettingsWindow::Sync();
}

void MainWindow::applyCursorOverlay()
{
    overlay_.setZoom(settings_.cursorOverlayZoom());
    overlay_.setAuto(settings_.cursorOverlayAuto());
    overlay_.setEnabled(settings_.globalEnabled());
}

void MainWindow::showSettings()
{
    SettingsWindow::Show(inst_, hwnd_, theme_, dpi_, settings_);
}

void MainWindow::toggleWindow(HWND ghost)
{
    auto it = engine_.tracked().find(ghost);
    if (it == engine_.tracked().end())
        return;
    std::wstring key = it->second.disableKey();
    settings_.setManaged(key, !settings_.isManaged(key));
    nameStates();
    // Makes the reader speak the new state of the row the user is on.
    LVITEMW sel{};
    sel.mask = LVIF_PARAM;
    sel.iItem = ListView_GetNextItem(list_, -1, LVNI_SELECTED);
    if (ListView_GetItem(list_, &sel) && (HWND)sel.lParam == ghost)
        NotifyWinEvent(EVENT_OBJECT_NAMECHANGE, list_, OBJID_CLIENT, sel.iItem + 1);
    engine_.refreshAll();
    overlay_.refresh(); // a session window switched under the cursor
    InvalidateRect(list_, nullptr, FALSE);
}

void MainWindow::showWindow()
{
    // Opened with the mouse, it shows no focus frames until a key is used.
    if (!IsWindowVisible(hwnd_))
        SendMessageW(hwnd_, WM_CHANGEUISTATE, UIS_INITIALIZE, 0);
    ShowWindow(hwnd_, SW_SHOW);
    if (IsIconic(hwnd_))
        ShowWindow(hwnd_, SW_RESTORE);
    SetForegroundWindow(hwnd_);
    // Hidden, it can already be the active window (it owns the tray menu). Then
    // showing it moves no focus.
    if (GetFocus() == hwnd_)
        SendMessageW(hwnd_, WM_SETFOCUS, 0, 0);
}

bool MainWindow::dialogMessage(MSG* m)
{
    return IsWindowVisible(hwnd_) && IsDialogMessageW(hwnd_, m);
}

void MainWindow::addTray()
{
    nid_.cbSize = sizeof(nid_);
    nid_.hWnd = hwnd_;
    nid_.uID = 1;
    nid_.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    nid_.uCallbackMessage = WM_TRAY;
    if (nid_.hIcon)
        DestroyIcon(nid_.hIcon); // re-add (TaskbarCreated) would else leak the old one
    nid_.hIcon = (HICON)LoadImageW(inst_, MAKEINTRESOURCEW(IDI_APP), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON),
                                   GetSystemMetrics(SM_CYSMICON), 0);
    lstrcpynW(nid_.szTip, app::Name, ARRAYSIZE(nid_.szTip));
    KillTimer(hwnd_, kTrayRetryTimer);
    if (!sys::Fault(L"tray") && Shell_NotifyIconW(NIM_ADD, &nid_))
        return;
    // The shell can still be busy at logon and time the request out. No
    // TaskbarCreated follows then, so without a retry the app would run with
    // neither a window nor a tray icon for the whole session.
    trayRetries_ = 0;
    SetTimer(hwnd_, kTrayRetryTimer, kTrayRetryMs, nullptr);
}

void MainWindow::retryTray()
{
    // The add may have gone through despite the timeout, so probe with
    // NIM_MODIFY first, as the Shell_NotifyIcon documentation advises.
    nid_.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    if (!sys::Fault(L"tray") && (Shell_NotifyIconW(NIM_MODIFY, &nid_) || Shell_NotifyIconW(NIM_ADD, &nid_))) {
        KillTimer(hwnd_, kTrayRetryTimer);
        updateStatus();
    } else if (++trayRetries_ >= kTrayRetryMax) {
        KillTimer(hwnd_, kTrayRetryTimer); // a later Explorer start sends TaskbarCreated
    }
}

void MainWindow::warnHooksMissing()
{
    // The brand name is not localized, so the balloon title needs no string of its own.
    nid_.uFlags = NIF_INFO;
    nid_.dwInfoFlags = NIIF_WARNING;
    lstrcpynW(nid_.szInfoTitle, app::Name, ARRAYSIZE(nid_.szInfoTitle));
    lstrcpynW(nid_.szInfo, loc::t(IDS_HOOK_MISSING), ARRAYSIZE(nid_.szInfo));
    Shell_NotifyIconW(NIM_MODIFY, &nid_);
    nid_.dwInfoFlags = 0;
}

// At the mouse for a click on the icon. The shell reports a key on the icon as the
// same message, but then the mouse is somewhere else: open at the icon.
POINT MainWindow::trayMenuPoint() const
{
    POINT pt;
    GetCursorPos(&pt);
    NOTIFYICONIDENTIFIER id{sizeof(id)};
    id.hWnd = hwnd_;
    id.uID = nid_.uID;
    RECT icon{};
    if (SUCCEEDED(Shell_NotifyIconGetRect(&id, &icon)) && !IsRectEmpty(&icon) && !PtInRect(&icon, pt))
        pt = {(icon.left + icon.right) / 2, icon.top};
    return pt;
}

void MainWindow::showTrayMenu()
{
    const POINT pt = trayMenuPoint();
    PopupMenu m;
    m.addCommand(IDM_SHOW, loc::t(IDS_MENU_STATUS), true);
    bool on = settings_.globalEnabled();
    m.addToggle(IDM_ACTIVE, loc::t(on ? IDS_MENU_ACTIVE : IDS_MENU_INACTIVE), on, false,
                loc::t(on ? IDS_MENU_INACTIVE : IDS_MENU_ACTIVE));
    m.addSeparator();

    menuWindows_.clear();
    if (engine_.tracked().empty()) {
        m.addNote(loc::t(IDS_MENU_NOWINDOWS));
    } else {
        for (auto& r : sortedRows()) {
            UINT id = IDM_WIN_BASE + (UINT)menuWindows_.size();
            menuWindows_.push_back(r.second);
            bool managed = settings_.isManaged(engine_.tracked().at(r.second).disableKey());
            m.addToggle(id, r.first, managed, true);
        }
    }
    m.addSeparator();
    m.addCommand(IDM_SETTINGS, loc::t(IDS_MENU_SETTINGS));
    m.addSeparator();
    m.addCommand(IDM_INFO, loc::t(IDS_MENU_INFO));
    m.addCommand(IDM_QUIT, loc::t(IDS_MENU_QUIT));

    // Toggles run while the menu stays open. The windows of one program share
    // their switch, so every window entry is re-read after each flip.
    UINT cmd = m.track(hwnd_, theme_.dark, pt, [&](UINT id) {
        if (id == IDM_ACTIVE)
            setGlobalEnabled(!settings_.globalEnabled());
        else if (id >= IDM_WIN_BASE && id - IDM_WIN_BASE < menuWindows_.size())
            toggleWindow(menuWindows_[id - IDM_WIN_BASE]);
        const bool active = settings_.globalEnabled();
        m.setToggle(IDM_ACTIVE, active, loc::t(active ? IDS_MENU_ACTIVE : IDS_MENU_INACTIVE));
        for (size_t i = 0; i < menuWindows_.size(); ++i) {
            auto it = engine_.tracked().find(menuWindows_[i]);
            if (it != engine_.tracked().end())
                m.setToggle(IDM_WIN_BASE + (UINT)i, settings_.isManaged(it->second.disableKey()));
        }
    });

    if (cmd == IDM_SHOW)
        showWindow();
    else if (cmd == IDM_INFO)
        InfoWindow::Show(inst_, hwnd_, theme_, dpi_);
    else if (cmd == IDM_SETTINGS)
        showSettings();
    else if (cmd == IDM_QUIT) {
        DestroyWindow(hwnd_);
    }
}

LRESULT MainWindow::handle(UINT msg, WPARAM wp, LPARAM lp)
{
    LRESULT menuResult = 0;
    if (PopupMenu::OwnerMessage(msg, wp, lp, menuResult))
        return menuResult;
    if (focus_.handle(hwnd_, msg, wp))
        return 0;

    switch (msg) {
    case WM_CREATE:
        onCreate();
        return 0;
    case WM_SIZE:
        layout();
        return 0;

    case WM_ERASEBKGND: {
        RECT rc;
        GetClientRect(hwnd_, &rc);
        HBRUSH b = CreateSolidBrush(theme_.back);
        FillRect((HDC)wp, &rc, b);
        DeleteObject(b);
        return 1;
    }

    case WM_DPICHANGED: {
        dpi_ = HIWORD(wp);
        applyFont();
        RECT* p = (RECT*)lp;
        SetWindowPos(hwnd_, nullptr, p->left, p->top, p->right - p->left, p->bottom - p->top, SWP_NOZORDER);
        layout();
        return 0;
    }

    case WM_EYE_TOGGLE:
        toggleWindow((HWND)wp);
        return 0;

    case WM_DRAWITEM:
        drawButton((DRAWITEMSTRUCT*)lp);
        return TRUE;

    case WM_NOTIFY: {
        auto* n = (NMHDR*)lp;
        if (n->idFrom == IDC_LIST && n->code == NM_CUSTOMDRAW)
            return listCustomDraw((NMLVCUSTOMDRAW*)lp);
        return 0;
    }

    case WM_COMMAND:
        switch (LOWORD(wp)) {
        case IDC_POWER:
            setGlobalEnabled(!settings_.globalEnabled());
            return 0;
        case IDC_INFO:
            InfoWindow::Show(inst_, hwnd_, theme_, dpi_);
            return 0;
        case IDC_SETTINGS:
            showSettings();
            return 0;
        case IDC_EXIT:
            DestroyWindow(hwnd_);
            return 0;
        case IDCANCEL: // Esc, via IsDialogMessage
            SendMessageW(hwnd_, WM_CLOSE, 0, 0);
            return 0;
        }
        return 0;

    case WM_TRAY:
        // Left click / double click restores the window; right click opens the menu.
        // (Opening the menu on left-up made the double-click restore unreachable,
        // because the first up already put up the modal menu.)
        if (LOWORD(lp) == WM_LBUTTONUP || LOWORD(lp) == WM_LBUTTONDBLCLK)
            showWindow();
        else if (LOWORD(lp) == WM_RBUTTONUP)
            showTrayMenu();
        return 0;

    case SettingsWindow::WM_SETTINGS_CHANGED:
        applyCursorOverlay();
        return 0;

    case WM_WTSSESSION_CHANGE:
        // The lock screen runs on the secure desktop where no cursor event reaches
        // us, so restore the real cursor explicitly instead of relying on timing.
        if (wp == WTS_SESSION_LOCK)
            overlay_.setSessionLocked(true);
        else if (wp == WTS_SESSION_UNLOCK)
            overlay_.setSessionLocked(false);
        return 0;

    case WM_DGH_CLOAKED:
        engine_.onCloaked((HWND)wp);
        updateStatus();
        return 0;
    case WM_DGH_UNCLOAKED:
        engine_.onUncloaked((HWND)wp);
        updateStatus();
        return 0;

    case WM_TIMER:
        if (wp == kPendingTimer)
            engine_.tick();
        else if (wp == kTrayRetryTimer)
            retryTray();
        return 0;

    case WM_SETTINGCHANGE:
        // Only a colour-scheme change needs a re-theme; re-applying on every
        // settings broadcast is wasted work (and flickers the caption).
        if (lp && lstrcmpiW((LPCWSTR)lp, L"ImmersiveColorSet") == 0) {
            applyTheme();
            InvalidateRect(power_, nullptr, TRUE);
        }
        return 0;

    case WM_QUERYENDSESSION:
        return TRUE;

    case WM_ENDSESSION:
        // Logoff/shutdown/Restart-Manager. Uncloak on a short budget (the session
        // is ending on a clock), then actually exit: stopping the engine without
        // exiting left the process alive with a live timer that could re-inject,
        // and the Restart Manager expects the app to close itself. stop() is
        // idempotent, so WM_DESTROY repeating the teardown is harmless.
        if (wp) {
            overlay_.destroy();
            engine_.stop(700);
            DestroyWindow(hwnd_);
        }
        return 0;

    case WM_CLOSE: // closing the window only hides it; the app lives on in the tray
        ShowWindow(hwnd_, SW_HIDE);
        focus_.set(list_); // opened again, it starts at the list
        return 0;

    case WM_DESTROY:
        KillTimer(hwnd_, kPendingTimer);
        KillTimer(hwnd_, kTrayRetryTimer);
        WTSUnRegisterSessionNotification(hwnd_);
        overlay_.destroy(); // hides the overlay and gives the real cursor back
        engine_.stop();
        Shell_NotifyIconW(NIM_DELETE, &nid_);
        if (nid_.hIcon) {
            DestroyIcon(nid_.hIcon);
            nid_.hIcon = nullptr;
        }
        PostQuitMessage(0);
        return 0;
    }
    if (msg == taskbarCreatedMsg_ && taskbarCreatedMsg_) {
        addTray(); // Explorer restarted: re-create our tray icon
        updateStatus();
        return 0;
    }
    if (msg == showExistingMsg()) { // a second launch asked us to surface
        showWindow();
        return 0;
    }
    if (msg == quitExistingMsg() && msg) { // --quit: the tray Exit path
        DestroyWindow(hwnd_);
        return 0;
    }
    return DefWindowProcW(hwnd_, msg, wp, lp);
}
