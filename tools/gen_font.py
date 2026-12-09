#!/usr/bin/env python3
"""Write src/render/font_data.h: the outlines of the HUD's typeface, for the game to rasterise at any size.

Usage: gen_font.py [medium.ttf semibold.ttf]

Without arguments the two faces of Chakra Petch (SIL Open Font License 1.1) are fetched from the
Google Fonts repository into assets/fonts-src/, which Git ignores. Only the printable ASCII glyphs are
kept, as TrueType contours in font units; the digits are given one common width so that changing
numbers do not shift. Needs nothing but Python's standard library. Any TrueType font with `glyf`
outlines can be given instead; a font under another licence needs its own notice in the header.
"""
import struct
import sys
import urllib.request
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
SOURCE = "https://raw.githubusercontent.com/google/fonts/main/ofl/chakrapetch/"
FACES = [("Medium", "ChakraPetch-Medium.ttf"), ("SemiBold", "ChakraPetch-SemiBold.ttf")]
FIRST, LAST = 32, 126


class Font:
    def __init__(self, data):
        self.d = data
        count = struct.unpack(">H", data[4:6])[0]
        self.tables = {}
        for i in range(count):
            tag, _, offset, length = struct.unpack(">4sIII", data[12 + 16 * i:28 + 16 * i])
            self.tables[tag.decode()] = (offset, length)
        if "glyf" not in self.tables:
            sys.exit("this font has no TrueType outlines (glyf table)")
        head = self.tables["head"][0]
        self.units_per_em = struct.unpack(">H", data[head + 18:head + 20])[0]
        self.long_loca = struct.unpack(">h", data[head + 50:head + 52])[0] == 1
        hhea = self.tables["hhea"][0]
        self.ascent, self.descent = struct.unpack(">hh", data[hhea + 4:hhea + 8])
        self.metric_count = struct.unpack(">H", data[hhea + 34:hhea + 36])[0]
        os2 = self.tables["OS/2"][0]
        self.x_height, self.cap_height = struct.unpack(">hh", data[os2 + 86:os2 + 90])
        self.cmap = self.read_cmap()

    def read_cmap(self):
        base = self.tables["cmap"][0]
        count = struct.unpack(">H", self.d[base + 2:base + 4])[0]
        for i in range(count):
            platform, encoding, offset = struct.unpack(">HHI", self.d[base + 4 + 8 * i:base + 12 + 8 * i])
            sub = base + offset
            if struct.unpack(">H", self.d[sub:sub + 2])[0] != 4 or (platform, encoding) not in ((3, 1), (0, 3), (0, 4)):
                continue
            segments = struct.unpack(">H", self.d[sub + 6:sub + 8])[0] // 2
            ends = struct.unpack(f">{segments}H", self.d[sub + 14:sub + 14 + 2 * segments])
            at = sub + 16 + 2 * segments
            starts = struct.unpack(f">{segments}H", self.d[at:at + 2 * segments])
            deltas = struct.unpack(f">{segments}h", self.d[at + 2 * segments:at + 4 * segments])
            ranges_at = at + 4 * segments
            ranges = struct.unpack(f">{segments}H", self.d[ranges_at:ranges_at + 2 * segments])
            table = {}
            for s in range(segments):
                for code in range(starts[s], min(ends[s], 0xFFFE) + 1):
                    if ranges[s] == 0:
                        glyph = (code + deltas[s]) & 0xFFFF
                    else:
                        where = ranges_at + 2 * s + ranges[s] + 2 * (code - starts[s])
                        glyph = struct.unpack(">H", self.d[where:where + 2])[0]
                        if glyph:
                            glyph = (glyph + deltas[s]) & 0xFFFF
                    table[code] = glyph
            return table
        sys.exit("this font has no Unicode character map of format 4")

    def advance(self, glyph):
        base = self.tables["hmtx"][0]
        return struct.unpack(">H", self.d[base + 4 * min(glyph, self.metric_count - 1):][:2])[0]

    def contours(self, glyph, depth=0):
        """The contours of a glyph: lists of (x, y, on_curve)."""
        loca = self.tables["loca"][0]
        if self.long_loca:
            start, end = struct.unpack(">II", self.d[loca + 4 * glyph:loca + 4 * glyph + 8])
        else:
            start, end = (2 * v for v in struct.unpack(">HH", self.d[loca + 2 * glyph:loca + 2 * glyph + 4]))
        if start == end or depth > 4:
            return []
        g = self.tables["glyf"][0] + start
        count = struct.unpack(">h", self.d[g:g + 2])[0]
        at = g + 10
        if count < 0:
            # A glyph made of others, each moved and perhaps scaled.
            out = []
            while True:
                flags, part = struct.unpack(">HH", self.d[at:at + 4])
                at += 4
                if flags & 1:
                    dx, dy = struct.unpack(">hh", self.d[at:at + 4])
                    at += 4
                else:
                    dx, dy = struct.unpack(">bb", self.d[at:at + 2])
                    at += 2
                if not flags & 2:
                    sys.exit("a composite glyph is placed by matching points, which this script does not read")
                a, b, c, e = 1.0, 0.0, 0.0, 1.0
                if flags & 8:
                    a = e = struct.unpack(">h", self.d[at:at + 2])[0] / 16384.0
                    at += 2
                elif flags & 0x40:
                    a, e = (v / 16384.0 for v in struct.unpack(">hh", self.d[at:at + 4]))
                    at += 4
                elif flags & 0x80:
                    a, b, c, e = (v / 16384.0 for v in struct.unpack(">hhhh", self.d[at:at + 8]))
                    at += 8
                for contour in self.contours(part, depth + 1):
                    out.append([(round(a * x + c * y + dx), round(b * x + e * y + dy), on) for x, y, on in contour])
                if not flags & 0x20:
                    return out
        ends = struct.unpack(f">{count}H", self.d[at:at + 2 * count])
        at += 2 * count
        at += 2 + struct.unpack(">H", self.d[at:at + 2])[0]     # the hinting program is not used
        points = ends[-1] + 1
        flags = []
        while len(flags) < points:
            f = self.d[at]
            at += 1
            flags.append(f)
            if f & 8:
                flags += [f] * self.d[at]
                at += 1
        coords = []
        for short, same in ((2, 16), (4, 32)):
            value, axis = 0, []
            for f in flags:
                if f & short:
                    value += self.d[at] if f & same else -self.d[at]
                    at += 1
                elif not f & same:
                    value += struct.unpack(">h", self.d[at:at + 2])[0]
                    at += 2
                axis.append(value)
            coords.append(axis)
        out, first = [], 0
        for end in ends:
            out.append([(coords[0][i], coords[1][i], flags[i] & 1) for i in range(first, end + 1)])
            first = end + 1
        return out


def face_lines(name, font):
    data, offsets, advances = [], [], []
    digit_width = max(font.advance(font.cmap[ord(c)]) for c in "0123456789")
    for code in range(FIRST, LAST + 1):
        glyph = font.cmap.get(code, 0)
        advance, shift = font.advance(glyph), 0
        if chr(code).isdigit():
            shift = (digit_width - advance) // 2
            advance = digit_width
        contours = font.contours(glyph)
        offsets.append(len(data))
        advances.append(advance)
        data.append(len(contours))
        for contour in contours:
            data.append(len(contour))
            for x, y, on in contour:
                data += [(x + shift) * 2 + on, y]
    offsets.append(len(data))
    if max(offsets) > 65535 or max(abs(v) for v in data) > 32767:
        sys.exit("the outlines do not fit the header's 16-bit numbers")

    def rows(values):
        return [",".join(str(v) for v in values[i:i + 24]) + "," for i in range(0, len(values), 24)]

    return ([f"inline const int16_t k{name}Data[] = {{"] + rows(data) + ["};",
            f"inline const uint16_t k{name}Offsets[] = {{"] + rows(offsets) + ["};",
            f"inline const int16_t k{name}Advances[] = {{"] + rows(advances) + ["};",
            f"inline const Face k{name}{{{font.units_per_em}, {font.ascent}, {font.descent}, {font.cap_height}, {font.x_height}, "
            f"k{name}Data, k{name}Offsets, k{name}Advances}};"], len(data))


def main():
    if len(sys.argv) == 3:
        paths = [Path(sys.argv[1]), Path(sys.argv[2])]
    elif len(sys.argv) == 1:
        cache = ROOT / "assets" / "fonts-src"
        cache.mkdir(parents=True, exist_ok=True)
        paths = []
        for _, filename in FACES:
            path = cache / filename
            if not path.exists():
                print(f"fetching {filename}")
                urllib.request.urlretrieve(SOURCE + filename, path)
            paths.append(path)
    else:
        sys.exit(__doc__)
    lines = [
        "// Generated by tools/gen_font.py. Do not edit by hand.",
        "// The outlines of the printable ASCII glyphs of Chakra Petch, Medium and SemiBold, in font units.",
        "// Chakra Petch: Copyright 2018 The Chakra Petch Project Authors (https://github.com/m4rc1e/Chakra-Petch.git),",
        "// under the SIL Open Font License, Version 1.1: see docs/licenses/ChakraPetch-OFL.txt.",
        "#pragma once",
        "#include <cstdint>",
        "namespace wx::font {",
        f"constexpr int kFirstChar = {FIRST}, kCharCount = {LAST - FIRST + 1};",
        "// A face. A glyph's contours start at data[offsets[i]]: the number of contours, then for each its",
        "// number of points and the points, as x * 2 + (1 when on the curve) and y. Curves are quadratic.",
        "struct Face {",
        "    int unitsPerEm, ascent, descent, capHeight, xHeight;",
        "    const int16_t* data;",
        "    const uint16_t* offsets;",
        "    const int16_t* advances;",
        "};",
    ]
    total = 0
    for (name, _), path in zip(FACES, paths):
        face, count = face_lines(name, Font(path.read_bytes()))
        lines += face
        total += count
    lines += ["}  // namespace wx::font", ""]
    out = ROOT / "src" / "render" / "font_data.h"
    out.write_text("\n".join(lines))
    print(f"wrote {out.name}: {total} numbers, {out.stat().st_size // 1024} KB")


if __name__ == "__main__":
    main()
