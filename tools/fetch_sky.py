#!/usr/bin/env python3
"""Downloads the photographed skies that light the cities and converts them for the game: assets/sky.

Both skies come from Poly Haven (polyhaven.com), whose HDRIs are all released as CC0 1.0 (public
domain). The script fetches fixed 2K Radiance .hdr files, checks their SHA-256, decodes them (RGBE) and
writes, for each, a 512 x 256 equirectangular picture read by src/render/environment.cpp:

  <name>.sky    "WXSKY1\\n<width> <height>\\n<sun x> <sun y> <sun z>\\n" then width * height * 3
                little-endian half floats (linear red, green, blue), top row first. The sun's disc is
                taken out (the shaders draw the sun themselves) and its direction is written in the
                header (y up, as in the picture).

The game runs without these files: it then lights the cities from its own simple sky.
Needs Python 3 with numpy.

    python3 tools/fetch_sky.py                    # downloads into assets/sky-src, writes assets/sky
    python3 tools/fetch_sky.py --downloads DIR --out DIR
"""
import argparse
import hashlib
import os
import sys
import urllib.request

import numpy as np

SOURCE = "https://dl.polyhaven.org/file/ph-assets/HDRIs/hdr/2k/{id}_2k.hdr"
PAGE = "https://polyhaven.com/a/{id}"
WIDTH, HEIGHT = 512, 256

# Name used by the game, Poly Haven asset, SHA-256 of the 2K .hdr file.
SKIES = [
    ("day", "kloofendal_48d_partly_cloudy_puresky", "5244534e9cf5b606f2ff513aa00ddb161b0a4826ffd88a0d3bd03ac29247d198"),
    ("night", "rogland_clear_night", "6f4f09d4385c5774a0d093882b053d97eb63fa331b3878c8e66707426eb031b9"),
]


def sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for block in iter(lambda: f.read(1 << 20), b""):
            h.update(block)
    return h.hexdigest()


def download(asset, folder):
    path = os.path.join(folder, asset + "_2k.hdr")
    if not os.path.exists(path):
        url = SOURCE.format(id=asset)
        print("downloading", url)
        request = urllib.request.Request(url, headers={"User-Agent": "wormhole-xtrem-assets/1.0"})
        with urllib.request.urlopen(request) as response, open(path + ".part", "wb") as out:
            out.write(response.read())
        os.replace(path + ".part", path)
    return path


def read_hdr(path):
    """Decodes a Radiance .hdr file (RGBE, new run-length encoding, -Y H +X W) into float32 H x W x 3."""
    with open(path, "rb") as f:
        data = f.read()
    pos = 0
    while True:
        end = data.index(b"\n", pos)
        line = data[pos:end]
        pos = end + 1
        if line.startswith(b"-Y") or line.startswith(b"+Y"):
            parts = line.split()
            if parts[0] != b"-Y" or parts[2] != b"+X":
                raise ValueError("unsupported orientation " + line.decode())
            height, width = int(parts[1]), int(parts[3])
            break
    out = np.zeros((height, width, 4), dtype=np.uint8)
    buf = np.frombuffer(data, dtype=np.uint8)
    for y in range(height):
        if buf[pos] != 2 or buf[pos + 1] != 2:
            raise ValueError("only run-length encoded .hdr files are supported")
        pos += 4
        for c in range(4):
            x = 0
            row = out[y, :, c]
            while x < width:
                count = int(buf[pos])
                pos += 1
                if count > 128:
                    count -= 128
                    row[x:x + count] = buf[pos]
                    pos += 1
                else:
                    row[x:x + count] = buf[pos:pos + count]
                    pos += count
                x += count
    e = out[:, :, 3].astype(np.int32)
    scale = np.where(e > 0, np.ldexp(1.0, e - 136), 0.0).astype(np.float32)
    return out[:, :, :3].astype(np.float32) * scale[:, :, None]


def convert(name, path, out_dir):
    img = read_hdr(path)
    h, w, _ = img.shape
    # Where the sun is: the brightest spot, found on a blurred copy.
    lum = img @ np.array([0.2126, 0.7152, 0.0722], dtype=np.float32)
    y, x = np.unravel_index(np.argmax(lum), lum.shape)
    theta = np.pi * (y + 0.5) / h                 # from the zenith
    phi = 2.0 * np.pi * (x + 0.5) / w
    sun = (np.sin(theta) * np.cos(phi), np.cos(theta), np.sin(theta) * np.sin(phi))
    # Box-filter down to the stored size, then take the disc out: nothing brighter than a few times the
    # sky round it.
    small = img.reshape(HEIGHT, h // HEIGHT, WIDTH, w // WIDTH, 3).mean(axis=(1, 3))
    slum = small @ np.array([0.2126, 0.7152, 0.0722], dtype=np.float32)
    ceiling = 6.0 * float(np.median(slum[: HEIGHT // 2]))
    over = np.maximum(slum / max(ceiling, 1e-6), 1.0)
    small = small / over[:, :, None]
    os.makedirs(out_dir, exist_ok=True)
    target = os.path.join(out_dir, name + ".sky")
    with open(target + ".part", "wb") as f:
        f.write(b"WXSKY1\n%d %d\n%.5f %.5f %.5f\n" % (WIDTH, HEIGHT, sun[0], sun[1], sun[2]))
        f.write(small.astype("<f2").tobytes())
    os.replace(target + ".part", target)
    print("wrote", target, "sun elevation %.1f deg" % (90.0 - np.degrees(theta)))


def main():
    root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--downloads", default=os.path.join(root, "assets", "sky-src"))
    parser.add_argument("--out", default=os.path.join(root, "assets", "sky"))
    parser.add_argument("--print-hashes", action="store_true", help="print the SHA-256 of the downloads instead of checking them")
    args = parser.parse_args()
    os.makedirs(args.downloads, exist_ok=True)
    sources = []
    for name, asset, digest in SKIES:
        path = download(asset, args.downloads)
        actual = sha256(path)
        if args.print_hashes:
            print(name, asset, actual)
        elif digest and actual != digest:
            sys.exit("%s: SHA-256 %s does not match %s" % (path, actual, digest))
        convert(name, path, args.out)
        sources.append("%s %s CC0 %s" % (name, asset, PAGE.format(id=asset)))
    with open(os.path.join(args.out, "sources.txt"), "w") as f:
        f.write("\n".join(sources) + "\n")


if __name__ == "__main__":
    main()
