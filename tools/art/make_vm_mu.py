#!/usr/bin/env python3
"""Draw the Xbox Memory Unit icon in the style of the game's COMMON/VM.PVR (the VMU icon).

VM.PVR is 128x64 ARGB4444 (rectangle, GBIX 0x0A): an active copy at x=1..47 and an
inactive copy at x=65..111. Edges are soft: a black outline at alpha 221 with an
alpha-34 halo outside it. This keeps that treatment and the black-art inactive wash
used for the controller (README §5.6.1).

Usage: make_vm_mu.py [-o OUTDIR]  ->  <outdir>/VM.PVR, <outdir>/vm_mu.png
"""
import argparse, os, struct
from PIL import Image, ImageDraw

W, H, CW = 128, 64, 47            # texture size, width of one icon copy
COPIES = (1, 65)                  # x of each copy (active, inactive)
BODY, LIGHT, MID, DEEP = (68,)*3, (119,)*3, (51,)*3, (17,)*3
OUTLINE = (0, 0, 0)

def wash(c):                      # inactive copy for black art
    return tuple(round(v * 0.45 + 120 * 0.55) for v in c)

class Canvas:
    def __init__(self):
        self.img = Image.new('RGBA', (W, H), (0, 0, 0, 0))
    def stamp(self, mask, fill, outline=None, soft=False):
        px, out = mask.load(), self.img.load()
        n4 = ((1,0),(-1,0),(0,1),(0,-1))
        inside = lambda x, y: 0 <= x < W and 0 <= y < H and px[x, y]
        for y in range(H):
            for x in range(W):
                if px[x, y]:
                    edge = any(not inside(x+dx, y+dy) for dx, dy in n4)
                    if edge and outline:
                        out[x, y] = outline + ((221,) if soft else (255,))
                    else:
                        out[x, y] = fill + (255,)
                elif soft and any(inside(x+dx, y+dy) for dx, dy in n4):
                    out[x, y] = (0, 0, 0, 34)
    def shape(self, fn, fill, outline=None, soft=False):
        m = Image.new('1', (W, H), 0)
        fn(ImageDraw.Draw(m))
        self.stamp(m, fill, outline, soft)

def draw_mu(cv, x0, inactive):
    c = wash if inactive else (lambda v: v)
    L = lambda x: x0 + x          # local x -> texture x
    # silhouette: rounded cap over a straight body, connector tab at the bottom
    def body(g):
        g.rounded_rectangle([L(1), 1, L(45), 22], radius=8, fill=1)   # domed cap
        g.rectangle([L(3), 10, L(43), 56], fill=1)                     # body
        g.rectangle([L(16), 56, L(30), 62], fill=1)                    # connector
    cv.shape(body, c(BODY), OUTLINE, soft=True)
    # highlight along the top of the cap
    cv.shape(lambda g: g.arc([L(4), 2, L(42), 16], 200, 340, fill=1), c(LIGHT))
    # three grip grooves on each side of the cap
    def grooves(g):
        for y in (14, 17, 20):
            g.line([(L(2), y), (L(6), y)], fill=1)
            g.line([(L(40), y), (L(44), y)], fill=1)
    cv.shape(grooves, c(DEEP))
    # seam where the cap meets the body
    cv.shape(lambda g: g.line([(L(4), 25), (L(42), 25)], fill=1), c(MID))
    cv.shape(lambda g: g.line([(L(4), 26), (L(42), 26)], fill=1), c(LIGHT))
    # recessed label window
    cv.shape(lambda g: g.rectangle([L(8), 31, L(38), 52], fill=1), c(DEEP), c(MID))
    cv.shape(lambda g: g.line([(L(9), 32), (L(37), 32)], fill=1), c(MID))
    # connector edge
    cv.shape(lambda g: g.rectangle([L(18), 58, L(28), 61], fill=1), c(MID))

def to_pvr(img, gbix=0x0A):
    data = bytearray()
    for y in range(H):
        for x in range(W):
            r, g, b, a = img.getpixel((x, y))
            data += struct.pack('<H', (a >> 4) << 12 | (r >> 4) << 8 | (g >> 4) << 4 | b >> 4)
    return (b'GBIX' + struct.pack('<III', 8, gbix, 0) + b'PVRT' +
            struct.pack('<IBBHHH', len(data) + 8, 2, 9, 0, W, H) + bytes(data))

if __name__ == '__main__':
    ap = argparse.ArgumentParser()
    ap.add_argument('-o', '--outdir', default='.')
    a = ap.parse_args()
    cv = Canvas()
    draw_mu(cv, COPIES[0], False)
    draw_mu(cv, COPIES[1], True)
    os.makedirs(a.outdir, exist_ok=True)
    cv.img.save(os.path.join(a.outdir, 'vm_mu.png'))
    open(os.path.join(a.outdir, 'VM.PVR'), 'wb').write(to_pvr(cv.img))
    print('wrote', os.path.join(a.outdir, 'VM.PVR'))
