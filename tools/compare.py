#!/usr/bin/env python3
# SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com>
"""Compare native window screenshots with the VGA pages of the same moment.

Usage: compare.py VGA.png WINDOW.png [VGA.png WINDOW.png ...]

Scales each window to the VGA size. A pixel matches if its color occurs
within one pixel of the same place, which tolerates antialiased edges."""

import sys

from PIL import Image, ImageChops, ImageFilter


def mismatch(vga, window, tolerance=24):
    window = window.resize(vga.size, Image.Resampling.BOX)
    low = vga.filter(ImageFilter.MinFilter(3))
    high = vga.filter(ImageFilter.MaxFilter(3))
    outside = ImageChops.lighter(ImageChops.subtract(low, window), ImageChops.subtract(window, high))
    r, g, b = outside.split()
    return ImageChops.lighter(ImageChops.lighter(r, g), b).point(lambda v: 255 * (v > tolerance))


def main(paths):
    if not paths or len(paths) % 2:
        sys.exit(__doc__)
    for a, b in zip(paths[::2], paths[1::2]):
        diff = mismatch(Image.open(a).convert("RGB"), Image.open(b).convert("RGB"))
        count = diff.histogram()[255]
        print(f"{b}: {count} pixels differ ({100 * count / (diff.width * diff.height):.2f}%), "
              f"area {diff.getbbox()}")


if __name__ == "__main__":
    main(sys.argv[1:])
