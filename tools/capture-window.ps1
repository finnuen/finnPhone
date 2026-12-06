# Captures the finnPhone window's client area and reports simple statistics, so
# a build can be checked without a person looking at the screen.
param(
  [string]$Out = "E:\User\Documents\Opencode\finnPhone\build\mirror-test.png"
)

Add-Type -AssemblyName System.Drawing
Add-Type -ReferencedAssemblies System.Drawing -TypeDefinition @'
using System;
using System.Drawing;
using System.Runtime.InteropServices;

public class FinnCap {
    [DllImport("user32.dll")] public static extern bool PrintWindow(IntPtr h, IntPtr hdc, uint flags);
    [DllImport("user32.dll")] public static extern bool GetClientRect(IntPtr h, out RECT r);

    public struct RECT { public int Left, Top, Right, Bottom; }

    public static Bitmap Grab(IntPtr hwnd) {
        RECT r;
        GetClientRect(hwnd, out r);
        int w = Math.Max(1, r.Right - r.Left);
        int h = Math.Max(1, r.Bottom - r.Top);
        Bitmap bmp = new Bitmap(w, h);
        using (Graphics g = Graphics.FromImage(bmp)) {
            IntPtr dc = g.GetHdc();
            PrintWindow(hwnd, dc, 1);
            g.ReleaseHdc(dc);
        }
        return bmp;
    }
}
'@

$proc = Get-Process finnPhone_v1.0 -ErrorAction SilentlyContinue | Select-Object -First 1
if (-not $proc) {
  Write-Output "finnPhone is not running"
  exit 1
}

$bmp = [FinnCap]::Grab($proc.MainWindowHandle)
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
