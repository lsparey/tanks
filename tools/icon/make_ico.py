#!/usr/bin/env python3
"""Builds tanks.ico from tanks.png. Needs Google Chrome or Chromium to draw it.

    python3 tools/icon/make_ico.py
"""
import pathlib, shutil, struct, subprocess, tempfile, zlib

SIZES = (16, 20, 24, 32, 40, 48, 64, 128, 256)
here = pathlib.Path(__file__).resolve().parent


def draw(browser, size, folder):
    page, picture = folder / "icon.html", folder / f"{size}.png"
    page.write_text(f'<body style="margin:0"><img src="{(here / "tanks.png").as_uri()}" width="{size}" height="{size}" style="display:block">')
    # Windows this small are not drawn at all, so draw a larger one and crop it.
    subprocess.run([browser, "--headless", "--disable-gpu", "--hide-scrollbars", "--allow-file-access-from-files",
                    "--default-background-color=00000000", "--window-size=600,600", f"--screenshot={picture}", page.as_uri()],
                   check=True, stderr=subprocess.DEVNULL, stdout=subprocess.DEVNULL)
    return [row[:size * 4] for row in rgba_rows(picture.read_bytes())[:size]]


def rgba_rows(png):
    at, data = 8, b""
    while at < len(png):
        length, kind = struct.unpack(">I4s", png[at:at + 8])
        body = png[at + 8:at + 8 + length]
        if kind == b"IHDR":
            width, height, depth, colour = struct.unpack(">IIBB", body[:10])
            assert (depth, colour) == (8, 6), "expected a picture with transparency"
        if kind == b"IDAT":
            data += body
        at += length + 12
    data, stride, rows, above = zlib.decompress(data), width * 4, [], bytearray(width * 4)
    for y in range(height):
        kind, row = data[y * (stride + 1)], bytearray(data[y * (stride + 1) + 1:(y + 1) * (stride + 1)])
        for i in range(stride):
            a, b, c = row[i - 4] if i > 3 else 0, above[i], above[i - 4] if i > 3 else 0
            if kind == 4:
                p = a + b - c
                guess = min((abs(p - a), 0, a), (abs(p - b), 1, b), (abs(p - c), 2, c))[2]
            else:
                guess = (0, a, b, (a + b) // 2)[kind]
            row[i] = (row[i] + guess) & 255
        rows.append(bytes(row))
        above = row
    return rows


def png(rows):
    chunk = lambda kind, body: struct.pack(">I", len(body)) + kind + body + struct.pack(">I", zlib.crc32(kind + body))
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", len(rows), len(rows), 8, 6, 0, 0, 0)) +
            chunk(b"IDAT", zlib.compress(b"".join(b"\0" + row for row in rows), 9)) + chunk(b"IEND", b""))


def bitmap(rows):
    size = len(rows)
    pixels = b"".join(bytes(v for i in range(0, size * 4, 4) for v in (row[i + 2], row[i + 1], row[i], row[i + 3])) for row in reversed(rows))
    mask = bytes((size + 31) // 32 * 4 * size)  # unused: the pixels carry their own transparency
    return struct.pack("<IiiHHIIiiII", 40, size, size * 2, 1, 32, 0, len(pixels), 0, 0, 0, 0) + pixels + mask


browser = next(filter(None, map(shutil.which, ("google-chrome", "chromium", "chromium-browser"))))
with tempfile.TemporaryDirectory() as folder:
    # Older parts of Windows read only plain bitmaps, except at 256.
    images = [(png if size == 256 else bitmap)(draw(browser, size, pathlib.Path(folder))) for size in SIZES]
at, table = 6 + 16 * len(SIZES), b""
for size, image in zip(SIZES, images):
    table += struct.pack("<BBBBHHII", size % 256, size % 256, 0, 0, 1, 32, len(image), at)
    at += len(image)
(here / "tanks.ico").write_bytes(struct.pack("<HHH", 0, 1, len(SIZES)) + table + b"".join(images))
