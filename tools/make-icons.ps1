# Builds every icon in the repository from assets\icon-source.jpg.
#
#   .\tools\make-icons.ps1
#
# The corners of the source are white, not transparent; the flood fill from the
# four corners clears only the white that touches the edge, so the white glyph
# inside the rounded square survives. Output:
#
#   assets\icon.png                    1024 px master, corners transparent
#   win\res\app.ico                    16..256, PNG frames
#   android\...\res\mipmap-*\ic_launcher.png   48..192
#
# The generated files are marked ground in AGENTS.md: run this instead of
# editing them.
param(
  [string]$Source = "E:\User\Documents\Opencode\finnPhone\assets\icon-source.jpg"
)

$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $PSScriptRoot
Add-Type -AssemblyName System.Drawing

Add-Type -ReferencedAssemblies System.Drawing -TypeDefinition @'
using System;
using System.Collections.Generic;
using System.Drawing;
using System.Drawing.Drawing2D;
using System.Drawing.Imaging;
using System.IO;
using System.Runtime.InteropServices;

public static class IconMaker {
    // 1. Clear the white that touches the edge (the rounded corners), leaving
    //    the white glyph inside the blue square alone.
    public static int ClearOutsideWhite(string source, string destination, int size) {
        using (Bitmap sourceBmp = new Bitmap(source))
        using (Bitmap bmp = new Bitmap(sourceBmp.Width, sourceBmp.Height, PixelFormat.Format32bppArgb)) {
            using (Graphics g = Graphics.FromImage(bmp)) {
                g.DrawImage(sourceBmp, 0, 0, bmp.Width, bmp.Height);
            }
            int w = bmp.Width, h = bmp.Height;
            BitmapData data = bmp.LockBits(new Rectangle(0, 0, w, h), ImageLockMode.ReadWrite, PixelFormat.Format32bppArgb);
            int stride = data.Stride;
            byte[] bytes = new byte[stride * h];
            Marshal.Copy(data.Scan0, bytes, 0, bytes.Length);

            bool[] seen = new bool[w * h];
            Queue<int> queue = new Queue<int>();
            int cleared = 0;

            Action<int, int> push = (x, y) => {
                int index = y * w + x;
                if (seen[index]) return;
                seen[index] = true;
                int at = y * stride + x * 4;
                if (bytes[at] >= 232 && bytes[at + 1] >= 232 && bytes[at + 2] >= 232) {
                    bytes[at] = 0; bytes[at + 1] = 0; bytes[at + 2] = 0; bytes[at + 3] = 0;
                    cleared++;
                    queue.Enqueue(index);
                }
            };

            push(0, 0); push(w - 1, 0); push(0, h - 1); push(w - 1, h - 1);
            while (queue.Count > 0) {
                int index = queue.Dequeue();
                int x = index % w, y = index / w;
                if (x > 0) push(x - 1, y);
                if (x < w - 1) push(x + 1, y);
                if (y > 0) push(x, y - 1);
                if (y < h - 1) push(x, y + 1);
            }

            Marshal.Copy(bytes, 0, data.Scan0, bytes.Length);
            bmp.UnlockBits(data);

            using (Bitmap scaled = Resize(bmp, size)) {
                Directory.CreateDirectory(Path.GetDirectoryName(destination));
                scaled.Save(destination, ImageFormat.Png);
            }
            return cleared;
        }
    }

    public static Bitmap Resize(Bitmap source, int size) {
        Bitmap result = new Bitmap(size, size, PixelFormat.Format32bppArgb);
        using (Graphics g = Graphics.FromImage(result)) {
            g.CompositingQuality = CompositingQuality.HighQuality;
            g.InterpolationMode = InterpolationMode.HighQualityBicubic;
            g.PixelOffsetMode = PixelOffsetMode.HighQuality;
            g.SmoothingMode = SmoothingMode.HighQuality;
            g.DrawImage(source, 0, 0, size, size);
        }
        return result;
    }

    public static void MakePng(string master, string destination, int size) {
        using (Bitmap source = new Bitmap(master))
        using (Bitmap scaled = Resize(source, size)) {
            Directory.CreateDirectory(Path.GetDirectoryName(destination));
            scaled.Save(destination, ImageFormat.Png);
        }
    }

    // ICO with PNG frames, which is what Windows 10 and 11 want for large sizes.
    public static void MakeIco(string[] frames, string destination) {
        byte[][] payload = new byte[frames.Length][];
        for (int i = 0; i < frames.Length; ++i) payload[i] = File.ReadAllBytes(frames[i]);

        using (FileStream stream = new FileStream(destination, FileMode.Create))
        using (BinaryWriter writer = new BinaryWriter(stream)) {
            writer.Write((ushort)0);
            writer.Write((ushort)1);
            writer.Write((ushort)frames.Length);
            int offset = 6 + 16 * frames.Length;
            for (int i = 0; i < frames.Length; ++i) {
                int width;
                using (Bitmap bmp = new Bitmap(frames[i])) width = bmp.Width;
                byte dimension = (byte)(width >= 256 ? 0 : width);
                writer.Write(dimension);
                writer.Write(dimension);
                writer.Write((byte)0);
                writer.Write((byte)0);
                writer.Write((ushort)1);
                writer.Write((ushort)32);
                writer.Write((uint)payload[i].Length);
                writer.Write((uint)offset);
                offset += payload[i].Length;
            }
            for (int i = 0; i < frames.Length; ++i) writer.Write(payload[i]);
        }
    }
}
'@

$source = $Source
if (-not (Test-Path $source)) { throw "source image not found: $source" }

$master = Join-Path $root "assets\icon.png"
$cleared = [IconMaker]::ClearOutsideWhite($source, $master, 1024)
Write-Output "master: assets\icon.png ($cleared corner pixels cleared)"

$android = Join-Path $root "android\app\src\main\res"
$densities = @(
  @{ dir = "mipmap-mdpi";    size = 48 },
  @{ dir = "mipmap-hdpi";    size = 72 },
  @{ dir = "mipmap-xhdpi";   size = 96 },
  @{ dir = "mipmap-xxhdpi";  size = 144 },
  @{ dir = "mipmap-xxxhdpi"; size = 192 }
)
foreach ($d in $densities) {
  $target = Join-Path $android "$($d.dir)\ic_launcher.png"
  [IconMaker]::MakePng($master, $target, $d.size)
  Write-Output "android: $($d.dir)/ic_launcher.png ($($d.size) px)"
}

$icoDir = Join-Path $root "assets\ico"
$icoSizes = 16, 24, 32, 48, 64, 128, 256
$frames = @()
foreach ($size in $icoSizes) {
  $target = Join-Path $icoDir "$size.png"
  [IconMaker]::MakePng($master, $target, $size)
  $frames += $target
}
$ico = Join-Path $root "win\res\app.ico"
[IconMaker]::MakeIco($frames, $ico)
Write-Output "windows: win\res\app.ico ($($icoSizes -join ', '))"
