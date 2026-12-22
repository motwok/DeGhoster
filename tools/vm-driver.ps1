# Copyright (c) Emmo Emminghaus. SPDX-License-Identifier: AGPL-3.0-or-later
# Not run in CI. Do not run directly - use tools\coverage-vm.ps1, in the test VM.
#
# First all tests, the interactive ones included (the VM has a desktop with a real
# cursor). Then what the tests leave out: owner-draw states that
# need a real pointer (hover and press are read from the mouse, not from a
# message), the tray menu picked with the mouse, the tray icon by keyboard, a real display-scaling change and
# the hard kill. Nobody has to sit in front of it any more - every step is driven
# here with the real cursor and real system calls. It moves the mouse, changes the
# display scaling and kills processes, so it belongs in a throwaway VM, not on a
# desktop someone works on (coverage-vm.ps1 refuses to run elsewhere).

param(
    # The finished programs of the coverage build (build\coverage).
    [Parameter(Mandatory)][string]$Bin,
    [switch]$DpiOnly
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Continue'
$build = $Bin

Add-Type @"
using System;using System.Runtime.InteropServices;using System.Threading;
public static class MD {
  [DllImport("dwmapi.dll")] public static extern int DwmGetWindowAttribute(IntPtr h,int a,out int v,int s);
  [DllImport("user32.dll",EntryPoint="FindWindowW",CharSet=CharSet.Unicode)] public static extern IntPtr FindWindow(string c,string n);
  [DllImport("user32.dll",EntryPoint="FindWindowExW",CharSet=CharSet.Unicode)] public static extern IntPtr FindWindowEx(IntPtr p,IntPtr a,string c,string n);
  [DllImport("user32.dll")] public static extern bool IsWindow(IntPtr h);
  [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr h);
  [DllImport("user32.dll")] public static extern IntPtr GetDlgItem(IntPtr h,int id);
  [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr h,out uint pid);
  [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr h,uint m,IntPtr w,IntPtr l);
  [DllImport("user32.dll")] public static extern IntPtr SendMessage(IntPtr h,uint m,IntPtr w,IntPtr l);
  [DllImport("user32.dll",CharSet=CharSet.Unicode)] public static extern uint RegisterWindowMessage(string s);
  [DllImport("user32.dll")] public static extern int GetMenuItemCount(IntPtr m);
  [DllImport("user32.dll")] public static extern uint GetMenuItemID(IntPtr m,int i);
  [DllImport("user32.dll")] public static extern uint GetDpiForWindow(IntPtr h);
  [DllImport("user32.dll")] public static extern bool SetCursorPos(int x,int y);
  [DllImport("user32.dll")] public static extern void mouse_event(uint f,int x,int y,uint d,IntPtr e);
  [DllImport("user32.dll")] public static extern IntPtr SetThreadDpiAwarenessContext(IntPtr c);
  [DllImport("user32.dll")] public static extern bool ShowWindow(IntPtr h,int c);
  [DllImport("user32.dll")] public static extern bool IsIconic(IntPtr h);
  [DllImport("user32.dll")] public static extern bool SetWindowPos(IntPtr h,IntPtr a,int x,int y,int cx,int cy,uint f);
  [DllImport("user32.dll")] static extern bool GetWindowRect(IntPtr h,out RECT r);
  [DllImport("user32.dll")] static extern bool GetMenuItemRect(IntPtr h,IntPtr m,uint i,out RECT r);
  [DllImport("user32.dll")] static extern bool SystemParametersInfo(uint a,uint p,ref int v,uint f);
  [DllImport("user32.dll",EntryPoint="SystemParametersInfoW")] static extern bool SystemParametersInfoSet(uint a,int p,IntPtr v,uint f);
  [DllImport("shell32.dll")] static extern int Shell_NotifyIconGetRect(ref NOTIFYICONIDENTIFIER id,out RECT r);
  [StructLayout(LayoutKind.Sequential)] public struct RECT { public int left,top,right,bottom; }
  [StructLayout(LayoutKind.Sequential)] struct NOTIFYICONIDENTIFIER { public uint cbSize; public IntPtr hWnd; public uint uID; public Guid guidItem; }

  // Every coordinate here is physical: the driver runs per-monitor aware, as the
  // app does, so a scaled display does not shift where the clicks land.
  public static void Aware() { SetThreadDpiAwarenessContext(new IntPtr(-4)); }

  public static RECT Rect(IntPtr h) { Aware(); RECT r; GetWindowRect(h, out r); return r; }
  public static bool TrayIcon(IntPtr hwnd, uint uid, out RECT r) {
    Aware();
    var id = new NOTIFYICONIDENTIFIER { cbSize = (uint)Marshal.SizeOf(typeof(NOTIFYICONIDENTIFIER)), hWnd = hwnd, uID = uid };
    return Shell_NotifyIconGetRect(ref id, out r) == 0 && r.right > r.left;
  }
  public static bool MenuItem(IntPtr menuWnd, IntPtr hmenu, int index, out RECT r) {
    Aware(); return GetMenuItemRect(menuWnd, hmenu, (uint)index, out r);
  }
  public static void MoveTo(int x, int y) { Aware(); SetCursorPos(x, y); }
  public static void Down(bool right) { mouse_event(right ? 0x0008u : 0x0002u, 0, 0, 0, IntPtr.Zero); }
  [DllImport("user32.dll")] static extern void keybd_event(byte k,byte s,uint f,IntPtr e);
  public static void Keys(params byte[] ks) {                       // pressed together
    foreach (var k in ks) keybd_event(k, 0, 0, IntPtr.Zero);
    Array.Reverse(ks);
    foreach (var k in ks) keybd_event(k, 0, 2, IntPtr.Zero);
  }
  public static void Up(bool right)   { mouse_event(right ? 0x0010u : 0x0004u, 0, 0, 0, IntPtr.Zero); }

  // SPI_GETLOGICALDPIOVERRIDE / SPI_SETLOGICALDPIOVERRIDE: the scaling of the
  // primary display as steps relative to the recommended one - what Settings ->
  // Display -> Scale writes. Undocumented, but it is the genuine change, with
  // WM_DPICHANGED sent to every per-monitor aware window.
  public static int GetScaleStep() { int v = 0; SystemParametersInfo(0x009E, 0, ref v, 0); return v; }
  public static bool SetScaleStep(int step) { return SystemParametersInfoSet(0x009F, step, IntPtr.Zero, 1); }
}
"@

$script:failures = 0
function Report([string]$what, [bool]$ok) {
    $mark = if ($ok) { 'OK  ' } else { 'FAIL' }
    if (-not $ok) { $script:failures++ }
    Write-Host ("  [$mark] $what") -ForegroundColor $(if ($ok) { 'Green' } else { 'Red' })
}

if (-not $DpiOnly) {
    foreach ($t in 'deghoster_unit_tests.exe', 'deghoster_integration_tests.exe') {
        Write-Host "==> $t" -ForegroundColor Cyan
        & (Join-Path $build $t)
        Report $t ($LASTEXITCODE -eq 0)
    }
}
function Section([string]$t) { Write-Host ""; Write-Host "== $t ==" -ForegroundColor Cyan }

function Cloaked([IntPtr]$h) {
    if (-not [MD]::IsWindow($h)) { return -1 }
    $v = 0
    if ([MD]::DwmGetWindowAttribute($h, 14, [ref]$v, 4) -ne 0) { return -2 }
    return ($v -band 1)
}
function Helpers() { @(Get-Process DeGhoster.Helper32, DeGhoster.Helper64 -ErrorAction SilentlyContinue).Count }
function WaitFor([scriptblock]$cond, [int]$seconds = 6) {
    $deadline = (Get-Date).AddSeconds($seconds)
    while ((Get-Date) -lt $deadline) { if (& $cond) { return $true }; Start-Sleep -Milliseconds 150 }
    return [bool](& $cond)
}
function Center($r) { @([int](($r.left + $r.right) / 2), [int](($r.top + $r.bottom) / 2)) }
function Hover($r, [int]$ms = 450) { $c = Center $r; [MD]::MoveTo($c[0], $c[1]); Start-Sleep -Milliseconds $ms }
function Away() { [MD]::MoveTo(5, 5); Start-Sleep -Milliseconds 450 }
function Click($r, [int]$holdMs = 60, [switch]$Right) {
    Hover $r 250
    [MD]::Down([bool]$Right); Start-Sleep -Milliseconds $holdMs; [MD]::Up([bool]$Right)
    Start-Sleep -Milliseconds 300
}
function OwnWindow([string]$cls) {
    $h = [IntPtr]::Zero
    while (($h = [MD]::FindWindowEx([IntPtr]::Zero, $h, $cls, [NullString]::Value)) -ne [IntPtr]::Zero) {
        $p = 0; [void][MD]::GetWindowThreadProcessId($h, [ref]$p)
        if ($p -eq $dg.Id -and [MD]::IsWindowVisible($h)) { return $h }
    }
    return [IntPtr]::Zero
}

# coverage-vm.ps1 points everything at a throwaway settings root; never touch
# the user's own HKCU\Software\DeGhoster from here.
$settingsRoot = $env:DEGHOSTER_SETTINGS_ROOT
if (-not $settingsRoot) { throw "DEGHOSTER_SETTINGS_ROOT is not set - run tools\coverage-vm.ps1, not this script." }
reg add "HKCU\$settingsRoot" /v GlobalEnabled /t REG_DWORD /d 1 /f | Out-Null

$t64 = "DGHMAN64-$PID"
$t32 = "DGHMAN32-$PID"
$g64 = Start-Process (Join-Path $build 'GhostSim64.exe') "--title $t64 --timeout 1200" -PassThru
$g32 = Start-Process (Join-Path $build 'GhostSim32.exe') "--title $t32 --timeout 1200" -PassThru
Start-Sleep -Milliseconds 800
$h64 = [MD]::FindWindow("Chrome_WidgetWin_1", $t64)
$h32 = [MD]::FindWindow("Chrome_WidgetWin_1", $t32)

$dg = Start-Process (Join-Path $build 'DeGhoster.exe') -PassThru
[void](WaitFor { [MD]::FindWindow('DeGhosterMainWindow', [NullString]::Value) -ne [IntPtr]::Zero } 15)
$main = [MD]::FindWindow('DeGhosterMainWindow', [NullString]::Value)
[void](WaitFor { (Cloaked $h64) -eq 1 -and (Cloaked $h32) -eq 1 } 15)

Section 'Start'
Report "status window exists" ($main -ne [IntPtr]::Zero)
Report "64-bit ghost neutralized" ((Cloaked $h64) -eq 1)
Report "32-bit ghost neutralized" ((Cloaked $h32) -eq 1)
Report "one injector helper per target" ((Helpers) -ge 2)

# Windows 11 parks a new tray icon in the overflow flyout. Promote it, as a user
# would by dragging it to the taskbar, so it can be clicked where it is.
function PromoteTrayIcon() {
    $exe = (Join-Path $build 'DeGhoster.exe')
    $key = 'HKCU:\Control Panel\NotifyIconSettings'
    [void](WaitFor {
        @(Get-ChildItem $key -ErrorAction SilentlyContinue | Where-Object {
            (Get-ItemProperty $_.PSPath -ErrorAction SilentlyContinue).ExecutablePath -eq $exe }).Count -gt 0 } 10)
    Get-ChildItem $key -ErrorAction SilentlyContinue | Where-Object {
        (Get-ItemProperty $_.PSPath -ErrorAction SilentlyContinue).ExecutablePath -eq $exe } |
        ForEach-Object { Set-ItemProperty $_.PSPath -Name IsPromoted -Value 1 -Type DWord }
    $r = New-Object MD+RECT
    $ok = WaitFor { [MD]::TrayIcon($main, 1, [ref]$r) } 10
    if ($ok) { [void][MD]::TrayIcon($main, 1, [ref]$r) }
    return @{ ok = $ok; rect = $r }
}

if (-not $DpiOnly) {
    Section 'Step 1: hover and press in the status window'
    $tray = PromoteTrayIcon
    Report "tray icon is on the taskbar" $tray.ok
    if ($tray.ok) { Click $tray.rect }                        # a left click on the icon opens the window
    if (-not [MD]::IsWindowVisible($main)) {
        [void][MD]::PostMessage($main, [MD]::RegisterWindowMessage('DeGhoster_ShowExistingInstance'), [IntPtr]::Zero, [IntPtr]::Zero)
    }
    Report "status window shown" (WaitFor { [MD]::IsWindowVisible($main) })
    Start-Sleep -Milliseconds 500

    $power = [MD]::GetDlgItem($main, 1002); $info = [MD]::GetDlgItem($main, 1003)
    $exit  = [MD]::GetDlgItem($main, 1004); $gear = [MD]::GetDlgItem($main, 1005)
    foreach ($b in @($power, $info, $exit, $gear)) { Hover ([MD]::Rect($b)); Away }

    # Press and HOLD power: the pressed look is drawn while the button is down.
    Click ([MD]::Rect($power)) 700
    Report "holding and releasing power switches DeGhoster off" (WaitFor { (Cloaked $h64) -eq 0 -and (Cloaked $h32) -eq 0 })
    Click ([MD]::Rect($power)) 700
    Report "and on again" (WaitFor { (Cloaked $h64) -eq 1 -and (Cloaked $h32) -eq 1 })
    Away

    # The eye on the first row: hover, click off, click on.
    $list = [MD]::GetDlgItem($main, 1001)
    $lr = [MD]::Rect($list)
    $hdr = [MD]::SendMessage($list, 0x101F, [IntPtr]::Zero, [IntPtr]::Zero)   # LVM_GETHEADER
    $rowTop = $lr.top
    if ($hdr -ne [IntPtr]::Zero) { $hr = [MD]::Rect($hdr); if ($hr.bottom -gt $lr.top -and $hr.bottom -lt $lr.bottom) { $rowTop = $hr.bottom } }
    $dpi = [MD]::GetDpiForWindow($main); $s = $dpi / 96.0
    $eye = New-Object MD+RECT
    $eye.right = $lr.right - [int](4 * $s); $eye.left = $lr.right - [int](48 * $s)
    $eye.top = $rowTop + [int](4 * $s); $eye.bottom = $rowTop + [int](24 * $s)
    Hover $eye 600; Away
    Click $eye
    Report "a click on the eye uncovers the window" (WaitFor { (Cloaked $h64) -eq 0 -or (Cloaked $h32) -eq 0 })
    Click $eye
    Report "a second click covers it again" (WaitFor { (Cloaked $h64) -eq 1 -and (Cloaked $h32) -eq 1 })
    Away

    Section 'Step 2: tray menu with the mouse'
    function OpenTrayMenu() {
        Click $tray.rect -Right
        if (-not (WaitFor { (OwnWindow '#32768') -ne [IntPtr]::Zero } 4)) { return $null }
        $w = OwnWindow '#32768'
        $m = [MD]::SendMessage($w, 0x01E1, [IntPtr]::Zero, [IntPtr]::Zero)   # MN_GETHMENU
        return @{ wnd = $w; menu = $m }
    }
    function ItemRect($tm, [uint32]$id) {
        $n = [MD]::GetMenuItemCount($tm.menu)
        for ($i = 0; $i -lt $n; $i++) {
            if ([MD]::GetMenuItemID($tm.menu, $i) -eq $id) {
                $r = New-Object MD+RECT
                if ([MD]::MenuItem($tm.wnd, $tm.menu, $i, [ref]$r)) { return $r }
            }
        }
        return $null
    }
    if ($tray.ok) {
        $tm = OpenTrayMenu
        Report "right-click on the tray icon opens the menu" ($null -ne $tm)
        if ($tm) {
            $n = [MD]::GetMenuItemCount($tm.menu)
            for ($i = 0; $i -lt $n; $i++) {                            # hover every entry
                $r = New-Object MD+RECT
                if ([MD]::MenuItem($tm.wnd, $tm.menu, $i, [ref]$r)) { Hover $r 250 }
            }
            $active = ItemRect $tm 2002                                  # IDM_ACTIVE
            Click $active
            Report "'Active' off by mouse" (WaitFor { (Cloaked $h64) -eq 0 -and (Cloaked $h32) -eq 0 })
            Click $active
            Report "'Active' on by mouse, menu still open" ((WaitFor { (Cloaked $h64) -eq 1 -and (Cloaked $h32) -eq 1 }) -and (OwnWindow '#32768') -ne [IntPtr]::Zero)
            $win = ItemRect $tm 3000                                     # first per-window entry
            Click $win
            Report "per-window entry off by mouse" (WaitFor { (Cloaked $h64) -eq 0 -or (Cloaked $h32) -eq 0 })
            Click $win
            Report "per-window entry on by mouse" (WaitFor { (Cloaked $h64) -eq 1 -and (Cloaked $h32) -eq 1 })
            Click (ItemRect $tm 2001)                                    # IDM_SHOW
            Report "'Status Window' by mouse closes the menu and shows the window" (
                (WaitFor { (OwnWindow '#32768') -eq [IntPtr]::Zero }) -and (WaitFor { [MD]::IsWindowVisible($main) }))
        }
        foreach ($entry in @(@{ id = 2005; cls = 'DeGhosterSettingsWindow'; name = 'Settings' },   # IDM_SETTINGS
                            @{ id = 2003; cls = 'DeGhosterInfoWindow'; name = 'About' })) {       # IDM_INFO
            $tm = OpenTrayMenu
            if ($tm) { Click (ItemRect $tm $entry.id) }
            Report "'$($entry.name)' in the tray menu opens its window" (WaitFor { (OwnWindow $entry.cls) -ne [IntPtr]::Zero })
            [void][MD]::PostMessage((OwnWindow $entry.cls), 0x0010, [IntPtr]::Zero, [IntPtr]::Zero)   # WM_CLOSE
            [void](WaitFor { (OwnWindow $entry.cls) -eq [IntPtr]::Zero })
        }

        # Minimized, the status window comes back from the tray icon restored.
        [void][MD]::ShowWindow($main, 6)                               # SW_MINIMIZE
        Click $tray.rect
        Report "a left click restores the minimized status window" (WaitFor { -not [MD]::IsIconic($main) -and [MD]::IsWindowVisible($main) })
        # Squeezed narrow, the list keeps a usable title column.
        $r0 = [MD]::Rect($main)
        [void][MD]::SetWindowPos($main, [IntPtr]::Zero, 0, 0, 120, ($r0.bottom - $r0.top), 0x0016)  # NOMOVE|NOZORDER|NOACTIVATE
        Start-Sleep -Milliseconds 400
        [void][MD]::SetWindowPos($main, [IntPtr]::Zero, 0, 0, ($r0.right - $r0.left), ($r0.bottom - $r0.top), 0x0016)
        Report "the narrow status window survived" ([MD]::IsWindow($main))
    }
    Away

    Section 'Step 2b: tray icon with the keyboard'
    Add-Type -AssemblyName UIAutomationClient, UIAutomationTypes
    function FocusTrayIcon() {
        [MD]::Keys(0x5B, 0x42); Start-Sleep -Milliseconds 700            # Win+B: the notification area
        for ($i = 0; $i -lt 10; $i++) {
            try { $n = [Windows.Automation.AutomationElement]::FocusedElement.Current.Name } catch { $n = '' }
            if ($n -like 'DeGhoster*') { return $true }
            [MD]::Keys(0x27); Start-Sleep -Milliseconds 300              # Right
        }
        return $false
    }
    function HideMain() {
        [void][MD]::PostMessage($main, 0x0010, [IntPtr]::Zero, [IntPtr]::Zero)   # WM_CLOSE
        [void](WaitFor { -not [MD]::IsWindowVisible($main) })
    }
    if ($tray.ok) {
        foreach ($k in @(@{ name = 'Enter'; keys = @(0x0D) }, @{ name = 'Space'; keys = @(0x20) })) {
            HideMain
            Report "the icon is reached with Win+B and the arrow keys" (FocusTrayIcon)
            [MD]::Keys([byte[]]$k.keys)
            Report "$($k.name) on the icon opens the status window" (WaitFor { [MD]::IsWindowVisible($main) })
        }
        foreach ($k in @(@{ name = 'the menu key'; keys = @(0x5D) }, @{ name = 'Shift+F10'; keys = @(0x10, 0x79) })) {
            HideMain
            Report "the icon is reached with Win+B and the arrow keys" (FocusTrayIcon)
            [MD]::Keys([byte[]]$k.keys)
            $open = WaitFor { (OwnWindow '#32768') -ne [IntPtr]::Zero }
            Report "$($k.name) on the icon opens the menu" $open
            if (-not $open) { continue }
            Start-Sleep -Milliseconds 400
            $m = [MD]::Rect((OwnWindow '#32768')); $i = $tray.rect
            Report "the menu opens at the icon, not at the mouse" ($m.left -le $i.right -and $m.right -ge $i.left -and
                $m.bottom -ge ($i.top - 40) -and $m.top -le ($i.bottom + 40))
            [MD]::Keys(0x28); [MD]::Keys(0x28); Start-Sleep -Milliseconds 300   # down to 'Active'
            [MD]::Keys(0x20)
            Report "Space on 'Active' switches off" (WaitFor { (Cloaked $h64) -eq 0 -and (Cloaked $h32) -eq 0 })
            [MD]::Keys(0x0D)
            Report "Enter on 'Active' switches on, menu still open" ((WaitFor { (Cloaked $h64) -eq 1 -and (Cloaked $h32) -eq 1 }) -and (OwnWindow '#32768') -ne [IntPtr]::Zero)
            [MD]::Keys(0x1B)
            Report "Esc closes the menu" (WaitFor { (OwnWindow '#32768') -eq [IntPtr]::Zero })
        }
    }
}

Section 'Step 3: real display-scaling change'
if (-not [MD]::IsWindowVisible($main)) {
    [void][MD]::PostMessage($main, [MD]::RegisterWindowMessage('DeGhoster_ShowExistingInstance'), [IntPtr]::Zero, [IntPtr]::Zero)
    [void](WaitFor { [MD]::IsWindowVisible($main) })
}
Click ([MD]::Rect([MD]::GetDlgItem($main, 1003)))               # info button -> About window
$about = OwnWindow 'DeGhosterInfoWindow'
Report "About window open" ($about -ne [IntPtr]::Zero)
Away
$step0 = [MD]::GetScaleStep()
$dpi0  = [MD]::GetDpiForWindow($main)
$changed = $false
foreach ($step in @(($step0 + 1), ($step0 - 1))) {
    [void][MD]::SetScaleStep($step)
    if (WaitFor { [MD]::GetDpiForWindow($main) -ne $dpi0 } 10) { $changed = $true; break }
}
$dpi1 = [MD]::GetDpiForWindow($main)
Report "status window followed the scaling change ($dpi0 -> $dpi1 dpi)" $changed
if ($about -ne [IntPtr]::Zero) { Report "About window followed it too" ([MD]::GetDpiForWindow($about) -eq $dpi1) }
Start-Sleep -Seconds 1
[void][MD]::SetScaleStep($step0)
Report "scaling restored" (WaitFor { [MD]::GetDpiForWindow($main) -eq $dpi0 } 10)
if ($about -ne [IntPtr]::Zero) { [void][MD]::PostMessage($about, 0x0010, [IntPtr]::Zero, [IntPtr]::Zero) }

if (-not $DpiOnly) {
    Section 'Step 4: hard kill'
    # TerminateProcess: nothing of the app's own teardown runs, so this checks the
    # helpers' watchdog - each helper waits on the host and has to unhook, release
    # its hook DLL and quit on its own, which reveals both ghost windows again.
    try { $dg.Kill() } catch { }
    Report "DeGhoster was killed" (WaitFor { $dg.HasExited } 5)
    Report "every injector helper exited on its own" (WaitFor { (Helpers) -eq 0 } 20)
    Report "64-bit ghost revealed again" (WaitFor { (Cloaked $h64) -eq 0 } 20)
    Report "32-bit ghost revealed again" (WaitFor { (Cloaked $h32) -eq 0 } 20)
    foreach ($d in @('DeGhoster.Hook64.dll', 'DeGhoster.Hook32.dll')) {
        $p = Join-Path $build $d
        $free = $false
        try { $fs = [IO.File]::Open($p, 'Open', 'ReadWrite', 'None'); $fs.Close(); $free = $true } catch { }
        Report "$d is no longer locked" $free
    }

    Section 'Step 5: no windows, quit from the tray'
    foreach ($p in @($g64, $g32)) { try { if (-not $p.HasExited) { $p.Kill() } } catch { } }
    $dg = Start-Process (Join-Path $build 'DeGhoster.exe') -PassThru
    [void](WaitFor { [MD]::FindWindow('DeGhosterMainWindow', [NullString]::Value) -ne [IntPtr]::Zero } 15)
    $main = [MD]::FindWindow('DeGhosterMainWindow', [NullString]::Value)
    $tray = PromoteTrayIcon
    $tm = if ($tray.ok) { OpenTrayMenu } else { $null }
    Report "the tray menu opens with no windows to list" ($null -ne $tm)
    if ($tm) {
        Report "it lists no window entry" ($null -eq (ItemRect $tm 3000))
        Click (ItemRect $tm 2004)                                        # IDM_QUIT
    }
    Report "'Exit' in the tray menu ends DeGhoster" (WaitFor { $dg.HasExited } 10)
}

try { if (-not $dg.HasExited) { $dg.Kill() } } catch { }
Get-Process DeGhoster.Helper32, DeGhoster.Helper64 -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
foreach ($p in @($g64, $g32)) { try { if (-not $p.HasExited) { $p.Kill() } } catch { } }

Write-Host ""
if ($script:failures) { Write-Host "$($script:failures) check(s) failed." -ForegroundColor Red; exit 1 }
Write-Host "All checks passed - writing coverage." -ForegroundColor Green
exit 0
