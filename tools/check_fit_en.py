#!/usr/bin/env python3
"""Report English lines that need more room than the Japanese they replace
(width in full-width cells with the English font's advances, and line count).
Usage: check_fit_en.py <1ST_READ.BIN>   (reads translation/strings_en.tsv, sdk/font_en.c)"""
import sys, re, os
root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
d = open(sys.argv[1], 'rb').read()
src = open(os.path.join(root, 'sdk', 'font_en.c')).read()
adv = [int(x) for x in re.search(r'g_font_en_adv\[95\]\s*=\s*\{([^}]*)\}', src).group(1).split(',') if x.strip()]
def enw(line):
    w, i = 0, 0
    while i < len(line):
        ch = line[i]
        if ch == '{': i += 5; continue
        if ch == '}': i += 1; continue
        o = ord(ch)
        w += 1 if o > 0x7e else 0.5 if ch == ' ' else adv[o - 0x20] / 32
        i += 1
    return w
def jalines(b):
    out, cur, i = [], 0, 0
    while i < len(b):
        c = b[i]
        if c == 0x40: i += 2; continue
        if c == 0x7b: i += 5; continue
        if c == 0x7d: i += 1; continue
        if c == 10: out.append(cur); cur = 0; i += 1; continue
        if 0x81 <= c <= 0x9f or 0xe0 <= c <= 0xfc: cur += 1; i += 2; continue
        cur += .5; i += 1
    out.append(cur)
    return out
for line in open(os.path.join(root, 'translation', 'strings_en.tsv'), encoding='utf-8'):
    p = line.rstrip('\n').split('\t')
    if len(p) < 2 or not re.match(r'^\+?[0-9A-Fa-f]{8}$', p[0]): continue
    o = int(p[0].lstrip('+'), 16) - 0x8C010000
    ja = d[o:d.find(b'\0', o)]
    jl = jalines(ja)
    en = p[1].replace('\\n', '\n').replace('$1', 'the memory unit in controller 1').replace('$2', 'memory unit').replace('$3', 'Memory Unit')
    el = [enw(x) for x in en.split('\n')]
    jw, ew = max(jl), max(el)
    if jw and (ew > jw * 1.02 or len(el) > len(jl)):
        print('%s\tja %.1fx%d\ten %.1fx%d\tfit %.2f\t%s' % (p[0], jw, len(jl), ew, len(el), jw / ew, p[1][:80]))
