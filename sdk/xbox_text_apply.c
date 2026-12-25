/* xbox_text_apply.c - Dreamcast hardware wording -> Xbox in the game's text (README §7.1).
 *
 * Applied where the text is drawn, not where it is stored: 8C08D460 (the game's
 * text-drawing function: string in r4, x fr4, y fr5) is hooked (symbols/hooks.tsv).
 * Many messages are built at run time - the game copies a string to the stack and
 * writes the actual port letter / socket digit into fixed byte offsets of the copy
 * (e.g. 8C097656) - so the stored strings must stay as they are. The hook copies the
 * finished string, replaces each term of g_xbox_terms (translation/xbox_terms.tsv:
 * "port A, expansion socket 1" / "memory card" -> the save device chosen at boot,
 * "Visual Memory" -> memory unit, "port A/B controller" -> controller 1/2) and draws
 * the copy instead. Copies live in guest RAM (the text system reads them from there):
 * a small cache of slots, one per distinct message, so a pointer kept for later
 * drawing stays valid. The scan steps one Shift-JIS character at a time.
 */
#include <string.h>
#include "sh4rt.h"
#include "platform.h"
#include "xbox_text.h"
#include "font_en.h"
#include "strings_en.h"
#if !defined(_XBOX)
#include <stdio.h>
#include <stdlib.h>
#endif

#define SLOT_BASE  0x8C009000u     /* IP.BIN's bootstrap area: unused once the game runs */
#define SLOT_SIZE  512u
#define SLOTS      16
#define MAX_TEXT   (SLOT_SIZE - 1)

static int lead(uint8_t b) { return (b >= 0x81 && b <= 0x9F) || (b >= 0xE0 && b <= 0xFC); }

/* Copies src (NUL-terminated, at most MAX_TEXT) to out with the terms replaced;
 * returns the number of replacements. */
static int rewrite(const uint8_t *src, size_t n, uint8_t *out, size_t *outn, int memory_unit)
{
    size_t i = 0, o = 0;
    int hits = 0;
    while (i < n && o < MAX_TEXT) {
        const XboxTerm *t;
        int done = 0;
        for (t = g_xbox_terms; t->dreamcast; t++) {
            size_t lo = strlen(t->dreamcast);
            if (i + lo <= n && !memcmp(src + i, t->dreamcast, lo)) {
                const char *to = memory_unit ? t->memory_unit : t->hard_disk;
                size_t ln = strlen(to);
                if (o + ln > MAX_TEXT) break;
                memcpy(out + o, to, ln);
                o += ln; i += lo; hits++; done = 1;
                break;
            }
        }
        if (done) continue;
        if (lead(src[i]) && i + 1 < n) { out[o++] = src[i++]; if (o < MAX_TEXT) out[o++] = src[i++]; }
        else out[o++] = src[i++];
    }
    *outn = o;
    return hits;
}

static uint32_t s_slot_hash[SLOTS], s_slot_use[SLOTS], s_clock;
static void h_text_draw_ja(Sh4Ctx *c, Sh4Fn original);

/* ---- English (README §7.2) ----------------------------------------------------
 * When the console language isn't Japanese, the English font (D:\data\xbox\en\COMMON
 * \M_FONT.PVR, tools/art/make_font_en.py) replaces the kana cells with ASCII, and every
 * line drawn is looked up in the English script (translation/strings_en.tsv) by the
 * Japanese it replaces. The game's own text function draws each English character
 * from its cell; the hook places the characters itself with the font's advances, so
 * English is proportional (the game's text is fixed-width), and wraps lines at spaces
 * to the width of the Japanese line. */
#define TR_SLOTS  2048u
#define CHAR_BUF  0x8C00B000u      /* one character for the game's text function */
#define TEXT_W    0x8C1A578Cu      /* cell width / height, spacing x / y (8C08D41C, 8C08D44C) */
#define TEXT_H    0x8C1A5790u
#define TEXT_SX   0x8C1A5794u
#define TEXT_SY   0x8C1A5798u
static uint32_t s_tr_hash[TR_SLOTS], s_dg_hash[TR_SLOTS];
static const char *s_tr_text[TR_SLOTS], *s_dg_text[TR_SLOTS];
#define MAX_TPL 64
static char s_tpl_ja[MAX_TPL][200];         /* lines with printf fields: matched as templates */
static const char *s_tpl_en[MAX_TPL];
static int s_ntpl, s_tr_ready, s_english = -1;
#define MAX_END 16
static const char *s_end_ja[MAX_END], *s_end_en[MAX_END];   /* "~" ending pieces for "%~" templates */
static int s_nend;

static uint32_t hash_bytes(const uint8_t *p, size_t n)
{
    uint32_t h = 2166136261u;
    size_t i;
    for (i = 0; i < n; i++) h = (h ^ p[i]) * 16777619u;
    return h ? h : 1;
}
static int is_zdigit(const uint8_t *p) { return p[0] == 0x82 && p[1] >= 0x4F && p[1] <= 0x58; }
static int is_zport(const uint8_t *p) { return p[0] == 0x82 && p[1] >= 0x60 && p[1] <= 0x63; }   /* Ａ-Ｄ */
/* Hash with every full-width digit counted as ０; 0 if the text has none. */
static uint32_t hash_digits(const uint8_t *p, size_t n)
{
    uint32_t h = 2166136261u;
    size_t i;
    int any = 0;
    for (i = 0; i < n; i++) {
        uint8_t ch = p[i];
        if (i + 1 < n && is_zdigit(p + i)) { h = (h ^ 0x82) * 16777619u; h = (h ^ 0x4F) * 16777619u; i++; any = 1; continue; }
        if (i + 1 < n && is_zport(p + i)) { h = (h ^ 0x82) * 16777619u; h = (h ^ 0x60) * 16777619u; i++; any = 1; continue; }
        if (lead(ch) && i + 1 < n) { h = (h ^ ch) * 16777619u; ch = p[++i]; }
        h = (h ^ ch) * 16777619u;
    }
    return any ? (h ? h : 1) : 0;
}
static void put(uint32_t *hs, const char **ts, uint32_t h, const char *en)
{
    uint32_t k;
    for (k = h % TR_SLOTS; hs[k] && hs[k] != h; k = (k + 1) % TR_SLOTS) {}
    hs[k] = h; ts[k] = en;
}
static const char *get(const uint32_t *hs, const char **ts, uint32_t h)
{
    uint32_t k;
    for (k = h % TR_SLOTS; hs[k]; k = (k + 1) % TR_SLOTS) if (hs[k] == h) return ts[k];
    return 0;
}
static void tr_init(void)
{
    const StringEn *e;
    s_tr_ready = 1;
    for (e = g_strings_en; e->addr; e++) {
        const char *ja;
        size_t n;
        uint32_t d;
        if (!SH4_IS_RAM(e->addr)) continue;
        ja = (const char *)SH4_RAMP(e->addr);
        n = strlen(ja);
        if (e->prefix == 2) {
            if (s_nend < MAX_END) { s_end_ja[s_nend] = ja; s_end_en[s_nend++] = e->english; }
            continue;
        }
        if ((e->prefix || memchr(ja, '%', n)) && s_ntpl < MAX_TPL && n + 3 < sizeof s_tpl_ja[0]) {
            s_tpl_ja[s_ntpl][0] = 0;
            if (e->prefix == 1) strcpy(s_tpl_ja[s_ntpl], "%s");
            strcat(s_tpl_ja[s_ntpl], ja);
            s_tpl_en[s_ntpl++] = e->english;
            if (e->prefix == 1) continue;
        }
        d = hash_digits((const uint8_t *)ja, n);
        /* lines with digits or port letters also match when the game has rewritten them;
         * those with '#'/'&' placeholders only through that path */
        if (d) put(s_dg_hash, s_dg_text, d, e->english);
        if (!d || !strpbrk(e->english, "#&")) put(s_tr_hash, s_tr_text, hash_bytes((const uint8_t *)ja, n), e->english);
    }
}
/* Match text against a printf template; captures the fields (raw bytes). */
static int tpl_match(const char *tpl, const uint8_t *s, size_t n, char caps[9][64], int *ncap)
{
    size_t i = 0;
    *ncap = 0;
    while (*tpl) {
        if (*tpl == '%') {
            const char *spec = tpl + 1, *lit;
            size_t k = 0, ln, end;
            while (*spec && !(*spec >= 'a' && *spec <= 'z')) spec++;     /* flags, width */
            if (!*spec || *ncap >= 9) return 0;
            tpl = spec + 1;
            for (lit = tpl; *lit && *lit != '%'; lit++) {}
            ln = (size_t)(lit - tpl);                       /* the literal text after the field */
            if (!ln) end = n;                               /* last field, or "%s%s": takes the rest */
            else {
                size_t j = i;
                end = (size_t)-1;
                for (; j + ln <= n; j += (lead(s[j]) && j + 1 < n) ? 2 : 1)
                    if (!memcmp(s + j, tpl, ln) && (*lit || j + ln == n)) { end = j; if (*lit) break; }
                if (end == (size_t)-1) return 0;
            }
            while (i < end && k < 63) caps[*ncap][k++] = (char)s[i++];
            i = end;
            caps[(*ncap)++][k] = 0;
            continue;
        }
        if (i >= n || (uint8_t)*tpl != s[i]) return 0;
        tpl++; i++;
    }
    return i == n;
}
static const char *tr_exact(const uint8_t *s, size_t n)
{
    if (!s_tr_ready) tr_init();
    return get(s_tr_hash, s_tr_text, hash_bytes(s, n));
}
/* English template expansion: printf specs take the fields in order, %1-%9 by number;
 * fields are translated by exact lookup where possible. depth: a field's own English
 * may use %1/%2 again (one level). */
static size_t expand(const char *e, char caps[9][64], int nc, char *out, size_t o, size_t outn, int depth);
/* "%~": the last field holds <item><ending>; the ending piece whose Japanese ends it
 * gives the English, with %1 = the first field and %2 = the item (both translated). */
static size_t expand_end(char caps[9][64], int nc, char *out, size_t o, size_t outn)
{
    int k;
    char *rest = nc > 1 ? caps[nc - 1] : caps[0];
    size_t rn = strlen(rest);
    if (nc > 2 && !rest[0]) { rest = caps[1]; rn = strlen(rest); }
    for (k = 0; k < s_nend; k++) {
        size_t en = strlen(s_end_ja[k]);
        if (en <= rn && !memcmp(rest + rn - en, s_end_ja[k], en)) {
            char c2[9][64];
            size_t a = 0, b = rn - en;
            while (a < b && rest[a] == ' ') a++;
            while (b > a && rest[b - 1] == ' ') b--;
            memcpy(c2[0], caps[0], sizeof c2[0]);
            memcpy(c2[1], rest + a, b - a); c2[1][b - a] = 0;
            return expand(s_end_en[k], c2, 2, out, o, outn, 1);
        }
    }
    return o;
}
static size_t expand(const char *e, char caps[9][64], int nc, char *out, size_t o, size_t outn, int depth)
{
    int seq = 0;
    if (e[0] == '%' && e[1] == '~') { o = expand_end(caps, nc, out, o, outn); out[o] = 0; return o; }
    while (*e && o + 1 < outn) {
        if (*e == '%' && e[1] >= '1' && e[1] <= '9' && !(e[2] >= 'a' && e[2] <= 'z')) {
            int k = e[1] - '1';
            const char *v = k < nc ? caps[k] : "";
            const char *tr = tr_exact((const uint8_t *)v, strlen(v));
            if (tr && depth == 0 && strchr(tr, '%')) o = expand(tr, caps, nc, out, o, outn, 1);
            else { if (tr) v = tr; while (*v && o + 1 < outn) out[o++] = *v++; }
            e += 2;
            continue;
        }
        if (*e == '%') {
            const char *q = e + 1;
            while (*q && !(*q >= 'a' && *q <= 'z')) q++;
            if (*q) {
                const char *v = seq < nc ? caps[seq] : "", *tr;
                seq++;
                tr = tr_exact((const uint8_t *)v, strlen(v));
                if (tr && !strchr(tr, '%')) v = tr;
                while (*v && o + 1 < outn) out[o++] = *v++;
                e = q + 1;
                continue;
            }
        }
        out[o++] = *e++;
    }
    out[o] = 0;
    return o;
}
static const char *tr_find(const uint8_t *s, size_t n, char *buf, size_t bufn)
{
    const char *en;
    uint32_t d;
    int t;
    if ((en = tr_exact(s, n)) != 0) return en;
    if ((d = hash_digits(s, n)) != 0 && (en = get(s_dg_hash, s_dg_text, d)) != 0 && !strpbrk(en, "#&")) return en;
    if ((d = hash_digits(s, n)) != 0 && (en = get(s_dg_hash, s_dg_text, d)) != 0 && strpbrk(en, "#&")) {
        size_t i = 0, j = 0, o = 0;          /* '#' = the game's digits in order, '&' = port letter as 1-4 */
        for (; *en && o + 1 < bufn; en++) {
            if (*en == '&') {
                while (j + 1 < n && !is_zport(s + j)) j += lead(s[j]) ? 2 : 1;
                buf[o++] = j + 1 < n ? (char)('1' + s[j + 1] - 0x60) : '1';
                j += 2;
            } else if (*en == '#') {
                while (i + 1 < n && !is_zdigit(s + i)) i += lead(s[i]) ? 2 : 1;
                buf[o++] = i + 1 < n ? (char)('0' + s[i + 1] - 0x4F) : '0';
                i += 2;
            } else buf[o++] = *en;
        }
        buf[o] = 0;
        return buf;
    }
    for (t = 0; t < s_ntpl; t++) {
        char caps[9][64];
        int nc;
        if (tpl_match(s_tpl_ja[t], s, n, caps, &nc)) { expand(s_tpl_en[t], caps, nc, buf, 0, bufn, 0); return buf; }
    }
    return 0;
}
/* Lines the game joins from two ("%s%s": a Kero line + "２－１のけっかや！"): split
 * where both halves translate. */
static const char *tr_find2(const uint8_t *s, size_t n, char *buf, size_t bufn)
{
    const char *en = tr_find(s, n, buf, bufn);
    size_t i;
    if (en) return en;
    for (i = 2; i + 2 <= n; i++) {
        char b1[512], b2[512];
        const char *e1, *e2;
        size_t k, o;
        for (k = 0; k < i; k += lead(s[k]) ? 2 : 1) {}
        if (k != i) continue;                              /* not a character boundary */
        if (!(e1 = tr_find(s, i, b1, sizeof b1))) continue;
        if (e1 != b1) { strncpy(b1, e1, sizeof b1 - 1); b1[sizeof b1 - 1] = 0; }
        if (!(e2 = tr_find(s + i, n - i, b2, sizeof b2))) continue;
        o = strlen(b1);
        if (o + strlen(e2) + 2 >= bufn) continue;
        memcpy(buf, b1, o);
        if (o && buf[o - 1] != '\n' && buf[o - 1] != ' ') buf[o++] = '\n';
        strcpy(buf + o, e2);
        return buf;
    }
    return 0;
}
static float rdf(uint32_t a) { uint32_t u = RD32(a); float f; memcpy(&f, &u, 4); return f; }
static void wrf(uint32_t a, float f) { uint32_t u; memcpy(&u, &f, 4); WR32(a, u); }
static float adv_of(unsigned char ch, float cell)
{
    return ch >= 0x20 && ch < 0x7F ? cell * (float)g_font_en_adv[ch - 0x20] / 32.0f : 0.0f;
}
/* Layout (README §7.3). English needs more room than Japanese, but the game's boxes are
 * laid out for the Japanese line count, so a translation never gets more lines than the
 * Japanese had (max_lines), and may run a little wider than it (max_w = the widest
 * Japanese line x EN_SLACK):
 *   1. the authored lines (\n in strings_en.tsv), when they all fit;
 *   2. else the whole text re-wrapped at spaces, when that fits in max_lines;
 *   3. else the authored lines, each too-wide one condensed horizontally (draw_english).
 * $1/$2/$3 expand to the save device first ($3 never breaks). */
#define EN_SLACK    1.2f
#define EN_MIN_SQ   0.6f             /* narrowest condensing */

static float line_w(const char *s, size_t n, float cell)
{
    float w = 0;
    size_t i;
    for (i = 0; i < n && s[i] != '\n'; i++) {
        unsigned char ch = (unsigned char)s[i];
        if (ch == '{') { i += 4; continue; }
        if (ch == '}') continue;
        if (ch == 1) { w += adv_of(' ', cell); continue; }
        if (lead(ch) && i + 1 < n) { w += cell; i++; } else w += adv_of(ch, cell);
    }
    return w;
}
static int fits(const char *s, float max_w, float cell)
{
    const char *l = s;
    for (;;) {
        const char *e = strchr(l, '\n');
        size_t n = e ? (size_t)(e - l) : strlen(l);
        if (line_w(l, n, cell) > max_w) return 0;
        if (!e) return 1;
        l = e + 1;
    }
}
static void en_layout(const char *in, char *out, size_t outn, float max_w, int max_lines, float cell)
{
    char tmp[1024], flow[1024];
    size_t o = 0, i;
    int mu = plat_save_on_mu();
    for (i = 0; in[i] && o + 1 < sizeof tmp; i++) {
        if (in[i] == '$' && in[i + 1] >= '1' && in[i + 1] <= '3') {
            const char *d = in[i + 1] == '1' ? (mu ? "the memory unit in controller 1" : "the hard disk")
                          : in[i + 1] == '2' ? (mu ? "memory unit" : "hard disk")
                          : (mu ? "Memory\001Unit" : "Hard\001Disk");             /* $3: a label, never wrapped */
            while (*d && o + 1 < sizeof tmp) tmp[o++] = *d++;
            i++;
            continue;
        }
        tmp[o++] = in[i];
    }
    tmp[o] = 0;
    if (max_w > 0 && !fits(tmp, max_w, cell)) {
        /* greedy wrap of the whole text, \n as spaces (a trailing \n is kept) */
        size_t n = strlen(tmp), last_space = (size_t)-1, line_start = 0;
        int lines = 1, trail = n && tmp[n - 1] == '\n';
        float w = 0;
        for (i = 0, o = 0; i < n - (size_t)trail && o + 1 < sizeof flow; i++) {
            char ch = tmp[i] == '\n' ? ' ' : tmp[i];
            if (ch == ' ' && o > 0 && flow[o - 1] == ' ') continue;
            if (ch == '{') { size_t k; for (k = 0; k < 5 && i < n && o + 1 < sizeof flow; k++) flow[o++] = tmp[i++]; i--; continue; }
            flow[o++] = ch;
            if (ch == ' ') { last_space = o - 1; }
            w = line_w(flow + line_start, o - line_start, cell);
            if (w > max_w && last_space != (size_t)-1 && last_space >= line_start) {
                flow[last_space] = '\n';
                line_start = last_space + 1;
                last_space = (size_t)-1;
                lines++;
            }
        }
        if (trail && o + 1 < sizeof flow) flow[o++] = '\n';
        flow[o] = 0;
        if (lines <= max_lines && fits(flow, max_w, cell)) memcpy(tmp, flow, o + 1);
    }
    for (i = 0, o = 0; tmp[i] && o + 1 < outn; i++) out[o++] = tmp[i] == 1 ? ' ' : tmp[i];
    out[o] = 0;
}

static int ja_lines(const uint8_t *s, size_t n)
{
    size_t i;
    int k = 1;
    for (i = 0; i + 1 < n; i++) if (s[i] == '\n') k++;    /* a trailing \n adds no line */
    return k;
}
static float ja_width(const uint8_t *s, size_t n, float cell, float sx)
{
    float w = 0, best = 0;
    size_t i;
    for (i = 0; i < n; i++) {
        if (s[i] == '\n') { if (w > best) best = w; w = 0; continue; }
        if (s[i] == '{') { i += 4; continue; }
        if (s[i] == '}') continue;
        if (lead(s[i]) && i + 1 < n) { w += cell + sx; i++; }
        else w += (cell + sx) * 0.5f;
    }
    return w > best ? w : best;
}
float g_text_center;                     /* != 0: the next English text is centred on this x */
static int s_draw_limit = -1;            /* >= 0: draw only this many glyphs (typewriter) */

static void draw_english(Sh4Ctx *c, Sh4Fn original, const char *text, float max_w, int max_lines)
{
    char lay[1024];
    float x0 = FR(4), x = FR(4), y = FR(5), z = FR(6);
    float cell = rdf(TEXT_W), sx = rdf(TEXT_SX), line = rdf(TEXT_H) + rdf(TEXT_SY);
    float sq = 1.0f, cell0 = cell, center = g_text_center;
    size_t i;
    g_text_center = 0;
    en_layout(text, lay, sizeof lay, center != 0 ? 0 : max_w, max_lines, cell + sx);
    if (center != 0) x0 = x = center - line_w(lay, strlen(lay), cell + sx) / 2;
#define LINE_SQ(at) do { float w_ = line_w(lay + (at), strlen(lay + (at)), cell0 + sx); \
        sq = max_w > 0 && center == 0 && w_ > max_w ? (max_w / w_ < EN_MIN_SQ ? EN_MIN_SQ : max_w / w_) : 1.0f; \
        cell = cell0 * sq; wrf(TEXT_W, cell); } while (0)
    LINE_SQ(0);
    for (i = 0; lay[i]; i++) {
        unsigned char ch = (unsigned char)lay[i];
        uint8_t *b = SH4_RAMP(CHAR_BUF);
        size_t n = 0;
        if (ch == '\n') { x = x0; y += line; LINE_SQ(i + 1); continue; }
        if (s_draw_limit >= 0 && ch != ' ' && ch != '{' && ch != '}' && s_draw_limit-- == 0) { s_draw_limit = 0; break; }
        if (ch == '{') { int k; for (k = 0; k < 5 && lay[i]; k++) b[n++] = (uint8_t)lay[i++]; i--; }
        else if (ch == '}') b[n++] = ch;
        else if (ch == ' ') { x += adv_of(ch, cell + sx * sq); continue; }
        else if (lead(ch) && lay[i + 1]) {                    /* full-width symbol: its own cell */
            b[n++] = ch; b[n++] = (uint8_t)lay[++i]; b[n] = 0;
            R(4) = CHAR_BUF; FR(4) = x; FR(5) = y; FR(6) = z;
            original(c);
            x += cell + sx * sq;
            continue;
        }
        else if (ch > 0x20 && ch < 0x7F) {
            unsigned code = g_font_en_code[ch - 0x20];
            b[n++] = (uint8_t)(code >> 8); b[n++] = (uint8_t)code;
        } else continue;
        b[n] = 0;
        R(4) = CHAR_BUF; FR(4) = x; FR(5) = y; FR(6) = z;
        original(c);
        if (ch != '{' && ch != '}') x += adv_of(ch, cell + sx * sq);
    }
    wrf(TEXT_W, cell0);
#undef LINE_SQ
}

#if !defined(_XBOX)
static void log_untranslated(const uint8_t *s, size_t n)
{
    static uint32_t seen[512];
    static int nseen;
    uint32_t h = hash_bytes(s, n);
    int k;
    if (!getenv("CCS_TRACE_UNTRANSLATED")) return;
    for (k = 0; k < nseen; k++) if (seen[k] == h) return;
    if (nseen < 512) seen[nseen++] = h;
    fprintf(stderr, "   untranslated: \"");
    fwrite(s, 1, n, stderr);
    fprintf(stderr, "\"\n");
}
#endif

int xbox_vmsel_text(Sh4Ctx *c);          /* xbox_menu.c: select-screen labels */

void h_text_draw(Sh4Ctx *c, Sh4Fn original)
{
#if !defined(_XBOX)
    {   /* CCS_TRACE_TEXT=1: each distinct string address drawn, with the caller */
        static uint32_t seen[256]; static int ns;
        int k;
        if (getenv("CCS_TRACE_TEXT")) {
            for (k = 0; k < ns && seen[k] != R(4); k++) {}
            if (k == ns && ns < 256) { seen[ns++] = R(4); fprintf(stderr, "   text %08X from %08X\n", (unsigned)R(4), (unsigned)c->pr); }
        }
    }
#endif
    if (xbox_vmsel_text(c)) return;
    if (s_english < 0) s_english = plat_language_english();
    if (s_english && SH4_IS_RAM(R(4))) {
        uint8_t src[MAX_TEXT + 1];
        char buf[512];
        const uint8_t *p = SH4_RAMP(R(4));
        size_t n = 0;
        const char *en;
        while (n < MAX_TEXT && p[n]) { src[n] = p[n]; n++; }
        en = tr_find2(src, n, buf, sizeof buf);
        if (en) {
            float cell = rdf(TEXT_W), sx = rdf(TEXT_SX);
            draw_english(c, original, en, ja_width(src, n, cell, sx) * EN_SLACK, ja_lines(src, n));
            return;
        }
#if !defined(_XBOX)
        log_untranslated(src, n);
#endif
    }
    h_text_draw_ja(c, original);
}

/* Japanese: Dreamcast hardware wording -> Xbox (see the top of this file). */
static void h_text_draw_ja(Sh4Ctx *c, Sh4Fn original)
{
    uint8_t src[MAX_TEXT + 1], out[MAX_TEXT + 1];
    uint32_t a = R(4), h = 2166136261u, slot, k, oldest = 0;
    size_t n = 0, outn;
    if (SH4_IS_RAM(a)) {
        const uint8_t *p = SH4_RAMP(a);
        while (n < MAX_TEXT && p[n]) { src[n] = p[n]; n++; }
        if (rewrite(src, n, out, &outn, plat_save_on_mu())) {
            for (k = 0; k < outn; k++) h = (h ^ out[k]) * 16777619u;
            for (slot = 0; slot < SLOTS; slot++) {
                if (s_slot_hash[slot] == h && s_slot_use[slot]) break;
                if (s_slot_use[slot] < s_slot_use[oldest]) oldest = slot;
            }
            if (slot == SLOTS) {                       /* new message: take the oldest slot */
                slot = oldest;
                memcpy(SH4_RAMP(SLOT_BASE + slot * SLOT_SIZE), out, outn);
                *SH4_RAMP(SLOT_BASE + slot * SLOT_SIZE + (uint32_t)outn) = 0;
                s_slot_hash[slot] = h;
            }
            s_slot_use[slot] = ++s_clock;
            R(4) = SLOT_BASE + slot * SLOT_SIZE;
        }
    }
    original(c);
}

/* 8C08DB98: the game's second text routine (menu items, labels); same arguments and
 * character set, so the same English and Xbox-wording paths apply, drawing through it. */
void h_text_draw2(Sh4Ctx *c, Sh4Fn original) { h_text_draw(c, original); }

/* 8C08D824: the story typewriter (stage intros). It draws the whole string (with @
 * codes: @1.. speed, @A pause) up to a progress counter it advances itself. English:
 * the original runs with its glyphs suppressed (h_sprite_draw counts them), and the
 * same fraction of the English is drawn through the plain text routine. */
extern int g_sprite_suppress, g_sprite_count;
void SH4_CALL f_8C08D460_orig(Sh4Ctx *c);

static int ja_glyphs(const uint8_t *p, size_t n)
{
    size_t i;
    int k = 0;
    for (i = 0; i < n; i++) {
        if (p[i] == '@') { i++; continue; }
        if (p[i] == '{') { i += 4; continue; }
        if (p[i] == '}' || p[i] == '\n' || p[i] == ' ') continue;
        if (lead(p[i]) && i + 1 < n) i++;
        k++;
    }
    return k;
}
static int en_glyphs(const char *e)
{
    int k = 0;
    for (; *e; e++) {
        if (*e == '{') { if (e[1]) e++; if (e[1]) e++; if (e[1]) e++; if (e[1]) e++; continue; }
        if (*e != ' ' && *e != '\n' && *e != '}' && *e != '$') k++;
    }
    return k;
}
void h_story_draw(Sh4Ctx *c, Sh4Fn original)
{
    if (s_english < 0) s_english = plat_language_english();
    if (s_english && SH4_IS_RAM(R(4))) {
        const uint8_t *p = SH4_RAMP(R(4));
        size_t n = 0;
        const char *en;
        while (n < 4096 && p[n]) n++;
        en = tr_exact(p, n);
        if (en) {
            uint32_t r4 = R(4);
            float x = FR(4), y = FR(5), z = FR(6);
            int tot = ja_glyphs(p, n), shown;
            g_sprite_count = 0;
            g_sprite_suppress = 1;
            original(c);
            g_sprite_suppress = 0;
            shown = g_sprite_count;
            R(4) = r4; FR(4) = x; FR(5) = y; FR(6) = z;
            s_draw_limit = shown >= tot || tot == 0 ? -1 : (int)((float)en_glyphs(en) * shown / tot);
            draw_english(c, f_8C08D460_orig, en, 0, 99);
            s_draw_limit = -1;
            return;
        }
#if !defined(_XBOX)
        log_untranslated(p, n < MAX_TEXT ? n : MAX_TEXT);
#endif
    }
    original(c);
}

#if !defined(_XBOX)
/* Test host: CCS_TEST_TR="<utf-8 lines separated by |>" (converted to Shift-JIS by the
 * caller as hex: each item is hex bytes) - prints what each line translates to. */
void xbox_text_selftest(const char *items)
{
    char buf[512];
    while (items && *items) {
        uint8_t s[512];
        size_t n = 0;
        const char *en;
        while (*items && *items != ',' && n < sizeof s - 1) {
            unsigned v;
            if (sscanf(items, "%2x", &v) != 1) break;
            s[n++] = (uint8_t)v; items += 2;
        }
        if (*items == ',') items++;
        s[n] = 0;
        en = tr_find2(s, n, buf, sizeof buf);
        fprintf(stderr, "TR: %s\n", en ? en : "(none)");
    }
}
#endif
