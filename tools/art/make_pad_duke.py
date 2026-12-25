#!/usr/bin/env python3
"""Draw the Xbox "Duke" controller icon in the style of the game's COMMON/PAD.PVR
(flat fills, 1-px black outline; second copy dimmed for the inactive state).

The silhouette and part positions are traced from art/reference/duke_controller.png,
scaled to the original icon's 91-px width.

Usage: make_pad_duke.py [--white] [--ref PATH] [-o OUTDIR]
Writes <outdir>/pad_duke.png (preview) and <outdir>/PAD.PVR
(GBIX 7, ARGB1555 rectangle 256x128): a drop-in override (README §5.6.1).
"""
import argparse, os, struct
from PIL import Image, ImageDraw

W, H = 256, 128
OX, OY = 19, 8                 # top-left of the original's first pad
BOX_W, BOX_H = 91, 80          # original pad footprint
REF_BBOX = (63, 86, 687, 564)  # body extent in the reference render
OUTLINE = (0, 0, 0)
GREEN, RED, BLUE, YELLOW = (0, 255, 0), (255, 0, 0), (0, 132, 255), (255, 255, 0)

def dim(c, dark=False):
    """Inactive copy. White art uses the original's palette shift (c -> 41 + 0.52c).
    Black art is washed out toward mid-grey instead, since darkening it would
    leave it looking almost unchanged."""
    if dark:
        return tuple(round(v * 0.45 + 120 * 0.55) for v in c)
    return tuple(round(41 + v * 132 / 255) for v in c)

def palette(dark):
    if dark:   # black Duke: body dark grey so the black outline still reads
        return dict(body=(74,)*3, light=(132,)*3, mid=(41,)*3, deep=(16,)*3)
    return dict(body=(255,)*3, light=(198,)*3, mid=(132,)*3, deep=(74,)*3)

S = BOX_W / (REF_BBOX[2] - REF_BBOX[0])
BODY_H = round((REF_BBOX[3] - REF_BBOX[1]) * S)
TOP = OY + (BOX_H - BODY_H) // 2

def at(ox, x, y):              # reference-render coords -> texture coords
    return OX + ox + (x - REF_BBOX[0]) * S, TOP + (y - REF_BBOX[1]) * S

def silhouette(ref_path):
    im = Image.open(ref_path).convert('RGBA')
    m = Image.new('L', im.size, 0)
    src, dst = im.load(), m.load()
    for y in range(im.height):
        for x in range(im.width):
            r, g, b, a = src[x, y]
            if a > 128 and not (r > 235 and g > 235 and b > 235):
                dst[x, y] = 255
    m = m.crop(REF_BBOX).resize((BOX_W, BODY_H), Image.BOX)
    return m.point(lambda v: 255 if v >= 128 else 0).convert('1')

class Canvas:
    def __init__(self):
        self.img = Image.new('RGBA', (W, H), (0, 0, 0, 0))
    def stamp(self, mask, fill, outline=OUTLINE):
        px, out = mask.load(), self.img.load()
        for y in range(H):
            for x in range(W):
                if not px[x, y]:
                    continue
                edge = any(not (0 <= x+dx < W and 0 <= y+dy < H and px[x+dx, y+dy])
                           for dx, dy in ((1,0),(-1,0),(0,1),(0,-1)))
                out[x, y] = (outline if edge and outline else fill) + (255,)
    def shape(self, fn, fill, outline=OUTLINE):
        m = Image.new('1', (W, H), 0)
        fn(ImageDraw.Draw(m))
        self.stamp(m, fill, outline)

def disc(ox, x, y, r):         # r in texture pixels
    cx, cy = at(ox, x, y)
    cx, cy = round(cx), round(cy)
    return [cx - r, cy - r, cx + r, cy + r]

def draw_pad(cv, sil, ox, inactive, pal):
    dark = pal['body'][0] < 128
    c = (lambda v: dim(v, dark)) if inactive else (lambda v: v)
    m = Image.new('1', (W, H), 0); m.paste(sil, (OX + ox, TOP)); cv.stamp(m, c(pal['body']))
    # centre jewel: bezel, dark dome, green X
    cv.shape(lambda g: g.ellipse(disc(ox, 370, 262, 14), fill=1), c(pal['light']))
    cv.shape(lambda g: g.ellipse(disc(ox, 370, 262, 11), fill=1), c(pal['deep']))
    jx, jy = (round(v) for v in at(ox, 370, 262))
    def xlogo(g):
        g.line([(jx-5, jy-5), (jx+5, jy+5)], fill=1, width=2)
        g.line([(jx+5, jy-5), (jx-5, jy+5)], fill=1, width=2)
    cv.shape(xlogo, c(GREEN), outline=None)
    # left stick (upper left): dark well + light cap
    cv.shape(lambda g: g.ellipse(disc(ox, 195, 225, 6), fill=1), c(pal['mid']))
    cv.shape(lambda g: g.ellipse(disc(ox, 195, 225, 3), fill=1), c(pal['light']))
    # d-pad (lower left): round disc with a cross
    cv.shape(lambda g: g.ellipse(disc(ox, 232, 375, 8), fill=1), c(pal['light']))
    dx, dy = (round(v) for v in at(ox, 232, 375))
    def cross(g):
        g.rectangle([dx-1, dy-5, dx+1, dy+5], fill=1)
        g.rectangle([dx-5, dy-1, dx+5, dy+1], fill=1)
    cv.shape(cross, c(pal['mid']), outline=None)
    # right stick (lower right)
    cv.shape(lambda g: g.ellipse(disc(ox, 515, 392, 6), fill=1), c(pal['mid']))
    cv.shape(lambda g: g.ellipse(disc(ox, 515, 392, 3), fill=1), c(pal['light']))
    # BACK / START
    for bx in (335, 418):
        x, y = (round(v) for v in at(ox, bx, 415))
        cv.shape(lambda g, x=x, y=y: g.ellipse([x-2, y-1, x+2, y+1], fill=1), c(pal['deep']))
    # face buttons (white, black, Y, B, X, A), slightly oval like the real ones
    for bx, by, col in ((525,170,(255,)*3),(578,192,(41,)*3),
                        (508,222,YELLOW),(565,240,RED),(512,290,BLUE),(568,308,GREEN)):
        x, y = (round(v) for v in at(ox, bx, by))
        r = 2 if by < 200 else 3
        cv.shape(lambda g, x=x, y=y, r=r: g.ellipse([x-r, y-r-1, x+r, y+r], fill=1), c(col))

def to_pvr(img, gbix=7):
    data = bytearray()
    for y in range(H):
        for x in range(W):
            r, g, b, a = img.getpixel((x, y))
            data += struct.pack('<H', (0x8000 if a >= 128 else 0) | (r >> 3) << 10 | (g >> 3) << 5 | b >> 3)
    hdr = b'GBIX' + struct.pack('<III', 8, gbix, 0) + b'PVRT' + \
          struct.pack('<IBBHHH', len(data) + 8, 0, 9, 0, W, H)
    return hdr + bytes(data)

if __name__ == '__main__':
    here = os.path.dirname(os.path.abspath(__file__))
    ap = argparse.ArgumentParser()
    ap.add_argument('--white', action='store_true', help='game-style white body instead of the black Duke')
    ap.add_argument('--ref', default=os.path.join(here, '..', '..', 'art', 'reference', 'duke_controller.png'))
    ap.add_argument('-o', '--outdir', default='.')
    a = ap.parse_args()
    sil, pal = silhouette(a.ref), palette(not a.white)
    cv = Canvas()
    draw_pad(cv, sil, 0, False, pal)
    draw_pad(cv, sil, 128, True, pal)
    os.makedirs(a.outdir, exist_ok=True)
    cv.img.save(os.path.join(a.outdir, 'pad_duke.png'))
    open(os.path.join(a.outdir, 'PAD.PVR'), 'wb').write(to_pvr(cv.img))
    print('wrote', os.path.join(a.outdir, 'PAD.PVR'))
