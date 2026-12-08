#!/usr/bin/env python3
"""Builds the port's CJK font for the game's Japanese text path, in the format of data\\kanji.dat.

  python3 port/tools/kanji_font.py --charset zh_charset.txt [--charset zh_CN.txt ...] -o port/resources/fonts/zh_CN.kanji
  python3 port/tools/kanji_font.py --charset ... --sheet sheet.png [--zoom 4] [--compare]

Needs Pillow. Default font: Noto Sans CJK SC Regular at 14 px, hinted 1-bit (SIL OFL 1.1, see port/resources/fonts/OFL.txt).

File: "KANJ", u16 version 100, then chunks (4-char id, u32 size):
  KIDX: u16[65536], glyph number per index, 0xFFFF where none. A code below 0x100 is looked up at code << 8,
        so the text's codes for other characters never end in 0x00 (text_code below). Index 0x2100 ('!') is the game's
        fallback; reG2 shows U+25A1 for characters its own font lacks.
  KBIT: 32 bytes per glyph, 16 rows of 16 pixels, 1 bit each, high bit leftmost.
  KBnn (reG2 only): the same glyphs' full width characters as nn x nn masks, rows padded to bytes, for the large
        fonts (201-203), which reG2 draws in the colours and edges of the style's own big font.
  INFO: this font's copyright and licence notice; the game skips chunks it does not know.
The game outlines each glyph one pixel around (16x17, doubled for the large fonts), so strokes stay in columns 1-14 and
rows 1-15. Codes below 0x100 are drawn half width in reG2: their width is their rightmost column plus the outline.
"""
import argparse
import struct
import sys

from PIL import Image, ImageDraw, ImageFont

DEFAULT_FONT = "/usr/share/fonts/noto-cjk/NotoSansCJK-Regular.ttc"
DEFAULT_INDEX = 2  # Noto Sans CJK SC
CELL = 16
# A chunk the game skips: the font's notice, as the OFL asks.
INFO = ("reG2 CJK 16, a bitmap font derived from Noto Sans CJK SC. Copyright 2014-2021 Adobe (http://www.adobe.com/), "
        "with Reserved Font Name 'Source'. Licensed under the SIL Open Font License, Version 1.1 "
        "(https://openfontlicense.org).").encode()


def text_code(cp):
    """The code a character has in the game's text, as port/src/kanji.cpp converts it."""
    if cp < 0x100:
        return cp
    if cp > 0xFFFF:
        return None
    return cp if cp & 0xFF else 0xF000 | (cp >> 8)


def kidx_index(cp):
    code = text_code(cp)
    return None if code is None else (code << 8 if code < 0x100 else code)


def read_charset(paths):
    # Always ASCII and Latin-1, for the port's own menu texts and the LANGUAGE choice's names.
    # U+25A1 is what reG2 shows for a character the font lacks.
    chars = set(chr(c) for c in range(0x21, 0x7F)) | set(chr(c) for c in range(0xA1, 0x100) if c != 0xAD) | {"\u25a1"}
    for path in paths:
        with open(path, encoding="utf-8-sig") as f:
            text = f.read()
        for line in text.splitlines():
            # Translation files: skip the [KEY] lines.
            if line.startswith("[") and line.endswith("]") and " " not in line:
                continue
            chars.update(c for c in line if ord(c) > 0x20 and not 0x2150 <= ord(c) <= 0x217F)
    return sorted(chars)


class Renderer:
    def __init__(self, path, index, size, mode, threshold):
        self.font = ImageFont.truetype(path, size, index=index, layout_engine=ImageFont.Layout.RAQM)
        self.size = size
        self.mode = mode
        self.threshold = threshold
        # The em square's top sits on row 1: Noto CJK's ideographic em is 0.88 above the baseline.
        self.baseline = 1 + round(0.88 * size)

    def ink(self, ch):
        """The character's pixels on a 48x48 canvas, its origin at (16, 16 + baseline), as a set of (x, y)."""
        big = 48
        if self.mode == "mono":
            img = Image.new("1", (big, big), 0)
            d = ImageDraw.Draw(img)
            d.fontmode = "1"
            d.text((16, 16 + self.baseline), ch, font=self.font, fill=1, anchor="ls")
            px = img.load()
            return {(x, y) for y in range(big) for x in range(big) if px[x, y]}
        img = Image.new("L", (big, big), 0)
        d = ImageDraw.Draw(img)
        d.text((16, 16 + self.baseline), ch, font=self.font, fill=255, anchor="ls")
        px = img.load()
        return {(x, y) for y in range(big) for x in range(big) if px[x, y] >= self.threshold}

    def glyph(self, ch):
        """16 rows of 16 bits."""
        pts = self.ink(ch)
        rows = [0] * CELL
        if not pts:
            return rows
        xs = [x for x, _ in pts]
        ys = [y for _, y in pts]
        if ord(ch) < 0x100:
            dx = 1 - (min(xs) - 16) - 16
        else:
            adv = self.font.getlength(ch)
            if adv >= self.size * 0.9:
                # Full width: the em square centred on columns 1-14, then the ink kept inside them.
                dx = 1 + (14 - self.size) // 2
                dx = min(max(dx, 1 - (min(xs) - 16)), 14 - (max(xs) - 16))
                dx -= 16
            else:
                dx = 1 - (min(xs) - 16) - 16
        dy = -16
        dy = min(max(dy, 1 - min(ys)), 15 - max(ys))
        for x, y in pts:
            gx, gy = x + dx, y + dy
            if 0 <= gx < CELL and 0 <= gy < CELL:
                rows[gy] |= 0x8000 >> gx
        return rows


def big_mask(font, em, ch):
    """The em square of a full width character, em rows of em bits (rows padded to bytes); empty below 0x100."""
    stride = (em + 7) // 8
    out = bytearray(stride * em)
    if ord(ch) < 0x100:
        return out
    pad = em // 2
    img = Image.new("1", (em + 2 * pad, em + 2 * pad), 0)
    d = ImageDraw.Draw(img)
    d.fontmode = "1"
    d.text((pad, pad + round(0.88 * em)), ch, font=font, fill=1, anchor="ls")
    px = img.load()
    for y in range(em):
        for x in range(em):
            if px[x + pad, y + pad]:
                out[y * stride + x // 8] |= 0x80 >> (x % 8)
    return out


def build(chars, renderer, bigs=()):
    kidx = [0xFFFF] * 0x10000
    bits = bytearray()
    glyphs = {}
    for ch in chars:
        index = kidx_index(ord(ch))
        if index is None:
            print("skipped U+%X (outside the BMP)" % ord(ch), file=sys.stderr)
            continue
        rows = renderer.glyph(ch)
        kidx[index] = len(glyphs)
        glyphs[ch] = rows
        for r in rows:
            bits += struct.pack(">H", r)
    data = bytearray(b"KANJ" + struct.pack("<H", 100))
    data += b"KIDX" + struct.pack("<I", 2 * len(kidx)) + struct.pack("<65536H", *kidx)
    data += b"KBIT" + struct.pack("<I", len(bits)) + bits
    for path, em in bigs:
        font = ImageFont.truetype(path, em, index=DEFAULT_INDEX, layout_engine=ImageFont.Layout.RAQM)
        masks = b"".join(big_mask(font, em, ch) for ch in glyphs)
        data += b"KB%02d" % em + struct.pack("<I", len(masks)) + masks
    data += b"INFO" + struct.pack("<I", len(INFO)) + INFO
    return bytes(data), glyphs


# The game's colours (KanjiFont::SetGlyphParamsFromFont) in the kanji sprite's palette.
COLOURS = [((0xC3, 0xC3, 0xC3), (0xA7, 0xA7, 0xA7)), ((0xFF, 0x0B, 0x00), (0x87, 0x00, 0x00)),
           ((0xE7, 0xDB, 0x00), (0x87, 0x87, 0x00)), ((0x23, 0x17, 0x17), (0x63, 0x63, 0x73))]


def outlined(rows, scale):
    """The game's 1 (fill) / 2 (outline) pixels of a glyph, KanjiFont::Expand*Glyph then OutlineGlyph."""
    w, h = CELL * scale, CELL * scale + scale
    g = [[0] * w for _ in range(h)]
    for y in range(CELL):
        for x in range(CELL):
            if rows[y] & (0x8000 >> x):
                for sy in range(scale):
                    for sx in range(scale):
                        g[y * scale + sy][x * scale + sx] = 1
    for y in range(h):
        for x in range(w):
            if g[y][x] == 1:
                for nx, ny in ((x - 1, y), (x + 1, y), (x, y - 1), (x, y + 1)):
                    if 0 <= nx < w and 0 <= ny < h and g[ny][nx] != 1:
                        g[ny][nx] = 2
    return g


def width(ch, rows, scale):
    if ord(ch) >= 0x100:
        return CELL * scale
    right = max((x for x in range(CELL) for r in rows if r & (0x8000 >> x)), default=-1)
    return (right + 1) * scale + 1 if right >= 0 else CELL // 2 * scale


def draw_line(img, x, y, text, glyphs, scale, colours):
    fill, edge = colours
    px = img.load()
    for ch in text:
        if ch == " ":
            x += 5 * scale
            continue
        rows = glyphs.get(ch) or glyphs.get("!")
        g = outlined(rows, scale)
        w = width(ch, rows, scale)
        for gy, line in enumerate(g):
            for gx in range(w):
                v = line[gx]
                if v and 0 <= x + gx < img.width and 0 <= y + gy < img.height:
                    px[x + gx, y + gy] = fill if v == 1 else edge
        x += w
    return x


def sheet(chars, out, zoom, samples, variants):
    """The glyphs (with one variant) or the samples of each variant, small and large, in the game's colours."""
    img = Image.new("RGB", (640, 4000), (40, 44, 52))
    d = ImageDraw.Draw(img)
    y = 4
    if len(variants) == 1:
        glyphs = variants[0][1]
        for i, ch in enumerate(chars):
            draw_line(img, 4 + (i % 38) * 16, y + (i // 38) * 18, ch, glyphs, 1, COLOURS[0])
        y += (len(chars) + 37) // 38 * 18 + 8
    for label, glyphs in variants:
        if label:
            d.text((4, y), label, fill=(150, 200, 255))
            y += 12
        for i, s in enumerate(samples):
            draw_line(img, 4, y, s, glyphs, 1, COLOURS[i % len(COLOURS)])
            y += 17
        draw_line(img, 4, y, samples[0][:18], glyphs, 2, COLOURS[0])
        y += 38
    img = img.crop((0, 0, img.width, y))
    img.resize((img.width * zoom, img.height * zoom), Image.NEAREST).save(out)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--font", default=DEFAULT_FONT)
    ap.add_argument("--index", type=int, default=DEFAULT_INDEX)
    ap.add_argument("--size", type=int, default=14, help="pixels per em")
    ap.add_argument("--mode", choices=["mono", "aa"], default="mono", help="hinted 1-bit, or anti-aliased then threshold")
    ap.add_argument("--threshold", type=int, default=128)
    ap.add_argument("--charset", action="append", default=[], help="UTF-8 files whose characters the font gets")
    ap.add_argument("-o", "--output")
    ap.add_argument("--sheet", help="PNG contact sheet of the glyphs as the game colours and outlines them")
    ap.add_argument("--zoom", type=int, default=4)
    ap.add_argument("--sample", action="append", default=[])
    ap.add_argument("--big", action="append", default=[], help="weight:em of a large font mask set, e.g. Black:48")
    ap.add_argument("--compare", action="store_true", help="the sheet compares weights, sizes and modes")
    args = ap.parse_args()

    chars = read_charset(args.charset)
    samples = args.sample or ["开始游戏 选项 退出", "干得好，香西！现在把车开回安全屋。", "你给我$40,000。GTA2 Z-Type"]
    if args.compare:
        variants = []
        base = "/usr/share/fonts/noto-cjk/NotoSansCJK-%s.ttc"
        for weight in ("Regular", "Medium", "Bold", "Black"):
            for size in (13, 14, 15):
                variants.append(("Noto SC %s %dpx mono" % (weight, size), Renderer(base % weight, 2, size, "mono", 0)))
        for weight in ("Medium", "Bold"):
            for thr in (96, 128):
                variants.append(("Noto SC %s 14px aa>=%d" % (weight, thr), Renderer(base % weight, 2, 14, "aa", thr)))
        need = set("".join(samples)) | {"!"}
        sheet(chars, args.sheet, args.zoom, samples, [(label, {c: r.glyph(c) for c in need}) for label, r in variants])
        return
    renderer = Renderer(args.font, args.index, args.size, args.mode, args.threshold)
    chars = sorted(set(chars) | set("".join(args.sample)) - {" "}) if args.sample else chars
    bigs = [("/usr/share/fonts/noto-cjk/NotoSansCJK-%s.ttc" % b.split(":")[0], int(b.split(":")[1]))
            for b in args.big or ["Black:48", "Bold:24"]]
    data, glyphs = build(chars, renderer, bigs)
    if args.output:
        with open(args.output, "wb") as f:
            f.write(data)
        print("%s: %d glyphs, %d bytes" % (args.output, len(glyphs), len(data)))
    if args.sheet:
        shown = dict(glyphs)
        shown.update({c: renderer.glyph(c) for c in "".join(samples) if c not in glyphs and c != " "})
        sheet(chars, args.sheet, args.zoom, samples, [(None, shown)])


if __name__ == "__main__":
    main()
