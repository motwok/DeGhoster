// Copyright (c) Emmo Emminghaus mo2000 at mo2000 dot de
// SPDX-License-Identifier: AGPL-3.0-or-later

using System.Diagnostics;
using System.Runtime.InteropServices;
using Xunit;

namespace DeGhoster.Tests;

// The app's rarer ways through start-up, the tray and shut-down, provoked from
// outside: a window or tray icon Windows refuses (DEGHOSTER_TEST_FAULTS), an
// instance that holds the single-instance lock without a window, helpers still
// winding down when --quit looks, and messages only an elevated instance needs.
[Trait("Category", "Integration")]
public class AppPathTests
{
    private const string HostClass = "DeGhosterMainWindow";
    private const uint WM_EYE_TOGGLE = 0x8000 + 0x41;   // WM_APP + 0x41

    [Fact]
    public void A_main_window_that_cannot_be_created_ends_the_app()
    {
        var dg = Start("", new() { ["DEGHOSTER_TEST_FAULTS"] = "main-window" });
        Assert.True(dg.WaitForExit(20000), "DeGhoster did not give up");
        Assert.Equal(1, dg.ExitCode);
    }

    [Fact]
    public void An_instance_without_a_window_yet_is_left_alone()
    {
        // Another instance holds the lock but has no window yet (it is still
        // starting): the second launch has nobody to hand off to and just ends.
        using var running = new Mutex(true, @"Local\DeGhoster.SingleInstance", out bool created);
        Assert.True(created, "a DeGhoster is already running");
        var second = Start("", null);
        Assert.True(second.WaitForExit(20000), "the second launch did not exit");
        Assert.Equal(0, second.ExitCode);
        Assert.Equal(IntPtr.Zero, FindWindow(HostClass, null));
        running.ReleaseMutex();
    }

    [Fact]
    public void Quit_waits_for_helpers_still_winding_down()
    {
        // A helper outlives its host for a moment: --quit waits for it, as the
        // installer needs the hook DLL it holds.
        string build = FindBuildDir();
        uint tid = 0;
        using var ready = new ManualResetEventSlim();
        var target = new Thread(() =>
        {
            PeekMessage(out _, IntPtr.Zero, 0, 0, 0);   // give the thread a message queue
            tid = GetCurrentThreadId();
            ready.Set();
            Thread.Sleep(2500);
        });
        target.Start();
        ready.Wait();
        var helper = Process.Start(new ProcessStartInfo(Path.Combine(build, "DeGhoster.Helper64.exe"),
            $"{tid} 0 {Environment.ProcessId}") { UseShellExecute = false, CreateNoWindow = true })!;
        try
        {
            Assert.True(WaitUntil(() => Process.GetProcessesByName("DeGhoster.Helper64").Length > 0,
                                  TimeSpan.FromSeconds(5)), "the helper did not start");
            var quit = Start("--quit", null);
            Assert.True(quit.WaitForExit(40000), "the quit switch did not return");
            Assert.Equal(0, quit.ExitCode);
            Assert.True(helper.HasExited, "--quit returned while a helper was still running");
        }
        finally { target.Join(); try { if (!helper.HasExited) helper.Kill(); } catch { } }
    }

    [Fact]
    public void The_registered_quit_message_alone_ends_the_app()
    {
        // What an elevated instance gets from --quit: UIPI drops the WM_COMMAND.
        var dg = Start("--taskbar", null);
        try
        {
            IntPtr host = WaitFor(() => FindWindow(HostClass, null), TimeSpan.FromSeconds(15));
            Assert.True(host != IntPtr.Zero, "the host window never appeared");
            // Surfaced first, as a second launch does, and given time to finish that.
            PostMessage(host, RegisterWindowMessage("DeGhoster_ShowExistingInstance"), IntPtr.Zero, IntPtr.Zero);
            Assert.True(WaitUntil(() => IsWindowVisible(host), TimeSpan.FromSeconds(10)), "the window did not surface");
            Thread.Sleep(500);
            PostMessage(host, RegisterWindowMessage("DeGhoster_QuitExistingInstance"), IntPtr.Zero, IntPtr.Zero);
            Assert.True(dg.WaitForExit(20000), "the quit message did not end DeGhoster");
        }
        finally { Kill(dg); }
    }

    [Fact]
    public void An_eye_toggle_for_a_window_no_longer_listed_is_ignored()
    {
        var dg = Start("--taskbar", null);
        try
        {
            IntPtr host = WaitFor(() => FindWindow(HostClass, null), TimeSpan.FromSeconds(15));
            Assert.True(host != IntPtr.Zero, "the host window never appeared");
            PostMessage(host, WM_EYE_TOGGLE, (IntPtr)0x7FFF0010, IntPtr.Zero);
            Thread.Sleep(500);
            Assert.False(dg.HasExited, "DeGhoster did not survive the toggle");
        }
        finally { Kill(dg); }
    }

    [Theory]
    [InlineData("tray:3", 10)]   // the shell answers after a few tries
    [InlineData("tray", 66)]     // it never does: the retries give up after a minute
    public void A_tray_icon_the_shell_refuses_is_retried(string fault, int seconds)
    {
        var dg = Start("--taskbar", new() { ["DEGHOSTER_TEST_FAULTS"] = fault });
        try
        {
            IntPtr host = WaitFor(() => FindWindow(HostClass, null), TimeSpan.FromSeconds(15));
            Assert.True(host != IntPtr.Zero, "the host window never appeared");
            Thread.Sleep(seconds * 1000);
            Assert.False(dg.HasExited, "DeGhoster did not survive without a tray icon");
            PostMessage(host, RegisterWindowMessage("DeGhoster_QuitExistingInstance"), IntPtr.Zero, IntPtr.Zero);
            Assert.True(dg.WaitForExit(20000), "DeGhoster did not quit");
        }
        finally { Kill(dg); }
    }

    private static Process Start(string args, Dictionary<string, string>? env)
    {
        string build = FindBuildDir();
        var psi = new ProcessStartInfo(Path.Combine(build, "DeGhoster.exe"), args)
            { UseShellExecute = false, WorkingDirectory = build };
        TestSettings.Apply(psi, env);
        return Process.Start(psi)!;
    }

    private static void Kill(Process p)
    {
        try { if (!p.HasExited) p.Kill(); } catch { }
        foreach (var h in Process.GetProcessesByName("DeGhoster.Helper64").Concat(
                     Process.GetProcessesByName("DeGhoster.Helper32")))
            try { h.Kill(); } catch { }
    }

    private static string FindBuildDir()
    {
        for (var d = new DirectoryInfo(AppContext.BaseDirectory); d != null; d = d.Parent)
            if (File.Exists(Path.Combine(d.FullName, "build", "DeGhoster.exe")))
                return Path.Combine(d.FullName, "build");
        throw new DirectoryNotFoundException("build\\ not found above " + AppContext.BaseDirectory);
    }

    private static IntPtr WaitFor(Func<IntPtr> get, TimeSpan timeout)
    {
        var end = DateTime.UtcNow + timeout;
        do { var h = get(); if (h != IntPtr.Zero) return h; Thread.Sleep(100); } while (DateTime.UtcNow < end);
        return IntPtr.Zero;
    }

    private static bool WaitUntil(Func<bool> cond, TimeSpan timeout)
    {
        var end = DateTime.UtcNow + timeout;
        do { if (cond()) return true; Thread.Sleep(150); } while (DateTime.UtcNow < end);
        return cond();
    }

    [StructLayout(LayoutKind.Sequential)]
    private struct MSG { public IntPtr hwnd; public uint message; public IntPtr wParam, lParam; public uint time; public int x, y; }

    [DllImport("user32.dll", CharSet = CharSet.Unicode)] private static extern IntPtr FindWindow(string cls, string? title);
    [DllImport("user32.dll")] private static extern bool PostMessage(IntPtr h, uint msg, IntPtr wp, IntPtr lp);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] private static extern uint RegisterWindowMessage(string name);
    [DllImport("user32.dll")] private static extern bool PeekMessage(out MSG m, IntPtr h, uint min, uint max, uint remove);
    [DllImport("kernel32.dll")] private static extern uint GetCurrentThreadId();
    [DllImport("user32.dll")] private static extern bool IsWindowVisible(IntPtr h);
}
