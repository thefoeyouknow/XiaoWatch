#!/usr/bin/env python3
"""
img_to_watch.py - Convert any JPG/PNG/BMP image into a XiaoWatch 240x240
                  big-endian RGB565 photo (.BIN, 115,200 bytes) for /PHOTOS/.

Usage:
  py -3 scripts/img_to_watch.py photo.jpg                     -> P01.BIN (or STEM.BIN)
  py -3 scripts/img_to_watch.py D:\\bugtat.jpg D:\\PHOTOS\\P01.BIN
  py -3 scripts/img_to_watch.py *.jpg --out-dir D:\\PHOTOS

Notes:
  - Center-crops to square, scales to 240x240 with high-quality bicubic resampling,
    applies a clean circular r=120 black bezel mask, and outputs big-endian RGB565
    matching XiaoWatch's GC9A01A (CONFIG_LV_COLOR_16_SWAP=y).
  - Uses Pillow if installed, otherwise falls back automatically to built-in
    Windows .NET System.Drawing via PowerShell (zero extra dependencies!).
  - Keeps strict 8.3 uppercase filenames (CONFIG_FS_FATFS_LFN=n).
"""
import argparse
import os
import re
import struct
import subprocess
import sys
import tempfile

SIZE = 240


def sanitize_83_name(path: str, index: int) -> str:
    stem = os.path.splitext(os.path.basename(path))[0].upper()
    stem = re.sub(r"[^A-Z0-9_]", "", stem)[:8]
    if not stem:
        stem = f"P{index:02d}"
    return f"{stem}.BIN"


def rgb24_to_watch_bin(raw_rgb: bytes, out_path: str, circle_mask: bool = True) -> None:
    if len(raw_rgb) != SIZE * SIZE * 3:
        raise ValueError(f"Expected {SIZE*SIZE*3} RGB bytes, got {len(raw_rgb)}")

    out = bytearray(SIZE * SIZE * 2)
    r2_limit = (SIZE // 2) ** 2
    cx = SIZE / 2.0 - 0.5
    cy = SIZE / 2.0 - 0.5

    dst = 0
    src = 0
    for y in range(SIZE):
        dy = y - cy
        dy2 = dy * dy
        for x in range(SIZE):
            if circle_mask:
                dx = x - cx
                if dx * dx + dy2 > r2_limit:
                    out[dst] = 0
                    out[dst + 1] = 0
                    dst += 2
                    src += 3
                    continue
            r = raw_rgb[src]
            g = raw_rgb[src + 1]
            b = raw_rgb[src + 2]
            rgb565 = ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3)
            out[dst] = (rgb565 >> 8) & 0xFF
            out[dst + 1] = rgb565 & 0xFF
            dst += 2
            src += 3

    os.makedirs(os.path.dirname(os.path.abspath(out_path)), exist_ok=True)
    with open(out_path, "wb") as f:
        f.write(out)


def load_rgb24_pillow(in_path: str) -> bytes:
    from PIL import Image, ImageOps

    im = Image.open(in_path)
    im = ImageOps.exif_transpose(im).convert("RGB")
    w, h = im.size
    side = min(w, h)
    left = (w - side) // 2
    top = (h - side) // 2
    im = im.crop((left, top, left + side, top + side))
    im = im.resize((SIZE, SIZE), Image.Resampling.LANCZOS)
    return im.tobytes()


def load_rgb24_dotnet(in_path: str) -> bytes:
    """Zero-dependency Windows fallback using System.Drawing."""
    with tempfile.NamedTemporaryFile(suffix=".rgb", delete=False) as tf:
        tmp_rgb = tf.name

    ps_script = r"""
param([string]$InPath, [string]$OutRgb, [int]$Sz)
Add-Type -AssemblyName System.Drawing
$src = [System.Drawing.Image]::FromFile($InPath)
# Honor EXIF Orientation (tag 0x0112) when present
try {
    $prop = $src.GetPropertyItem(0x0112)
    $ori = [BitConverter]::ToUInt16($prop.Value, 0)
    switch ($ori) {
        3 { $src.RotateFlip([System.Drawing.RotateFlipType]::Rotate180FlipNone) }
        6 { $src.RotateFlip([System.Drawing.RotateFlipType]::Rotate90FlipNone) }
        8 { $src.RotateFlip([System.Drawing.RotateFlipType]::Rotate270FlipNone) }
    }
} catch {}
$side = [Math]::Min($src.Width, $src.Height)
$sx = [int](($src.Width - $side) / 2)
$sy = [int](($src.Height - $side) / 2)
$bmp = New-Object System.Drawing.Bitmap($Sz, $Sz, [System.Drawing.Imaging.PixelFormat]::Format24bppRgb)
$g = [System.Drawing.Graphics]::FromImage($bmp)
$g.InterpolationMode = [System.Drawing.Drawing2D.InterpolationMode]::HighQualityBicubic
$g.SmoothingMode = [System.Drawing.Drawing2D.SmoothingMode]::HighQuality
$g.PixelOffsetMode = [System.Drawing.Drawing2D.PixelOffsetMode]::HighQuality
$dstRect = New-Object System.Drawing.Rectangle(0, 0, $Sz, $Sz)
$srcRect = New-Object System.Drawing.Rectangle($sx, $sy, $side, $side)
$g.DrawImage($src, $dstRect, $srcRect, [System.Drawing.GraphicsUnit]::Pixel)
$g.Dispose()
$src.Dispose()

$rect = New-Object System.Drawing.Rectangle(0, 0, $Sz, $Sz)
$bd = $bmp.LockBits($rect, [System.Drawing.Imaging.ImageLockMode]::ReadOnly, [System.Drawing.Imaging.PixelFormat]::Format24bppRgb)
$stride = $bd.Stride
$rowBytes = New-Object byte[] $stride
$rgb = New-Object byte[] ($Sz * $Sz * 3)
$dst = 0
for ($y = 0; $y -lt $Sz; $y++) {
    $ptr = [IntPtr]::Add($bd.Scan0, $y * $stride)
    [System.Runtime.InteropServices.Marshal]::Copy($ptr, $rowBytes, 0, $stride)
    for ($x = 0; $x -lt $Sz; $x++) {
        $i = $x * 3
        $rgb[$dst]     = $rowBytes[$i + 2] # R
        $rgb[$dst + 1] = $rowBytes[$i + 1] # G
        $rgb[$dst + 2] = $rowBytes[$i]     # B
        $dst += 3
    }
}
$bmp.UnlockBits($bd)
$bmp.Dispose()
[System.IO.File]::WriteAllBytes($OutRgb, $rgb)
"""
    try:
        with tempfile.NamedTemporaryFile(mode="w", suffix=".ps1", delete=False, encoding="utf-8") as sf:
            sf.write(ps_script)
            ps_path = sf.name
        try:
            res = subprocess.run(
                [
                    "powershell",
                    "-NoProfile",
                    "-ExecutionPolicy",
                    "Bypass",
                    "-File",
                    ps_path,
                    os.path.abspath(in_path),
                    tmp_rgb,
                    str(SIZE),
                ],
                capture_output=True,
                text=True,
                check=False,
            )
            if res.returncode != 0:
                raise RuntimeError(f"PowerShell System.Drawing failed: {res.stderr.strip()}")
        finally:
            if os.path.exists(ps_path):
                os.unlink(ps_path)

        with open(tmp_rgb, "rb") as f:
            return f.read()
    finally:
        if os.path.exists(tmp_rgb):
            os.unlink(tmp_rgb)


def convert_one(in_path: str, out_path: str, circle_mask: bool = True) -> None:
    try:
        raw = load_rgb24_pillow(in_path)
        backend = "Pillow"
    except ImportError:
        raw = load_rgb24_dotnet(in_path)
        backend = "System.Drawing"

    rgb24_to_watch_bin(raw, out_path, circle_mask=circle_mask)
    sz = os.path.getsize(out_path)
    print(f"OK [{backend}] {in_path} -> {out_path} ({sz:,} bytes)")


def main() -> int:
    ap = argparse.ArgumentParser(description="Convert images to XiaoWatch 240x240 RGB565 .BIN")
    ap.add_argument("inputs", nargs="+", help="Input image(s), or <input> <output.bin>")
    ap.add_argument("--out-dir", "-o", default=None, help="Output directory (uses 8.3 .BIN names)")
    ap.add_argument("--no-mask", action="store_true", help="Skip circular black bezel mask")
    args = ap.parse_args()

    mask = not args.no_mask

    # Direct single-file <in> <out.bin> form
    if (
        args.out_dir is None
        and len(args.inputs) == 2
        and args.inputs[1].lower().endswith(".bin")
    ):
        convert_one(args.inputs[0], args.inputs[1], circle_mask=mask)
        return 0

    out_dir = args.out_dir or "."
    for idx, inp in enumerate(args.inputs, start=1):
        name = sanitize_83_name(inp, idx)
        out_path = os.path.join(out_dir, name)
        convert_one(inp, out_path, circle_mask=mask)
    return 0


if __name__ == "__main__":
    sys.exit(main())
