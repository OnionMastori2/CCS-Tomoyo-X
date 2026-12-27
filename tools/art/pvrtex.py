"""Read and re-encode Dreamcast PVR textures (GBIX/PVRT) in their original format.

decode(bytes) -> (RGBA image, info)    info: pixel fmt, data fmt, w, h
encode(img, original_bytes[, original_img]) -> bytes with the same header and layout:
  rectangle (9), twiddled (1), twiddled + mipmaps (2, 0x12; levels smallest first,
  after the original's leading pad), VQ (3: the original codebook is kept and only
  2x2 blocks that changed are re-matched to their nearest codebook entry).
Pixel formats: 0 ARGB1555, 1 RGB565, 2 ARGB4444.
"""
import struct
from PIL import Image

def _untw(n):
    x = y = b = 0
    while n:
        y |= (n & 1) << b; n >>= 1
        x |= (n & 1) << b; n >>= 1
        b += 1
    return x, y

def _tw(x, y):
    i = 0
    for k in range(11):
        i |= ((y >> k) & 1) << (2 * k) | ((x >> k) & 1) << (2 * k + 1)
    return i

def _to_rgba(fmt, v):
    if fmt == 0:
        return ((v >> 10 & 31) * 255 // 31, (v >> 5 & 31) * 255 // 31, (v & 31) * 255 // 31, 255 if v & 0x8000 else 0)
    if fmt == 1:
        return ((v >> 11 & 31) * 255 // 31, (v >> 5 & 63) * 255 // 63, (v & 31) * 255 // 31, 255)
    if fmt == 2:
        return ((v >> 8 & 15) * 17, (v >> 4 & 15) * 17, (v & 15) * 17, (v >> 12) * 17)
    raise ValueError('pixel format %d' % fmt)

def _from_rgba(fmt, p):
    r, g, b, a = p
    if fmt == 0:
        return (0x8000 if a >= 128 else 0) | (r >> 3) << 10 | (g >> 3) << 5 | b >> 3
    if fmt == 1:
        return (r >> 3) << 11 | (g >> 2) << 5 | b >> 3
    return (a >> 4) << 12 | (r >> 4) << 8 | (g >> 4) << 4 | b >> 4

def _hdr(d):
    i = d.find(b'PVRT')
    size = struct.unpack_from('<I', d, i + 4)[0]
    pf, df = d[i + 8], d[i + 9]
    w, h = struct.unpack_from('<HH', d, i + 12)
    return i, size, pf, df, w, h

def decode(d):
    i, size, pf, df, w, h = _hdr(d)
    data = d[i + 16:i + 8 + size]
    im = Image.new('RGBA', (w, h)); p = im.load()
    if df == 9:
        for y in range(h):
            for x in range(w):
                p[x, y] = _to_rgba(pf, struct.unpack_from('<H', data, 2 * (y * w + x))[0])
    elif df in (1, 2, 0x12):
        off = len(data) - 2 * w * h if df != 1 else 0
        for k in range(w * h):
            x, y = _untw(k)
            p[x, y] = _to_rgba(pf, struct.unpack_from('<H', data, off + 2 * k)[0])
    elif df == 3:
        cb, idx = data[:2048], data[2048:]
        for k in range((w // 2) * (h // 2)):
            x, y = _untw(k); c = idx[k]
            for j in range(4):
                p[2 * x + (j >> 1), 2 * y + (j & 1)] = _to_rgba(pf, struct.unpack_from('<H', cb, 8 * c + 2 * j)[0])
    else:
        raise ValueError('data format %#x' % df)
    return im, (pf, df, w, h)

def encode(img, orig, orig_img=None):
    i, size, pf, df, w, h = _hdr(orig)
    head, data = bytearray(orig[:i + 16]), bytearray(orig[i + 16:i + 8 + size])
    img = img.convert('RGBA')
    assert img.size == (w, h)
    px = img.load()
    if df == 9:
        for y in range(h):
            for x in range(w):
                struct.pack_into('<H', data, 2 * (y * w + x), _from_rgba(pf, px[x, y]))
    elif df in (1, 2, 0x12):
        levels, s = [], w
        while s >= 1:
            levels.append(img if s == w else img.resize((s, s), Image.BOX)); s //= 2
        if df == 1:
            levels = levels[:1]
        pos = len(data) - sum(l.size[0] ** 2 * 2 for l in levels)   # the original's leading pad
        for lv in reversed(levels):                                    # smallest level first
            lp = lv.load(); n = lv.size[0]
            for k in range(n * n):
                x, y = _untw(k)
                struct.pack_into('<H', data, pos + 2 * k, _from_rgba(pf, lp[x, y]))
            pos += 2 * n * n
    elif df == 3:
        cb = [[_to_rgba(pf, struct.unpack_from('<H', data, 8 * c + 2 * j)[0]) for j in range(4)] for c in range(256)]
        op = orig_img.load() if orig_img is not None else None
        for k in range((w // 2) * (h // 2)):
            x, y = _untw(k)
            blk = [px[2 * x + (j >> 1), 2 * y + (j & 1)] for j in range(4)]
            if op is not None and blk == [op[2 * x + (j >> 1), 2 * y + (j & 1)] for j in range(4)]:
                continue
            best = min(range(256), key=lambda c: sum((a - b) ** 2 for q in range(4) for a, b in zip(cb[c][q][:3], blk[q][:3])))
            data[2048 + k] = best
    else:
        raise ValueError('data format %#x' % df)
    return bytes(head + data) + orig[i + 8 + size:]
