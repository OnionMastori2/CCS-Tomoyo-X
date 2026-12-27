#!/usr/bin/env python3
"""English versions of the game's textures with Japanese text baked in (README §7.2).

Reads each original from the extracted disc, removes its Japanese text, draws the
English in a matching style and writes it, same size and format, to
Media/data/xbox/en/<DIR>/<NAME>.PVR, where the PVM splice (sdk/gdfs.c) and the loose-file
override pick it up when the text is English. The outputs are derived from the game's
art, so they are not committed (.gitignore): run this after extracting the disc.

Usage: make_tex_en.py <disc dir> [-o Media/data/xbox/en] [--font FONT.ttf] [--only NAME]
       (--font: M PLUS Rounded 1c, the English game font's; the Black/ExtraBold weights
        are looked up next to it)
"""
import argparse, os, sys
from collections import Counter
from PIL import Image, ImageDraw, ImageFont, ImageFilter
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import pvrtex

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
FONTS = {}

def font(weight, size):
    key = (weight, size)
    if key not in FONTS:
        FONTS[key] = ImageFont.truetype(os.path.join(FONT_DIR, 'MPLUSRounded1c-%s.ttf' % weight), size)
    return FONTS[key]

def text_img(text, weight, size, fill, stroke=0, stroke_fill=None, shadow=None, spacing=0):
    """Text on a transparent image, cropped; multi-line with '\\n' (centred)."""
    f = font(weight, size)
    pad = stroke + 8 + (max(abs(shadow[0]), abs(shadow[1])) if shadow else 0)
    d0 = ImageDraw.Draw(Image.new('RGBA', (1, 1)))
    bb = d0.multiline_textbbox((0, 0), text, font=f, stroke_width=stroke, align='center', spacing=spacing)
    w, h = bb[2] - bb[0] + 2 * pad, bb[3] - bb[1] + 2 * pad
    im = Image.new('RGBA', (w, h), (0, 0, 0, 0))
    d = ImageDraw.Draw(im)
    org = (pad - bb[0], pad - bb[1])
    if shadow:
        d.multiline_text((org[0] + shadow[0], org[1] + shadow[1]), text, font=f, fill=shadow[2],
                         stroke_width=stroke, stroke_fill=shadow[2], align='center', spacing=spacing)
    d.multiline_text(org, text, font=f, fill=fill, stroke_width=stroke, stroke_fill=stroke_fill, align='center', spacing=spacing)
    return im.crop(im.getbbox())

def fit(make, box_w, box_h, size, min_size=7):
    """make(size) -> image; the largest size that fits, squeezed sideways below min_size."""
    while size > min_size:
        im = make(size)
        if im.width <= box_w and im.height <= box_h:
            return im
        size -= 1
    im = make(min_size)
    return im.resize((min(im.width, box_w), min(im.height, box_h)), Image.LANCZOS)

def paste_center(img, t, box):
    x0, y0, x1, y1 = box
    img.alpha_composite(t, (x0 + (x1 - x0 + 1 - t.width) // 2, y0 + (y1 - y0 + 1 - t.height) // 2))

def dist(a, b):
    return sum((p - q) ** 2 for p, q in zip(a[:3], b[:3])) ** 0.5

def erase_box(img, box, inset=3, thresh=70, fill=None):
    """Paint over everything in the box that isn't its background colour; returns
    (background, text colour, outline colour) as seen in what was painted over."""
    x0, y0, x1, y1 = box
    px = img.load()
    cols = [px[x, y] for y in range(y0 + inset, y1 - inset + 1) for x in range(x0 + inset, x1 - inset + 1) if px[x, y][3] > 200]
    bg = fill or Counter(cols).most_common(1)[0][0]
    gone = Counter()
    for y in range(y0 + inset, y1 - inset + 1):
        for x in range(x0 + inset, x1 - inset + 1):
            if px[x, y][3] > 40 and dist(px[x, y], bg) > thresh:
                gone[px[x, y]] += 1
                px[x, y] = bg
    if not gone:
        return bg, (40, 40, 60, 255), None
    top = [c for c, _ in gone.most_common(6)]
    text = top[0]
    other = max(top, key=lambda c: dist(c, text))
    return bg, text, (other if dist(other, text) > 90 else None)

# ---------------------------------------------------------------------------
# Filming HUD: label pills the game strings together, in Japanese word order:
# [Sakura][&][Thunder][in][side][view][Film it!]  (さくら と サンダー を よこ から とるんや!)
GMP_BOXES = [  # (x0, y0, x1, y1), English, English in the special stage (if different)
    ((1, 49, 60, 72), 'Sakura', None),
    ((63, 49, 114, 72), 'Me', None),                 # ワイ: Kero
    ((117, 49, 200, 72), 'Thunder', 'Sunfish'),      # サンダー / マンボウ
    ((203, 49, 254, 72), 'side', None),
    ((1, 75, 92, 98), 'Watery', 'Penguin'),          # ウォーティ / ペンギン
    ((95, 75, 178, 98), 'close-up', None),
    ((181, 75, 248, 98), 'Fly', 'Turtle'),           # フライ / カメ
    ((1, 101, 172, 124), "There's a Secret!", None),
    ((175, 101, 234, 124), 'back', None),
    ((1, 153, 52, 176), 'front', None),
    ((1, 179, 20, 198), '&', None),                  # と
    ((23, 179, 42, 198), 'in', None),                # を
    ((45, 179, 80, 198), 'view', None),              # から
    ((1, 201, 76, 220), 'Film it!', None),           # とるんや!
]
GMP_BURSTS = [((91, 127, 254, 167), 'Failed...'), ((91, 170, 254, 210), 'Success!!')]

def hud_sheet(img, special):
    for box, en, en_ss in GMP_BOXES:
        x0, y0, x1, y1 = box
        bg, col, outl = erase_box(img, box, inset=3)
        label = en_ss if special and en_ss else en
        t = fit(lambda s: text_img(label, 'ExtraBold', s, col, 1 if outl else 0, outl), x1 - x0 - 6, y1 - y0 - 3, 18)
        paste_center(img, t, box)
    for box, en in GMP_BURSTS:
        x0, y0, x1, y1 = box
        inner = (x0 + 20, y0 + 9, x1 - 16, y1 - 9)
        bg, col, outl = erase_box(img, inner, inset=0, thresh=60)
        t = fit(lambda s: text_img(en, 'Black', s, col, 2 if outl else 0, outl), inner[2] - inner[0], inner[3] - inner[1] + 6, 26)
        paste_center(img, t, inner)

def edit_sheet(img):
    """Playback labels (white, right column): さいせい まきもどし ていし ぽーず."""
    px = img.load()
    rows = [y for y in range(img.height) if any(px[x, y][3] > 60 for x in range(192, 256))]
    bands, start = [], None
    for y in range(img.height + 1):
        on = y in rows
        if on and start is None: start = y
        if not on and start is not None: bands.append((start, y - 1)); start = None
    labels = ['Play', 'Rewind', 'Stop', 'Pause']
    bands = [b for b in bands if b[1] - b[0] >= 5][:4]
    col = (255, 255, 255, 255)                     # white, like the originals
    for (y0, y1), en in zip(bands, labels):
        for y in range(y0, y1 + 1):
            for x in range(192, 256): px[x, y] = (0, 0, 0, 0)
        t = fit(lambda s: text_img(en, 'ExtraBold', s, col, 1, (0, 0, 0, 255)), 62, y1 - y0 + 3, 14)
        img.alpha_composite(t, (194, y0 + (y1 - y0 + 1 - t.height) // 2))

def gamedisp_sheet(img):
    """録画 (recording) under the counter digits -> REC, in its red."""
    px = img.load()
    pts = [(x, y) for y in range(44, 100) for x in range(0, 125)
           if px[x, y][3] > 120 and px[x, y][0] > 200 and px[x, y][1] < 70 and px[x, y][2] < 70]
    if not pts:
        return
    x0, y0 = min(p[0] for p in pts), min(p[1] for p in pts)
    x1, y1 = max(p[0] for p in pts), max(p[1] for p in pts)
    col = Counter(px[p] for p in pts).most_common(1)[0][0]
    for y in range(y0, y1 + 1):
        for x in range(x0, x1 + 1):
            if px[x, y][0] > 150 and px[x, y][1] < 110: px[x, y] = (0, 0, 0, 0)    # the red strokes only
    t = fit(lambda s: text_img('REC', 'Black', s, col), x1 - x0 + 1, y1 - y0 + 1, 48)
    paste_center(img, t, (x0, y0, x1, y1))

def pill_only(img, en):
    """A whole-texture label pill (ゆきうさぎ)."""
    bbox = img.getbbox()
    bg, col, outl = erase_box(img, bbox, inset=3)
    t = fit(lambda s: text_img(en, 'ExtraBold', s, col, 1 if outl else 0, outl), bbox[2] - bbox[0] - 8, bbox[3] - bbox[1] - 4, 18)
    paste_center(img, t, (bbox[0], bbox[1], bbox[2] - 1, bbox[3] - 1))

# ---------------------------------------------------------------------------
def notice_text(img):
    """だいどうじコーポレーションからの / おねがい: blue, white outline, tilted."""
    px = img.load()
    cols = Counter(px[x, y] for y in range(img.height) for x in range(img.width) if px[x, y][3] > 200)
    blue = max((c for c, _ in cols.most_common(12)), key=lambda c: c[2] - c[0])
    out = Image.new('RGBA', img.size, (0, 0, 0, 0))
    a = text_img('From the Daidouji Corporation', 'Black', 15, blue, 2, (255, 255, 255, 255))
    b = text_img('A Request', 'Black', 22, blue, 3, (255, 255, 255, 255))
    blk = Image.new('RGBA', (max(a.width, b.width), a.height + b.height), (0, 0, 0, 0))
    blk.alpha_composite(a, ((blk.width - a.width) // 2, 0)); blk.alpha_composite(b, ((blk.width - b.width) // 2, a.height))
    blk = blk.rotate(5, resample=Image.BICUBIC, expand=True)
    if blk.width > img.width - 4 or blk.height > img.height - 2:
        blk.thumbnail((img.width - 4, img.height - 2), Image.LANCZOS)
    paste_center(out, blk, (0, 0, img.width - 1, img.height - 1))
    return out

def title_start(img):
    """The title screen's speech bubble: スタートボタンをおしてください。"""
    px = img.load()
    bbox = img.getbbox()
    white = (255, 255, 255, 255)
    # the bubble's inside: white; text pixels are the dark ones well inside its outline
    xs = [x for x in range(bbox[0], bbox[2]) if px[x, (bbox[1] + bbox[3]) // 2][:3] == (255, 255, 255)]
    x0, x1 = min(xs), max(xs)
    ys = [y for y in range(bbox[1], bbox[3]) if px[(x0 + x1) // 2, y][:3] == (255, 255, 255)]
    y0, y1 = min(ys), max(ys)
    col = (0, 0, 0, 255)
    dark = Counter()
    for y in range(y0 + 2, y1 - 1):
        for x in range(x0 + 6, x1 - 5):
            if px[x, y][3] > 0 and px[x, y][:3] != (255, 255, 255):
                dark[px[x, y]] += 1; px[x, y] = white
    if dark: col = dark.most_common(1)[0][0]
    t = fit(lambda s: text_img('Please press the START button.', 'ExtraBold', s, col), x1 - x0 - 16, y1 - y0 - 4, 30)
    paste_center(img, t, (x0, y0, x1, y1))

def logo_ccs(img):
    """カードキャプターさくら -> the English logo (art/reference/ccs_logo_en.png)."""
    logo = Image.open(os.path.join(ROOT, 'art', 'reference', 'ccs_logo_en.png')).convert('RGBA')
    logo = logo.crop(logo.getbbox())
    out = Image.new('RGBA', img.size, (0, 0, 0, 0))
    lg = logo.copy(); lg.thumbnail((img.width - 8, img.height - 6), Image.LANCZOS)
    paste_center(out, lg, (0, 0, img.width - 1, img.height - 1))
    return out

def subtitle_img(size):
    """知世のビデオ大作戦 -> Tomoyo's Video Plan: pink, white outline, yellow shadow."""
    return text_img("Tomoyo's Video Plan", 'Black', size, (238, 102, 153, 255), max(2, size // 9),
                    (255, 255, 255, 255), shadow=(size // 14 + 1, size // 14 + 1, (255, 221, 51, 255)))

def logo_tomoyo(img):
    out = Image.new('RGBA', img.size, (0, 0, 0, 0))
    t = fit(subtitle_img, img.width - 10, img.height - 10, 72)
    paste_center(out, t, (0, 0, img.width - 1, img.height - 1))
    return out

def logo_capture(img, ccs, tomoyo):
    """The small logo with the credit lines: new logo and subtitle above the credits."""
    px = img.load()
    # the credit lines (bottom right) are the rows below the last one with anything left of x=280
    left = [y for y in range(img.height) if any(px[x, y][3] > 60 for x in range(0, 280))]
    credit_top = (max(left) + 2) if left else img.height // 2
    out = img.copy()
    for y in range(credit_top):
        for x in range(img.width): out.putpixel((x, y), (0, 0, 0, 0))
    top = Image.new('RGBA', (img.width, credit_top - 2), (0, 0, 0, 0))
    a = ccs.crop(ccs.getbbox()); b = tomoyo.crop(tomoyo.getbbox())
    h = credit_top - 4
    sa = min(1.0, (h * 0.5) / a.height, (img.width * 0.7) / a.width)
    a = a.resize((max(1, int(a.width * sa)), max(1, int(a.height * sa))), Image.LANCZOS)
    sb = min(1.0, (h - a.height) / b.height, (img.width * 0.8) / b.width)
    b = b.resize((max(1, int(b.width * sb)), max(1, int(b.height * sb))), Image.LANCZOS)
    cx = img.width // 2 - 40                       # the original sits left of centre
    top.alpha_composite(a, (max(0, cx - a.width // 2), 0))
    top.alpha_composite(b, (max(0, cx - b.width // 2), a.height))
    out.alpha_composite(top, (0, 1))
    return out

STAGE_TITLES = {1: 'Sakura and the Mysterious Magic Book', 2: "Sakura's Heart-Pounding First Date", 3: "Sakura's Rival Appears!"}

def stage_title_strip(img, n):
    """K_ST_TITLEn: the title line on its own (white, dark outline)."""
    out = Image.new('RGBA', img.size, (0, 0, 0, 0))
    t = fit(lambda s: text_img(STAGE_TITLES[n], 'ExtraBold', s, (255, 255, 255, 255), 2, (16, 16, 40, 255)), img.width - 2, img.height - 2, 24)
    paste_center(out, t, (0, 0, img.width - 1, img.height - 1))
    return out

def inpaint(img, mask_fn, box):
    """Fill the masked pixels of box from their surroundings (OpenCV Telea)."""
    import numpy as np, cv2
    x0, y0, x1, y1 = box
    rgb = np.array(img.convert('RGB'))
    mask = np.zeros(rgb.shape[:2], np.uint8)
    px = img.load()
    for y in range(y0, y1 + 1):
        for x in range(x0, x1 + 1):
            if mask_fn(px[x, y]): mask[y, x] = 255
    mask = cv2.dilate(mask, np.ones((3, 3), np.uint8))
    out = cv2.inpaint(rgb, mask, 5, cv2.INPAINT_TELEA)
    res = Image.fromarray(out).convert('RGBA')
    res.putalpha(img.getchannel('A'))
    return res

def intro_title(img, n):
    """INTRO/STAGEn: the title over the magic circle (VQ). The text (light fill, dark
    outline) is found as what stands out from a median of its surroundings."""
    import numpy as np, cv2
    rgb = np.array(img.convert('RGB'))
    g = cv2.cvtColor(rgb, cv2.COLOR_RGB2GRAY).astype(np.int16)
    bgm = cv2.medianBlur(cv2.cvtColor(rgb, cv2.COLOR_RGB2GRAY), 21).astype(np.int16)
    diff = np.abs(g - bgm)
    rows = [y for y in range(40, 150) if (diff[y, 16:240] > 45).sum() > 8]
    y0, y1 = min(rows) - 3, max(rows) + 3
    mask = np.zeros(g.shape, np.uint8)
    mask[y0:y1 + 1, 10:246][diff[y0:y1 + 1, 10:246] > 28] = 255
    mask = cv2.dilate(mask, np.ones((3, 3), np.uint8))
    clean = Image.fromarray(cv2.inpaint(rgb, mask, 6, cv2.INPAINT_TELEA)).convert('RGBA')
    clean.putalpha(img.getchannel('A'))
    t = fit(lambda s: text_img(STAGE_TITLES[n], 'ExtraBold', s, (255, 255, 255, 255), 2, (16, 16, 40, 255)), 236, max(y1 - y0 + 8, 28), 24)
    paste_center(clean, t, (10, (y0 + y1) // 2 - 14, 245, (y0 + y1) // 2 + 14))
    return clean

def omakase(img):
    """RESULT/OMAKASE: ケロちゃんにおまかせ! on the ribbon (VQ)."""
    px = img.load()
    box = (40, 140, 220, 205)
    red = lambda p: p[0] > 150 and p[1] < 110 and p[2] < 140
    pts = [(x, y) for y in range(box[1], box[3]) for x in range(box[0], box[2]) if red(px[x, y])]
    if not pts:
        return img
    x0, y0 = min(p[0] for p in pts), min(p[1] for p in pts)
    x1, y1 = max(p[0] for p in pts), max(p[1] for p in pts)
    col = Counter(px[p] for p in pts).most_common(1)[0][0]
    clean = inpaint(img, red, (x0, y0, x1, y1))
    t = fit(lambda s: text_img('Leave it to Kero-chan!', 'Black', s, col), x1 - x0, y1 - y0 + 4, 26)
    t = t.rotate(-6, resample=Image.BICUBIC, expand=True)
    paste_center(clean, t, (x0, y0, x1, y1))
    return clean

# ---------------------------------------------------------------------------
STAGE_DIRS = ['STAGE1_1', 'STAGE1_2', 'STAGE3_1', 'STAGE3_2', 'STAGE4_1', 'STAGE4_2', 'STAGES_1', 'STAGES_2']

def jobs(disc):
    j = []
    for d in STAGE_DIRS:
        ss = d.startswith('STAGES')
        j.append((d + '/M_GMPDISP' + ('SS' if ss else ''), lambda im, ss=ss: (hud_sheet(im, ss), im)[1]))
        j.append((d + '/M_EDIT', lambda im: (edit_sheet(im), im)[1]))
        j.append((d + '/M_GAMEDISP', lambda im: (gamedisp_sheet(im), im)[1]))
    for d in ('STAGES_1', 'STAGES_2'):
        j.append((d + '/M_GDSP_SSAPENDIX', lambda im: (pill_only(im, 'Snow bunny'), im)[1]))
    j.append(('NOTICE/M_NOTICETEXT', notice_text))
    j.append(('MAIN_TITLE/K_TITLE_START', lambda im: (title_start(im), im)[1]))
    j.append(('MAIN_TITLE/K_TITLE_CCS', logo_ccs))
    j.append(('MAIN_TITLE/K_TITLE_TOMOYO', logo_tomoyo))
    for n in (1, 2, 3):
        j.append(('STAGE_TITLE/K_ST_TITLE%d' % n, lambda im, n=n: stage_title_strip(im, n)))
        j.append(('INTRO/STAGE%d' % n, lambda im, n=n: intro_title(im, n)))
    j.append(('RESULT/OMAKASE', omakase))
    return j

def main():
    global FONT_DIR
    ap = argparse.ArgumentParser()
    ap.add_argument('disc')
    ap.add_argument('-o', '--outdir', default=os.path.join(ROOT, 'Media', 'data', 'xbox', 'en'))
    ap.add_argument('--font', default=os.path.expanduser('~/work/fonts/gf/ofl/mplusrounded1c/MPLUSRounded1c-ExtraBold.ttf'))
    ap.add_argument('--only')
    ap.add_argument('--preview', help='also write PNGs here')
    a = ap.parse_args()
    FONT_DIR = os.path.dirname(a.font)
    made = {}
    for rel, fn in jobs(a.disc):
        if a.only and a.only not in rel:
            if 'K_TITLE_CAPTURE' not in (a.only or ''): continue
        src = os.path.join(a.disc, rel + '.PVR')
        raw = open(src, 'rb').read()
        orig, info = pvrtex.decode(raw)
        new = fn(orig.copy())
        made[rel] = new
        dst = os.path.join(a.outdir, rel + '.PVR')
        os.makedirs(os.path.dirname(dst), exist_ok=True)
        open(dst, 'wb').write(pvrtex.encode(new, raw, orig))
        if a.preview:
            os.makedirs(a.preview, exist_ok=True); new.save(os.path.join(a.preview, rel.replace('/', '_') + '.png'))
        print('wrote', rel)
    if 'MAIN_TITLE/K_TITLE_CCS' in made and 'MAIN_TITLE/K_TITLE_TOMOYO' in made:
        rel = 'MAIN_TITLE/K_TITLE_CAPTURE'
        raw = open(os.path.join(a.disc, rel + '.PVR'), 'rb').read()
        orig, _ = pvrtex.decode(raw)
        new = logo_capture(orig, made['MAIN_TITLE/K_TITLE_CCS'], made['MAIN_TITLE/K_TITLE_TOMOYO'])
        dst = os.path.join(a.outdir, rel + '.PVR')
        open(dst, 'wb').write(pvrtex.encode(new, raw, orig))
        if a.preview: new.save(os.path.join(a.preview, rel.replace('/', '_') + '.png'))
        print('wrote', rel)

if __name__ == '__main__':
    main()
