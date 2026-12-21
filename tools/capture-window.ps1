# Grabs the finnPhone window's client area from the screen itself and prints
# simple statistics, so a build can be checked without a person looking. Screen
# capture rather than PrintWindow: the picture is drawn into a memory buffer and
# blitted, and PrintWindow sees an empty window for that.
param(
  [string]$Out = "E:\User\Documents\Opencode\finnPhone\build\mirror-test.png"
)

Add-Type -AssemblyName System.Drawing
Add-Type -ReferencedAssemblies System.Drawing -TypeDefinition @'
using System;
using System.Drawing;
using System.Runtime.InteropServices;

public class FinnCap {
    [DllImport("user32.dll")] public static extern bool GetClientRect(IntPtr h, out RECT r);
    [DllImport("user32.dll")] public static extern bool ClientToScreen(IntPtr h, ref POINT p);
    [DllImport("user32.dll")] public static extern IntPtr GetDC(IntPtr h);
    [DllImport("user32.dll")] public static extern int ReleaseDC(IntPtr h, IntPtr dc);
    [DllImport("gdi32.dll")] public static extern bool BitBlt(IntPtr dst, int x, int y, int w, int h,
        IntPtr src, int sx, int sy, int rop);
    [DllImport("user32.dll")] public static extern bool ShowWindow(IntPtr h, int cmd);
    [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
    [DllImport("user32.dll")] public static extern bool BringWindowToTop(IntPtr h);

    public struct RECT { public int Left, Top, Right, Bottom; }
    public struct POINT { public int X, Y; }

    public static Bitmap Grab(IntPtr hwnd) {
        ShowWindow(hwnd, 9);
        SetForegroundWindow(hwnd);
        BringWindowToTop(hwnd);
        System.Threading.Thread.Sleep(60);
        RECT r;
        GetClientRect(hwnd, out r);
        int w = Math.Max(1, r.Right - r.Left);
        int h = Math.Max(1, r.Bottom - r.Top);
        POINT origin = new POINT();
        ClientToScreen(hwnd, ref origin);
        Bitmap bmp = new Bitmap(w, h);
        using (Graphics g = Graphics.FromImage(bmp)) {
            IntPtr dst = g.GetHdc();
            IntPtr src = GetDC(IntPtr.Zero);
            BitBlt(dst, 0, 0, w, h, src, origin.X, origin.Y, 0x00CC0020);
            ReleaseDC(IntPtr.Zero, src);
            g.ReleaseHdc(dst);
        }
        return bmp;
    }
}
'@

$proc = Get-Process finnPhone_v* -ErrorAction SilentlyContinue |
  Sort-Object StartTime -Descending | Select-Object -First 1
if (-not $proc) {
  Write-Output "finnPhone is not running"
  exit 1
}

# SetForegroundWindow is often refused for a background process, and then the
# BitBlt below captures whatever window covers ours. Topmost works regardless.
Add-Type -ReferencedAssemblies System.Drawing -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public class FinnTop {
    [DllImport("user32.dll")] public static extern bool SetWindowPos(IntPtr h, IntPtr after, int x, int y, int cx, int cy, uint flags);
}
'@
[FinnTop]::SetWindowPos($proc.MainWindowHandle, [IntPtr](-1), 0, 0, 0, 0, 0x0001 -bor 0x0002 -bor 0x0040) | Out-Null
Start-Sleep -Milliseconds 250

$bmp = [FinnCap]::Grab($proc.MainWindowHandle)
[FinnTop]::SetWindowPos($proc.MainWindowHandle, [IntPtr](-2), 0, 0, 0, 0, 0x0001 -bor 0x0002) | Out-Null
$dir = Split-Path -Parent $Out
if ($dir -and -not (Test-Path $dir)) { New-Item -ItemType Directory -Force -Path $dir | Out-Null }
$bmp.Save($Out, [System.Drawing.Imaging.ImageFormat]::Png)

$width = $bmp.Width
$height = $bmp.Height
$seen = New-Object 'System.Collections.Generic.HashSet[string]'
$sum = 0
$count = 0
for ($y = 0; $y -lt $height; $y += 5) {
  for ($x = 0; $x -lt $width; $x += 5) {
    $c = $bmp.GetPixel($x, $y)
    [void]$seen.Add(("{0},{1},{2}" -f $c.R, $c.G, $c.B))
    $sum += ($c.R + $c.G + $c.B)
    $count++
  }
}
$bmp.Dispose()

Write-Output ("size: {0}x{1}" -f $width, $height)
Write-Output ("sampled colours: {0}" -f $seen.Count)
Write-Output ("mean brightness: {0}" -f [math]::Round($sum / ($count * 3), 1))
Write-Output ("saved: {0}" -f $Out)
