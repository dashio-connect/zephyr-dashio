"""Check the screen's icons: the app's names and SVG files (scripts/dashio_icons.py), and the
rasteriser (scripts/dashio_svg.py): every icon at a few sizes and, where Inkscape is installed,
against Inkscape's drawing of it."""

import os
import re
import shutil
import subprocess
import sys
import tempfile
import zlib
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(REPO / "scripts"))
import dashio_icons  # noqa: E402
import dashio_svg  # noqa: E402

SIZES = (8, 23, 64)
INK_SIZE = 64
INK_MEAN = 1.5  # Most an icon may differ from Inkscape's, on average, of 255
INK_MAX = 64  # ...and at a pixel: antialiasing differs a little


def fail(text):
    sys.exit("check_icons: " + text)


def read_png_alpha(path):
    """A PNG's alpha, for Inkscape's 8-bit RGBA output, without a library"""
    data = Path(path).read_bytes()
    pos, idat, width, height = 8, b"", 0, 0
    while pos < len(data):
        length = int.from_bytes(data[pos:pos + 4], "big")
        kind = data[pos + 4:pos + 8]
        body = data[pos + 8:pos + 8 + length]
        if kind == b"IHDR":
            width, height = int.from_bytes(body[:4], "big"), int.from_bytes(body[4:8], "big")
            if body[8] != 8 or body[9] != 6:
                fail(f"{path}: not 8-bit RGBA")
        elif kind == b"IDAT":
            idat += body
        pos += 12 + length
    raw = zlib.decompress(idat)
    bpp, stride = 4, width * 4
    rows, prev = [], bytearray(stride)
    for y in range(height):
        f = raw[y * (stride + 1)]
        line = bytearray(raw[y * (stride + 1) + 1:(y + 1) * (stride + 1)])
        for x in range(stride):
            a = line[x - bpp] if x >= bpp else 0
            b = prev[x]
            c = prev[x - bpp] if x >= bpp else 0
            if f == 1:
                line[x] = (line[x] + a) & 255
            elif f == 2:
                line[x] = (line[x] + b) & 255
            elif f == 3:
                line[x] = (line[x] + (a + b) // 2) & 255
            elif f == 4:
                p = a + b - c
                pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                line[x] = (line[x] + (a if pa <= pb and pa <= pc else b if pb <= pc else c)) & 255
        rows.append(bytes(line[3::4]))
        prev = line
    return b"".join(rows)


def main():
    files = {p.name for p in dashio_icons.ICON_DIR.glob("*.svg")}
    named = {svg for _, svg in dashio_icons.ICONS if svg}
    if files != named:
        fail(f"icons/ and ICONS differ: {sorted(files ^ named)}")
    for name, svg in dashio_icons.ICONS[:dashio_icons.APP_ICONS]:
        for spelling in (name, name.upper().replace(" ", ""), str(dashio_icons.ICONS.index((name, svg)))):
            if dashio_icons.find(spelling)[0] != name:
                fail(f"find({spelling!r}) isn't {name}")
    for name, _ in dashio_icons.ICONS[dashio_icons.APP_ICONS:]:
        if dashio_icons.find(name) is not None:
            fail(f"find({name!r}) finds an icon that isn't one of the app's")
    for none in ("", "None", "NONE", "No such icon"):
        if dashio_icons.find(none) is not None:
            fail(f"find({none!r}) isn't None")

    for name, svg in dashio_icons.ICONS:
        if svg is None:
            continue
        for size in SIZES:
            alpha = dashio_svg.rasterise(dashio_icons.ICON_DIR / svg, size)
            if len(alpha) != size * size or not any(alpha):
                fail(f"{name} at {size}: {len(alpha)} bytes, {'some' if any(alpha) else 'none'} drawn")
    print(f"icons: {len(named)} drawn at {', '.join(map(str, SIZES))} pixels")

    inkscape = os.environ.get("INKSCAPE") or shutil.which("inkscape")
    if not inkscape:
        print("icons: no Inkscape, so not compared with it")
        return
    worst = []
    with tempfile.TemporaryDirectory() as tmp:
        for name, svg in dashio_icons.ICONS:
            if svg is None:
                continue
            path = dashio_icons.ICON_DIR / svg
            if re.search(r'\bopacity="0?\.', path.read_text()):
                continue  # The app ignores opacity, so this does; Inkscape doesn't
            png = Path(tmp) / (path.stem + ".png")
            subprocess.run([inkscape, "--export-type=png", f"--export-width={INK_SIZE}",
                            f"--export-height={INK_SIZE}", "--export-background-opacity=0",
                            "-o", str(png), str(path)], check=True, capture_output=True)
            ours = dashio_svg.rasterise(path, INK_SIZE, app=False)
            theirs = read_png_alpha(png)
            diff = [abs(a - b) for a, b in zip(ours, theirs)]
            mean, most = sum(diff) / len(diff), max(diff)
            worst.append((mean, most, name))
            if mean > INK_MEAN or most > INK_MAX:
                fail(f"{name}: differs from Inkscape by {mean:.2f} on average, {most} at most")
    mean, most, name = max(worst)
    print(f"icons: {len(worst)} as Inkscape draws them (most different: {name}, "
          f"{mean:.2f} on average, {most} at most)")


if __name__ == "__main__":
    main()
