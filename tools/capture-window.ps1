# Saves a picture of one process's main window (PrintWindow with PW_RENDERFULLCONTENT, so GPU-drawn windows come out
# too), without bringing it forward: what Vita3K shows, for run-vita3k.ps1 -Shots.
#   ./tools/capture-window.ps1 -ProcessId 1234 -Out build\shots\window.png
param(
    [Parameter(Mandatory)][int]$ProcessId,
    [Parameter(Mandatory)][string]$Out
)
$ErrorActionPreference = "Stop"
# .NET resolves relative paths against its own current directory, not PowerShell's.
$Out = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($Out)
Add-Type -AssemblyName System.Drawing
if (-not ("Win32Capture" -as [type])) {
    Add-Type @"
using System;
using System.Runtime.InteropServices;
public static class Win32Capture {
    [StructLayout(LayoutKind.Sequential)] public struct RECT { public int Left, Top, Right, Bottom; }
    [DllImport("user32.dll")] public static extern bool GetClientRect(IntPtr hWnd, out RECT rect);
    [DllImport("user32.dll")] public static extern bool PrintWindow(IntPtr hWnd, IntPtr hdc, uint flags);
    [DllImport("user32.dll")] public static extern IntPtr SetThreadDpiAwarenessContext(IntPtr context);
}
"@
}
# Per-monitor DPI aware (-4): the window's real pixels, not the scaled-down size Windows reports otherwise.
[void][Win32Capture]::SetThreadDpiAwarenessContext([IntPtr]-4)
$p = Get-Process -Id $ProcessId
$hwnd = $p.MainWindowHandle
if ($hwnd -eq [IntPtr]::Zero) { throw "Process $ProcessId has no window" }
$r = New-Object Win32Capture+RECT
[void][Win32Capture]::GetClientRect($hwnd, [ref]$r)
$w = $r.Right - $r.Left; $h = $r.Bottom - $r.Top
$bmp = New-Object System.Drawing.Bitmap $w, $h
$g = [System.Drawing.Graphics]::FromImage($bmp)
$hdc = $g.GetHdc()
# 1: the client area only; 2: PW_RENDERFULLCONTENT.
[void][Win32Capture]::PrintWindow($hwnd, $hdc, 3)
$g.ReleaseHdc($hdc)
$g.Dispose()
New-Item -ItemType Directory -Force (Split-Path $Out) | Out-Null
$bmp.Save($Out, [System.Drawing.Imaging.ImageFormat]::Png)
$bmp.Dispose()
