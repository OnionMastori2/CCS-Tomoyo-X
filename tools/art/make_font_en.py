#!/usr/bin/env python3
"""Build the English game font (README §7.2): a drop-in COMMON/M_FONT.PVR used when the
console language isn't Japanese, plus sdk/font_en.c (cell and advance per ASCII char).

The game's font is 512x512 ARGB4444, twiddled, mipmapped: 16 x 16 cells of 32 px,
looked up from Shift-JIS through the range table at 8C0EE084 (see CELLS below). Every
glyph here is drawn from M PLUS Rounded 1c (SIL OFL) in the game's style - white fill,
soft (136,0,0) shadow down and right - so the file is our own art. The hiragana cells
and full-width Ａ-Ｋ, which English text doesn't need, hold printable ASCII drawn left-aligned at natural
width; the text hook (sdk/xbox_text_apply.c) draws each character from its cell and
advances by its own width, giving proportional English text.

Usage: make_font_en.py FONT.ttf [-o Media/data/xbox/en/COMMON] [--c sdk/font_en.c]
"""
import argparse, os, struct
from PIL import Image, ImageDraw, ImageFont, ImageFilter

CELL, N = 32, 16
# (first SJIS, last SJIS, row, offset): cell index = code - first + offset, row += index >> 4
RANGES = [(0x8140, 0x814B, 0, 0), (0x8163, 0x816A, 0, 12), (0x824F, 0x8258, 1, 6), (0x8260, 0x8279, 2, 0),
          (0x8193, 0x8197, 3, 11), (0x829F, 0x82F1, 4, 0), (0x8175, 0x8181, 9, 4), (0x8340, 0x8396, 10, 1),
          (0x8199, 0x819C, 15, 8), (0x81A2, 0x81A5, 15, 12)]
SPECIAL = {0x815E: (1, 4), 0x8160: (1, 5), 0x815B: (9, 3), 0x8151: (9, 14), 0x81A7: (14, 0)}
ASCII_FIRST = 0x21                 # '!' .. 's' go to the hiragana cells in this order,
ASCII_SPILL = 0x8260               # 't' .. '~' to the full-width Ａ..Ｋ cells
# Katakana keeps its own cells: the video label keyboard is half-width katakana, drawn
# untranslated in English too. English text never uses hiragana or full-width letters.
def ascii_code(ch):
    i = ord(ch) - ASCII_FIRST
    return 0x829F + i if i < 83 else ASCII_SPILL + (i - 83)

def cell_of(code):
    if code in SPECIAL: return SPECIAL[code]
    for a, b, row, off in RANGES:
        if a <= code <= b:
            i = code - a + off
            return row + (i >> 4), i & 15
    return None

def glyph(font, ch, left, size_px=CELL):
    """One 32x32 RGBA cell in the game's style."""
    m = Image.new('L', (CELL * 4, CELL * 4), 0)
    d = ImageDraw.Draw(m)
    if left:   # ASCII: baseline at y=25, starting at x=1
        d.text((4, 25 * 4), ch, font=font, fill=255, anchor='ls')
    else:      # full-width: centred
        d.text((CELL * 2, CELL * 2 + 4), ch, font=font, fill=255, anchor='mm')
    m = m.resize((CELL, CELL), Image.LANCZOS)
    sh = Image.new('L', (CELL, CELL), 0)
    sh.paste(m, (1, 1))
    sh = sh.filter(ImageFilter.GaussianBlur(0.8)).point(lambda v: int(v * 0.55))
    out = Image.new('RGBA', (CELL, CELL), (136, 0, 0, 0))
    out.paste(Image.new('RGBA', (CELL, CELL), (136, 0, 0, 255)), (0, 0), sh)
    white = Image.new('RGBA', (CELL, CELL), (255, 255, 255, 255))
    out = Image.alpha_composite(out, Image.composite(white, Image.new('RGBA', (CELL, CELL), (0, 0, 0, 0)), m))
    return out

def twiddle(x, y):
    i = 0
    for k in range(9):
        i |= ((y >> k) & 1) << (2 * k) | ((x >> k) & 1) << (2 * k + 1)
    return i

def argb4444(p):
    r, g, b, a = p
    return (a >> 4) << 12 | (r >> 4) << 8 | (g >> 4) << 4 | (b >> 4)

def write_pvr(img, path):
    levels, im = [], img
    while True:
        levels.append(im)
        if im.width == 1: break
        im = im.resize((im.width // 2, im.height // 2), Image.BOX)
    data = bytearray(6)                       # Dreamcast twiddled-mipmap padding before 1x1
    for lv in reversed(levels):               # smallest level first
        w = lv.width; px = lv.load(); buf = [0] * (w * w)
        for y in range(w):
            for x in range(w): buf[twiddle(x, y)] = argb4444(px[x, y])
        data += struct.pack('<%dH' % (w * w), *buf)
    hdr = b'GBIX' + struct.pack('<II', 8, 4) + struct.pack('<I', 0)
    pvrt = b'PVRT' + struct.pack('<IBBHHH', len(data) + 8, 2, 0x12, 0, 512, 512)
    open(path, 'wb').write(hdr + pvrt + bytes(data))

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('font')
    ap.add_argument('-o', '--outdir', default='Media/data/xbox/en/COMMON')
    ap.add_argument('--c', default='sdk/font_en.c')
    a = ap.parse_args()
    big = ImageFont.truetype(a.font, 27 * 4)     # full-width glyphs
    asc = ImageFont.truetype(a.font, 26 * 4)     # ASCII: cap height ~19 px, descenders fit
    sheet = Image.new('RGBA', (CELL * N, CELL * N), (136, 0, 0, 0))
    # full-width cells (punctuation, digits, A-Z, brackets, symbols)
    used = set()
    codes = [c for a_, b_, _, _ in RANGES for c in range(a_, b_ + 1)] + list(SPECIAL)
    for code in codes:
        if 0x829F <= code <= 0x82F1 or ASCII_SPILL <= code <= ASCII_SPILL + (0x7E - ASCII_FIRST - 83): continue
        rc = cell_of(code)
        try: ch = bytes([code >> 8, code & 255]).decode('cp932')
        except UnicodeDecodeError: continue
        if code == 0x81A7: ch = '\u00a9'
        sheet.paste(glyph(big, ch, False), (rc[1] * CELL, rc[0] * CELL))
        used.add(rc)
    # ASCII in the kana cells, with advances
    adv = {}
    for o in range(ASCII_FIRST, 0x7F):
        ch = chr(o); code = ascii_code(ch); rc = cell_of(code)
        assert rc not in used, (ch, rc)
        sheet.paste(glyph(asc, ch, True), (rc[1] * CELL, rc[0] * CELL))
        adv[o] = max(4, round(asc.getlength(ch) / 4) + 1)
    adv[0x20] = max(4, round(asc.getlength(' ') / 4) + 1)
    os.makedirs(a.outdir, exist_ok=True)
    write_pvr(sheet, os.path.join(a.outdir, 'M_FONT.PVR'))
    # The Snack Hunter mini-game loads its own copy, PAZZUL_DATA/M_FONT.PVR: same layout,
    # so it gets the same English font.
    for extra in ('PAZZUL_DATA',):
        d = os.path.join(os.path.dirname(os.path.abspath(a.outdir)), extra)
        os.makedirs(d, exist_ok=True)
        write_pvr(sheet, os.path.join(d, 'M_FONT.PVR'))
    prev = Image.new('RGBA', sheet.size, (40, 60, 120, 255)); prev.alpha_composite(sheet)
    prev.convert('RGB').save(os.path.join(a.outdir, 'm_font_en_preview.png'))
    lines = ['/* Generated by tools/art/make_font_en.py - do not edit. English font (README §7.2):',
             ' * for ASCII 0x20-0x7E, the Shift-JIS code of the cell holding the glyph in the',
             ' * English M_FONT.PVR (0 = none) and its advance in font pixels (cell = 32). */',
             '#include "font_en.h"', '', 'const unsigned short g_font_en_code[95] = {']
    lines.append(',\n'.join('    ' + ', '.join('0x%04X' % (0 if o == 0x20 else ascii_code(chr(o))) for o in range(r, min(r + 8, 0x7F))) for r in range(0x20, 0x7F, 8)))
    lines += ['};', 'const unsigned char g_font_en_adv[95] = {']
    lines.append(',\n'.join('    ' + ', '.join('%2d' % adv[o] for o in range(r, min(r + 16, 0x7F))) for r in range(0x20, 0x7F, 16)))
    lines += ['};', '']
    open(a.c, 'w').write('\n'.join(lines))
    print('wrote', os.path.join(a.outdir, 'M_FONT.PVR'), 'and', a.c)

if __name__ == '__main__':
    main()
