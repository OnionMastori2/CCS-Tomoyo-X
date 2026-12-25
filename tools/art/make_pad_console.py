#!/usr/bin/env python3
"""Build COMMON/PAD.PVR with the Xbox console in place of the controller icon.

Drawn like the game's other save-screen sprites (and our black Duke / memory unit
icons): flat fills from a small palette, each part stamped with a 1-px black outline.
The shape follows art/reference/xbox_console.png (3/4 view from the front: top face
with the raised X and the green jewel, front face with the four controller ports).
The right half is the inactive copy, washed out like the black Duke's.

The memory card select screen shows this one icon for the save device
(sdk/xbox_menu.c).

Usage: make_pad_console.py [-o OUTDIR]
Writes <outdir>/pad_console.png (preview) and <outdir>/PAD.PVR (ARGB1555 256x128).
"""
import argparse, os, sys
from PIL import Image
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from make_pad_duke import W, H, OX, OY, BOX_W, BOX_H, Canvas, dim, to_pvr

DEEP, MID, BODY, LIGHT = (16,)*3, (41,)*3, (74,)*3, (132,)*3
RIDGE = (100,)*3
GREEN, GREEN_DK = (0, 255, 0), (0, 132, 0)
IW, IH = 86, 60                       # icon size inside the original pad's 91x80 box

def draw_console(cv, ox, inactive):
    x0 = OX + ox + (BOX_W - IW) // 2
    y0 = OY + (BOX_H - IH) // 2
    P = lambda pts: [(x0 + x, y0 + y) for x, y in pts]
    col = (lambda c: dim(c, True)) if inactive else (lambda c: c)
    sh = lambda fn, c, outline=True: cv.shape(fn, col(c)) if outline else cv.shape(fn, col(c), outline=None)
    # body: top face, then the front face below it
    sh(lambda d: d.polygon(P([(12, 1), (74, 1), (85, 36), (1, 36)]), fill=1), RIDGE)
    sh(lambda d: d.polygon(P([(1, 36), (85, 36), (85, 41), (82, 57), (4, 57), (1, 41)]), fill=1), MID)
    # the recesses between the arms of the raised X (left/right vents, back notch)
    sh(lambda d: d.polygon(P([(9, 7), (30, 19), (5, 31)]), fill=1), BODY)
    sh(lambda d: d.polygon(P([(77, 7), (56, 19), (81, 31)]), fill=1), BODY)
    sh(lambda d: d.polygon(P([(34, 1), (52, 1), (43, 5)]), fill=1), BODY)
    for k in range(3):     # vent lines
        sh(lambda d, k=k: d.line(P([(10 + 3 * k, 13 + 2 * k), (10 + 3 * k, 25 - 2 * k)]), fill=1), DEEP, False)
        sh(lambda d, k=k: d.line(P([(76 - 3 * k, 13 + 2 * k), (76 - 3 * k, 25 - 2 * k)]), fill=1), DEEP, False)
    # front bump where the X's lower arms meet
    sh(lambda d: d.polygon(P([(43, 27), (56, 36), (33 - 3, 36)]), fill=1), BODY)
    sh(lambda d: d.polygon(P([(31, 36), (55, 36), (53, 56), (33, 56)]), fill=1), BODY)
    # jewel: dark ring, green centre
    sh(lambda d: d.ellipse(P([(33, 8), (53, 19)]), fill=1), GREEN_DK)
    sh(lambda d: d.ellipse(P([(36, 10), (50, 17)]), fill=1), GREEN, False)
    # front: the dark band, controller ports (2 each side) and the eject button
    sh(lambda d: d.rectangle(P([(3, 41), (83, 42)]), fill=1), DEEP, False)
    for px in (8, 17, 61, 70):
        sh(lambda d, px=px: d.ellipse(P([(px, 46), (px + 7, 51)]), fill=1), DEEP)
    sh(lambda d: d.ellipse(P([(40, 45), (46, 50)]), fill=1), LIGHT)

if __name__ == '__main__':
    ap = argparse.ArgumentParser()
    ap.add_argument('-o', '--outdir', default='.')
    a = ap.parse_args()
    cv = Canvas()
    draw_console(cv, 0, False)
    draw_console(cv, 128, True)
    os.makedirs(a.outdir, exist_ok=True)
    cv.img.save(os.path.join(a.outdir, 'pad_console.png'))
    open(os.path.join(a.outdir, 'PAD.PVR'), 'wb').write(to_pvr(cv.img))
    print('wrote', os.path.join(a.outdir, 'PAD.PVR'))
