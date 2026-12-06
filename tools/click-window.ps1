# Clicks the finnPhone window at a normalised point of the picture (0..1), the
# way the mouse would. Used to check that control reaches the phone without a
# person driving the mouse.
param(
  [double]$X = 0.5,
  [double]$Y = 0.5,
  [int]$FrameWidth = 574,
  [int]$FrameHeight = 1280
)

Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;

public class FinnWin {
    [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr h, uint m, IntPtr w, IntPtr l);
    [DllImport("user32.dll")] public static extern bool GetClientRect(IntPtr h, out RECT r);
    [DllImport("user32.dll")] public static extern bool ShowWindow(IntPtr h, int cmd);
    [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);

    public struct RECT { public int Left, Top, Right, Bottom; }

    public static IntPtr Param(int x, int y) {
        return (IntPtr)((y << 16) | (x & 0xFFFF));
    }
}
'@

$proc = Get-Process finnPhone_v1.0 -ErrorAction SilentlyContinue | Select-Object -First 1
if (-not $proc) {
  Write-Output "finnPhone is not running"
  exit 1
}

# A minimised window has no client rect, and the click would land on nothing.
[void][FinnWin]::ShowWindow($proc.MainWindowHandle, 9)
Start-Sleep -Milliseconds 300

$client = New-Object FinnWin+RECT
[void][FinnWin]::GetClientRect($proc.MainWindowHandle, [ref]$client)
$cw = $client.Right - $client.Left
$ch = $client.Bottom - $client.Top
if ($cw -le 0 -or $ch -le 0) {
  Write-Output "the window has no client area ($cw x $ch)"
  exit 1
}

$scale = [math]::Min($cw / $FrameWidth, $ch / $FrameHeight)
$dw = $FrameWidth * $scale
$dh = $FrameHeight * $scale
$dx = ($cw - $dw) / 2
$dy = ($ch - $dh) / 2

$cx = [int]($dx + $X * $dw)
$cy = [int]($dy + $Y * $dh)

[void][FinnWin]::PostMessage($proc.MainWindowHandle, 0x0201, [IntPtr]1, [FinnWin]::Param($cx, $cy))
Start-Sleep -Milliseconds 120
[void][FinnWin]::PostMessage($proc.MainWindowHandle, 0x0202, [IntPtr]0, [FinnWin]::Param($cx, $cy))

Write-Output ("clicked client {0},{1} ({2:P0},{3:P0} of the picture)" -f $cx, $cy, $X, $Y)
