/* render.c - TA lists to draw calls and textures (see render.h). */
#include <string.h>
#include <stdlib.h>
#include "sh4rt.h"
#include "render.h"
#if !defined(_XBOX)
#include <stdio.h>
#endif

extern uint8_t *g_vram;                  /* 8 MB, 64-bit (linear) view */
extern uint32_t g_pvrregs[0x2000 / 4];
extern uint32_t g_vram_ver[];            /* per 4 KB page, bumped on every write */
#define PVR(off) g_pvrregs[(off) / 4]

static RTexHooks s_hooks;
static RVertex s_v[TA_MAX_VERTS];
static RStrip  s_s[TA_MAX_STRIPS];
static RFrame  s_f;
static RStats  s_stats;

/* ---- texture decoding ----------------------------------------------------- */

static uint32_t argb1555(uint32_t p)
{
    uint32_t a = (p & 0x8000) ? 0xFF : 0, r = (p >> 10) & 31, g = (p >> 5) & 31, b = p & 31;
    return (a << 24) | (((r << 3) | (r >> 2)) << 16) | (((g << 3) | (g >> 2)) << 8) | ((b << 3) | (b >> 2));
}
static uint32_t rgb565(uint32_t p)
{
    uint32_t r = (p >> 11) & 31, g = (p >> 5) & 63, b = p & 31;
    return 0xFF000000u | (((r << 3) | (r >> 2)) << 16) | (((g << 2) | (g >> 4)) << 8) | ((b << 3) | (b >> 2));
}
static uint32_t argb4444(uint32_t p)
{
    uint32_t a = (p >> 12) & 15, r = (p >> 8) & 15, g = (p >> 4) & 15, b = p & 15;
    return (a * 17u << 24) | (r * 17u << 16) | (g * 17u << 8) | (b * 17u);
}
static uint32_t conv16(int fmt, uint32_t p)
{
    switch (fmt) { case 1: case 4: return rgb565(p); case 2: return argb4444(p); default: return argb1555(p); }
}
static uint32_t pal_entry(uint32_t i)
{
    uint32_t p = PVR(0x1000 + 4 * (i & 1023));
    switch (PVR(0x108) & 3) {
    case 0: return argb1555(p & 0xFFFF);
    case 1: return rgb565(p & 0xFFFF);
    case 2: return argb4444(p & 0xFFFF);
    default: return p;
    }
}
static uint32_t yuv_pair(uint32_t w, uint32_t *out2)      /* Y0 U Y1 V, 16 bits each half */
{
    int u = (int)(w & 0xFF) - 128, y0 = (int)((w >> 8) & 0xFF), v = (int)((w >> 16) & 0xFF) - 128, y1 = (int)((w >> 24) & 0xFF);
    int k;
    uint32_t out[2];
    for (k = 0; k < 2; k++) {
        int y = k ? y1 : y0;
        int r = y + (v * 359) / 256, g = y - (u * 88 + v * 183) / 256, b = y + (u * 454) / 256;
        r = r < 0 ? 0 : r > 255 ? 255 : r; g = g < 0 ? 0 : g > 255 ? 255 : g; b = b < 0 ? 0 : b > 255 ? 255 : b;
        out[k] = 0xFF000000u | ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
    }
    *out2 = out[1];
    return out[0];
}

/* Twiddled index of (x, y) in a w x h texture (square tiles of the smaller side). */
static uint32_t twiddle(uint32_t x, uint32_t y, uint32_t w, uint32_t h)
{
    uint32_t m = w < h ? w : h, tile = w < h ? y / m : x / m, idx = 0, k;
    x %= m; y %= m;
    for (k = 0; (1u << k) < m; k++)
        idx |= (((y >> k) & 1u) << (2 * k)) | (((x >> k) & 1u) << (2 * k + 1));
    return tile * m * m + idx;
}
static uint32_t log2u(uint32_t v) { uint32_t k = 0; while ((1u << k) < v) k++; return k; }
static uint8_t  vram8(uint32_t a)  { return g_vram[a & 0x7FFFFF]; }
static uint16_t vram16(uint32_t a) { return (uint16_t)(vram8(a) | (vram8(a + 1) << 8)); }
static uint32_t vram32(uint32_t a) { return (uint32_t)vram16(a) | ((uint32_t)vram16(a + 2) << 16); }

static uint32_t *s_scratch;
static uint32_t s_scratch_n;

/* Decode the texture of a strip into s_scratch (w*h ARGB8888). */
static void decode(uint32_t tcw, uint32_t tsp, uint32_t w, uint32_t h)
{
    uint32_t fmt = (tcw >> 27) & 7, vq = (tcw >> 30) & 1, mip = (tcw >> 31) & 1;
    uint32_t base = (tcw & 0x1FFFFF) << 3, x, y, k = log2u(w);
    uint32_t *out = s_scratch;
    int twiddled = !((tcw >> 26) & 1) || fmt == 5 || fmt == 6;
    (void)tsp;
    if (fmt == 5 || fmt == 6) {                                   /* palettised: always twiddled */
        uint32_t pal = fmt == 5 ? ((tcw >> 21) & 63) * 16 : ((tcw >> 25) & 3) * 256;
        if (mip) base += fmt == 5 ? (3 + ((1u << (2 * k)) - 1) / 3) / 2 : (3 + ((1u << (2 * k)) - 1) / 3);
        for (y = 0; y < h; y++)
            for (x = 0; x < w; x++) {
                uint32_t t = twiddle(x, y, w, h), i;
                if (vq) {
                    uint32_t blk = vram8(base + 2048 + twiddle(x / 2, y / 2, w / 2 ? w / 2 : 1, h / 2 ? h / 2 : 1));
                    uint32_t sub = ((x & 1) << 1) | (y & 1);
                    uint32_t code = vram16(base + blk * 8 + sub * 2);
                    i = fmt == 5 ? code & 15 : code & 255;
                } else if (fmt == 5) i = (vram8(base + t / 2) >> ((t & 1) * 4)) & 15;
                else i = vram8(base + t);
                out[y * w + x] = pal_entry(pal + i);
            }
        return;
    }
    if (vq) {                                                     /* 256-entry codebook of 2x2 blocks */
        uint32_t idxbase = base + 2048;
        if (mip) idxbase += k ? 1 + ((1u << (2 * (k - 1))) - 1) / 3 : 0;
        for (y = 0; y < h; y++)
            for (x = 0; x < w; x++) {
                uint32_t blk = vram8(idxbase + twiddle(x / 2, y / 2, w / 2 ? w / 2 : 1, h / 2 ? h / 2 : 1));
                uint32_t sub = ((x & 1) << 1) | (y & 1);
                out[y * w + x] = conv16((int)fmt, vram16(base + blk * 8 + sub * 2));
            }
        return;
    }
    if (mip) base += (3 + ((1u << (2 * k)) - 1) / 3) * 2;
    if (twiddled) {
        for (y = 0; y < h; y++)
            for (x = 0; x < w; x++) {
                uint32_t t = twiddle(x, y, w, h);
                if (fmt == 3) {                                   /* YUV422 twiddled: pairs along x */
                    uint32_t t0 = twiddle(x & ~1u, y, w, h), t1 = twiddle(x | 1u, y, w, h), o1;
                    uint32_t wv = (uint32_t)vram16(base + t0 * 2) | ((uint32_t)vram16(base + t1 * 2) << 16);
                    uint32_t o0 = yuv_pair(wv, &o1);
                    out[y * w + x] = (x & 1) ? o1 : o0;
                } else out[y * w + x] = conv16((int)fmt, vram16(base + t * 2));
            }
    } else {
        uint32_t stride = ((tcw >> 25) & 1) ? (PVR(0xE4) & 31) * 32 : w;
        for (y = 0; y < h; y++)
            for (x = 0; x < w; x++) {
                uint32_t a = base + (y * stride + x) * 2;
                if (fmt == 3) {
                    uint32_t o1, o0 = yuv_pair(vram32(base + (y * stride + (x & ~1u)) * 2), &o1);
                    out[y * w + x] = (x & 1) ? o1 : o0;
                } else out[y * w + x] = conv16((int)fmt, vram16(a));
            }
    }
}

/* Bytes of VRAM a texture covers (for change detection). */
static uint32_t tex_bytes(uint32_t tcw, uint32_t w, uint32_t h)
{
    uint32_t fmt = (tcw >> 27) & 7, n;
    if ((tcw >> 30) & 1) n = 2048 + w * h / 4;
    else if (fmt == 5) n = w * h / 2;
    else if (fmt == 6) n = w * h;
    else if (!((tcw >> 26) & 1) || !((tcw >> 25) & 1)) n = w * h * 2;
    else n = (PVR(0xE4) & 31) * 32 * h * 2;
    if ((tcw >> 31) & 1) n = n * 4 / 3 + 16;
    return n;
}

/* ---- texture cache ----------------------------------------------------------
 * Decoded textures are kept between frames, keyed on TCW + size + palette control,
 * and re-decoded when their VRAM pages (or, for palettised ones, their palette) change.
 * Back-end textures are 32-bit, twice the Dreamcast's size, so the cache keeps to a
 * byte budget: least recently used entries not drawn this frame go first, and a
 * failed create evicts and retries (a failed texture would draw untextured). */
#define TEX_CACHE 2048
typedef struct {
    uint32_t tcw, size, palctl, used;     /* size: TSP bits 0-5 */
    uint32_t first_page, pages, stamp;    /* VRAM pages and their newest version (+ palette hash) when decoded */
    uint32_t bytes;
    void *tex;
} TexEntry;
static TexEntry s_tex[TEX_CACHE];
static uint32_t s_frame_no;
static unsigned long s_live_bytes, s_budget = 24ul << 20;

void render_set_tex_budget(unsigned long bytes) { s_budget = bytes; }

static uint32_t pages_stamp(uint32_t first, uint32_t n)
{
    uint32_t i, m = 0;
    for (i = 0; i < n; i++) if (g_vram_ver[(first + i) & 2047] > m) m = g_vram_ver[(first + i) & 2047];
    return m;
}
/* Hash of the palette entries a palettised texture uses, plus the palette format. */
static uint32_t pal_hash(uint32_t tcw)
{
    uint32_t fmt = (tcw >> 27) & 7, first = fmt == 5 ? ((tcw >> 21) & 63) * 16 : ((tcw >> 25) & 3) * 256;
    uint32_t n = fmt == 5 ? 16 : 256, i, h = 2166136261u ^ (PVR(0x108) & 3);
    for (i = 0; i < n; i++) h = (h ^ PVR(0x1000 + 4 * ((first + i) & 1023))) * 16777619u;
    return h;
}
static void entry_free(TexEntry *e)
{
    if (e->tex && s_hooks.destroy) s_hooks.destroy(e->tex);
    s_live_bytes -= e->bytes;
    e->tex = 0; e->bytes = 0;
}
/* Free the least recently used entry not drawn this frame; 0 if there is none. */
static int evict_lru(void)
{
    uint32_t i, best = TEX_CACHE;
    for (i = 0; i < TEX_CACHE; i++)
        if (s_tex[i].tex && s_tex[i].used != s_frame_no && (best == TEX_CACHE || s_tex[i].used < s_tex[best].used)) best = i;
    if (best == TEX_CACHE) return 0;
    entry_free(&s_tex[best]);
    s_stats.evictions++;
    return 1;
}

/* Give back cached textures (least recently used first) until at least `bytes` are
 * freed or none is left that this frame doesn't use; returns the bytes freed. The
 * platform calls it when some other allocation fails. */
unsigned long render_trim(unsigned long bytes)
{
    unsigned long before = s_live_bytes;
    while (before - s_live_bytes < bytes && evict_lru()) {}
    return before - s_live_bytes;
}

static void *texture_for(uint32_t tcw, uint32_t tsp)
{
    uint32_t w = 8u << ((tsp >> 3) & 7), h = 8u << (tsp & 7), size = tsp & 63;
    uint32_t fmt = (tcw >> 27) & 7, palctl = (fmt == 5 || fmt == 6) ? (PVR(0x108) & 3) | 0x100 : 0;
    uint32_t base = (tcw & 0x1FFFFF) << 3, first = base >> 12, pages = ((base + tex_bytes(tcw, w, h) - 1) >> 12) - first + 1;
    uint32_t h0 = ((tcw * 2654435761u) ^ size) % TEX_CACHE, i, slot = TEX_CACHE, oldest = h0;
    uint32_t stamp = pages_stamp(first, pages);
    /* storage precision: the texel format, or the palette's for palettised textures */
    static const int fmt_store[8] = { RTEX_1555, RTEX_565, RTEX_4444, RTEX_565, RTEX_8888, 0, 0, RTEX_1555 };
    static const int pal_store[4] = { RTEX_1555, RTEX_565, RTEX_4444, RTEX_8888 };
    int store = palctl ? pal_store[palctl & 3] : fmt_store[fmt];
    uint32_t need = w * h * (store == RTEX_8888 ? 4u : 2u);
    if (palctl) stamp = stamp * 31u + pal_hash(tcw);
    if (!s_hooks.create) return 0;
    for (i = 0; i < 16; i++) {
        TexEntry *e = &s_tex[(h0 + i) % TEX_CACHE];
        if (e->tex && e->tcw == tcw && e->size == size && e->palctl == palctl) {
            if (e->stamp == stamp) { e->used = s_frame_no; return e->tex; }
            slot = (h0 + i) % TEX_CACHE;                          /* changed: decode again */
            break;
        }
        if (!e->tex) { if (slot == TEX_CACHE) slot = (h0 + i) % TEX_CACHE; }
        else if (e->used < s_tex[oldest].used) oldest = (h0 + i) % TEX_CACHE;
    }
    if (slot == TEX_CACHE) slot = oldest;
    {
        TexEntry *e = &s_tex[slot];
        int tries;
        if (e->tex) entry_free(e);
        if (w * h > s_scratch_n) {
            free(s_scratch);
            s_scratch_n = w * h;
            s_scratch = (uint32_t *)malloc(s_scratch_n * 4);
            if (!s_scratch) { s_scratch_n = 0; return 0; }
        }
        while (s_live_bytes + need > s_budget && evict_lru()) {}
        decode(tcw, tsp, w, h);
#if !defined(_XBOX)
        {
            if (getenv("CCS_TRACE_TEX"))
                fprintf(stderr, "   tex %08X %ux%u fmt %u%s%s%s pal-ctl %u texel0 %08X\n", (unsigned)tcw, (unsigned)w, (unsigned)h,
                        (unsigned)((tcw >> 27) & 7), (tcw >> 30) & 1 ? " vq" : "", (tcw >> 31) & 1 ? " mip" : "",
                        (tcw >> 26) & 1 ? " linear" : "", (unsigned)(PVR(0x108) & 3), (unsigned)s_scratch[0]);
        }
#endif
        for (tries = 0; tries < 64; tries++) {
            e->tex = s_hooks.create((int)w, (int)h, s_scratch, store);
            if (e->tex || !evict_lru()) break;                    /* out of memory: free one, retry */
        }
        if (!e->tex) { s_stats.create_failures++; return 0; }
        e->tcw = tcw; e->size = size; e->palctl = palctl; e->used = s_frame_no;
        e->first_page = first; e->pages = pages; e->stamp = stamp; e->bytes = need;
        s_live_bytes += need;
        s_stats.textures_decoded++;
        return e->tex;
    }
}

/* ---- frame -------------------------------------------------------------------- */

void render_init(const RTexHooks *hooks)
{
    s_hooks = *hooks;
    memset(s_tex, 0, sizeof s_tex);
}

const RStats *render_stats(void) { return &s_stats; }

/* Depth: the PowerVR compares 1/w (larger = nearer); back-ends use z in 0..1 with
 * smaller = nearer, so the comparison turns round. */
static uint8_t zfunc(uint32_t isp)
{
    static const uint8_t map[8] = { RZ_NEVER, RZ_GREATER, RZ_EQUAL, RZ_GEQUAL, RZ_LESS, RZ_NOTEQUAL, RZ_LEQUAL, RZ_ALWAYS };
    return map[(isp >> 29) & 7];
}

/* Translucent strips: the PowerVR sorts them per pixel (autosort) unless the game
 * selected presort (ISP_FEED_CFG bit 0). Here whole strips are drawn back to front by
 * their average depth; the sort is stable so flat 2D layers at one depth keep their
 * order. Fully transparent texels are discarded (alpha test > 0) so they write no
 * depth over what is drawn after them. */
static float s_key[TA_MAX_STRIPS];
static void sort_trans(int from, int to)
{
    int i, j;
    for (i = from; i < to; i++) {                    /* key: average z (0 near .. 1 far) */
        const RStrip *s = &s_s[i];
        float sum = 0;
        int k;
        for (k = 0; k < s->count; k++) sum += s_v[s->first + k].z;
        s_key[i] = s->count ? sum / (float)s->count : 0;
    }
    for (i = from + 1; i < to; i++) {                /* insertion sort, far first, stable */
        RStrip t = s_s[i];
        float kt = s_key[i];
        for (j = i - 1; j >= from && s_key[j] < kt; j--) { s_s[j + 1] = s_s[j]; s_key[j + 1] = s_key[j]; }
        s_s[j + 1] = t; s_key[j + 1] = kt;
    }
}


/* ---- fog -------------------------------------------------------------------------
 * TSP bits 22-23: 0 = look-up table, 1 = per vertex (offset colour's alpha),
 * 2 = none, 3 = table mode 2. The table (FOG_TABLE 0x200-0x3FC, 128 entries) is
 * indexed by a pseudo-logarithm of FOG_DENSITY x w (w = 1/z of the vertex); each
 * entry's high byte is the fog amount (255 = all fog colour). Colours: FOG_COL_RAM
 * 0x0B0 (table), FOG_COL_VERT 0x0B4 (vertex). Games also fade the screen with a
 * constant table and a black fog colour (this one does: 8C02156A). */
static float fog_density(void)
{
    uint32_t d = PVR(0x0B8);
    int e = (int)(signed char)(d & 0xFF);
    float m = (float)((d >> 8) & 0xFF) / 128.0f;
    while (e > 0) { m *= 2; e--; }
    while (e < 0) { m *= 0.5f; e++; }
    return m;
}
static uint32_t fog_table_at(float w, float den)
{
    float z = den * w, frac;
    int ex = 0, idx;
    uint32_t ent, a, b;
    if (!(z >= 1.0f)) z = 1.0f;
    if (z > 255.999f) z = 255.999f;
    while (z >= 2.0f) { z *= 0.5f; ex++; }          /* z = mantissa in [1,2) */
    frac = (z - 1.0f) * 16.0f;
    idx = ex * 16 + (int)frac;
    if (idx > 127) idx = 127;
    ent = PVR(0x200 + 4 * (uint32_t)idx) & 0xFFFF;
    a = (ent >> 8) & 0xFF; b = ent & 0xFF;          /* this step and the next: interpolate */
    frac -= (float)(int)frac;
    return (uint32_t)((float)a + ((float)b - (float)a) * frac + 0.5f);
}

/* ---- background plane ---------------------------------------------------------
 * The PowerVR draws a stored polygon behind everything: ISP_BACKGND_T (0x08C) points
 * at its parameters in the parameter buffer (PARAM_BASE 0x020, read through the 32-bit
 * VRAM path): ISP/TSP, TSP, TCW, then 3 vertices of x, y, z, [u, v], base colour,
 * [offset colour]; "skip" (bits 24-26) = words per vertex beyond x, y, z. Games use it
 * for the clear colour, full-screen images and fades. Drawn here as a full-screen
 * quad whose colour and UVs are interpolated from the three vertices. */
static uint32_t vram32p(uint32_t o)    /* 32-bit path offset -> word */
{
    o &= 0x7FFFFCu;
    return vram32(((o & 0x3FFFFCu) << 1) | ((o & 0x400000u) >> 20));
}
static float u2f(uint32_t u) { float f; memcpy(&f, &u, 4); return f; }
static int s_bg_trace = -1;
static uint32_t s_bg_last;

/* Appends the background strip; returns 1 if one was added. */
static int background(int *pns, int *pnv)
{
    uint32_t t = PVR(0x08C), base = (PVR(0x020) & 0xF00000u) + ((t >> 3) & 0x1FFFFFu) * 4u;
    uint32_t skip = (t >> 24) & 7, stride = (3 + skip) * 4, isp, tsp, tcw, a;
    float x[3], y[3], u[3], v[3];
    uint32_t col[3], ofs[3];
    int i, textured, offset, uv16, k;
    if (*pns >= TA_MAX_STRIPS || *pnv + 4 > TA_MAX_VERTS) return 0;
    isp = vram32p(base); tsp = vram32p(base + 4); tcw = vram32p(base + 8);
    textured = (isp >> 25) & 1; offset = (isp >> 24) & 1; uv16 = (isp >> 22) & 1;
    a = base + 12 + (t & 7) * stride;
    for (i = 0; i < 3; i++, a += stride) {
        uint32_t w = a + 12;
        x[i] = u2f(vram32p(a)); y[i] = u2f(vram32p(a + 4));
        u[i] = v[i] = 0;
        if (textured) {
            if (uv16) { uint32_t q = vram32p(w); u[i] = u2f(q & 0xFFFF0000u); v[i] = u2f(q << 16); w += 4; }
            else { u[i] = u2f(vram32p(w)); v[i] = u2f(vram32p(w + 4)); w += 8; }
        }
        col[i] = vram32p(w); w += 4;
        ofs[i] = offset ? vram32p(w) : 0;
        if (!(x[i] == x[i]) || !(y[i] == y[i]) || x[i] < -1e6f || x[i] > 1e6f) return 0;
    }
#if !defined(_XBOX)
    if (s_bg_trace < 0) s_bg_trace = getenv("CCS_TRACE_BG") != 0;
    if (s_bg_trace && col[0] != s_bg_last) {
        s_bg_last = col[0];
        fprintf(stderr, "   bg frame %u: col %08X %08X %08X tex %d tcw %08X tsp %08X (%.0f,%.0f)(%.0f,%.0f)(%.0f,%.0f)\n",
                (unsigned)s_frame_no, (unsigned)col[0], (unsigned)col[1], (unsigned)col[2], textured, (unsigned)tcw, (unsigned)tsp,
                x[0], y[0], x[1], y[1], x[2], y[2]);
    }
#endif
    {
        /* barycentric weights of the screen corners against the 3 vertices */
        static const float cx[4] = { 0, 640, 0, 640 }, cy[4] = { 0, 0, 480, 480 };
        float d = (y[1] - y[2]) * (x[0] - x[2]) + (x[2] - x[1]) * (y[0] - y[2]);
        RStrip *rs = &s_s[(*pns)++];
        int gouraud = (isp >> 23) & 1;
        memset(rs, 0, sizeof *rs);
        rs->list = TA_OPAQUE; rs->first = *pnv; rs->count = 4;
        rs->tex = textured ? texture_for(tcw, tsp) : 0;
        rs->blend_src = RB_ONE; rs->blend_dst = RB_ZERO;
        rs->zfunc = RZ_ALWAYS; rs->zwrite = 1; rs->cull = 0;
        rs->shading = (uint8_t)((tsp >> 6) & 3);
        rs->use_alpha = 1;
        rs->ignore_tex_alpha = (uint8_t)((tsp >> 19) & 1);
        rs->offset = (uint8_t)offset;
        rs->filter = (uint8_t)((tsp >> 13) & 3);
        rs->clamp_u = (uint8_t)((tsp >> 16) & 1); rs->clamp_v = (uint8_t)((tsp >> 15) & 1);
        rs->flip_u = (uint8_t)((tsp >> 18) & 1); rs->flip_v = (uint8_t)((tsp >> 17) & 1);
        rs->fog = ((tsp >> 22) & 3) != 2;
        rs->fog_color = (((tsp >> 22) & 3) == 1 ? PVR(0x0B4) : PVR(0x0B0)) & 0xFFFFFFu;
        for (k = 0; k < 4; k++) {
            RVertex *rv = &s_v[(*pnv)++];
            float w0 = 1, w1 = 0, w2 = 0, bd = u2f(PVR(0x088));
            int c;
            if (d > 1e-6f || d < -1e-6f) {
                w0 = ((y[1] - y[2]) * (cx[k] - x[2]) + (x[2] - x[1]) * (cy[k] - y[2])) / d;
                w1 = ((y[2] - y[0]) * (cx[k] - x[2]) + (x[0] - x[2]) * (cy[k] - y[2])) / d;
                w2 = 1 - w0 - w1;
            }
            if (!(bd > 1e-6f)) bd = 1e-6f;
            rv->x = cx[k]; rv->y = cy[k]; rv->rhw = bd; rv->z = 1.0f / (1.0f + bd);
            rv->u = w0 * u[0] + w1 * u[1] + w2 * u[2];
            rv->v = w0 * v[0] + w1 * v[1] + w2 * v[2];
            if (!gouraud) { rv->color = col[0]; rv->spec = ofs[0]; }
            else {
            rv->color = rv->spec = 0;
            for (c = 0; c < 32; c += 8) {
                float b = w0 * ((col[0] >> c) & 255) + w1 * ((col[1] >> c) & 255) + w2 * ((col[2] >> c) & 255);
                float o = w0 * ((ofs[0] >> c) & 255) + w1 * ((ofs[1] >> c) & 255) + w2 * ((ofs[2] >> c) & 255);
                rv->color |= (uint32_t)(b < 0 ? 0 : b > 255 ? 255 : b + 0.5f) << c;
                rv->spec |= (uint32_t)(o < 0 ? 0 : o > 255 ? 255 : o + 0.5f) << c;
            }
            }
            {   /* fog factor in spec alpha, as for the strips */
                uint32_t fm = (tsp >> 22) & 3, f = 0;
                if (fm == 1) f = rv->spec >> 24;
                else if (fm != 2) f = fog_table_at(1.0f / bd, fog_density());
                rv->spec = (rv->spec & 0xFFFFFFu) | ((255u - f) << 24);
            }
        }
    }
    return 1;
}

const RFrame *render_build(const TaFrame *ta)
{
    static const int order[3] = { TA_OPAQUE, TA_PUNCH, TA_TRANS };
    int pass, i, k, nv = 0, ns = 0, fogmode = 2;
    float fogden = fog_density();
    s_frame_no++;
    { unsigned ev = s_stats.evictions, cf = s_stats.create_failures;
      memset(&s_stats, 0, sizeof s_stats);
      s_stats.evictions = ev; s_stats.create_failures = cf; }
    background(&ns, &nv);
    for (pass = 0; pass < 3; pass++) {
        int pass_first = ns;
        for (i = 0; i < ta->nstrips; i++) {
            const TaStrip *ts = &ta->strips[i];
            RStrip *rs;
            uint32_t isp = ts->isp, tsp = ts->tsp;
            int textured = (ts->pcw >> 3) & 1;
            if (ts->list != order[pass] || ts->count < 3 || ns >= TA_MAX_STRIPS) continue;
            rs = &s_s[ns++];
            rs->list = ts->list;
            rs->first = nv; rs->count = ts->count;
            rs->tex = textured ? texture_for(ts->tcw, tsp) : 0;
            if (rs->tex) s_stats.textures_used++;
            rs->blend_src = (uint8_t)((tsp >> 29) & 7); rs->blend_dst = (uint8_t)((tsp >> 26) & 7);
            if (ts->list != TA_TRANS) { rs->blend_src = RB_ONE; rs->blend_dst = RB_ZERO; }
            rs->zfunc = zfunc(isp);
            rs->zwrite = !((isp >> 26) & 1);
            rs->cull = (uint8_t)((isp >> 27) & 3);
            rs->shading = (uint8_t)((tsp >> 6) & 3);
            rs->use_alpha = (uint8_t)((tsp >> 20) & 1);
            rs->ignore_tex_alpha = (uint8_t)((tsp >> 19) & 1);
            rs->offset = (uint8_t)((ts->pcw >> 2) & 1);
            rs->filter = (uint8_t)((tsp >> 13) & 3);
            rs->flip_u = (uint8_t)((tsp >> 18) & 1); rs->flip_v = (uint8_t)((tsp >> 17) & 1);
            rs->clamp_u = (uint8_t)((tsp >> 16) & 1); rs->clamp_v = (uint8_t)((tsp >> 15) & 1);
            rs->alpha_test = ts->list == TA_PUNCH ? (uint8_t)(PVR(0x11C) & 0xFF) : ts->list == TA_TRANS ? 1 : 0;
            {
                uint32_t fm = (tsp >> 22) & 3;
                rs->fog = fm != 2;
                rs->fog_color = (fm == 1 ? PVR(0x0B4) : PVR(0x0B0)) & 0xFFFFFFu;
                fogmode = (int)fm;
            }
            for (k = 0; k < ts->count && nv < TA_MAX_VERTS; k++) {
                const TaVertex *tv = &ta->verts[ts->first + k];
                RVertex *v = &s_v[nv++];
                float iw = tv->z > 1e-6f ? tv->z : 1e-6f;
                v->x = tv->x; v->y = tv->y;
                v->rhw = iw;
                v->z = 1.0f / (1.0f + iw);               /* 0..1, nearer (larger 1/w) is smaller */
                v->color = rs->use_alpha ? tv->base : (tv->base | 0xFF000000u);
                v->spec = rs->offset ? tv->offset & 0xFFFFFFu : 0;
                {
                    uint32_t f = 0;
                    if (fogmode == 1) f = tv->offset >> 24;
                    else if (fogmode != 2) f = fog_table_at(1.0f / iw, fogden);
                    v->spec |= (255u - f) << 24;
                }
                v->u = tv->u; v->v = tv->v;
            }
        }
        if (order[pass] == TA_TRANS && !(PVR(0x098) & 1)) sort_trans(pass_first, ns);
    }
    s_f.v = s_v; s_f.nv = nv; s_f.s = s_s; s_f.ns = ns;
    s_f.clear_color = 0xFF000000u;
    s_f.alpha_ref = (uint8_t)(PVR(0x11C) & 0xFF);
    s_stats.strips = (unsigned)ns; s_stats.verts = (unsigned)nv;
    for (i = 0; i < TEX_CACHE; i++) if (s_tex[i].tex) s_stats.cache_entries++;
    s_stats.cache_bytes = s_live_bytes;
    return &s_f;
}

/* ---- render to texture ------------------------------------------------------------ */
int render_rtt(int *w, int *h)
{
    uint32_t xc = PVR(0x068), yc = PVR(0x06C);
    int x1 = (int)((xc >> 16) & 0x7FF), y1 = (int)((yc >> 16) & 0x3FF);
    if (!(PVR(0x060) & 0x01000000u)) return 0;
    *w = x1 + 1; *h = y1 + 1;
    if (*w > 640) *w = 640;
    if (*h > 480) *h = 480;
    return *w > 0 && *h > 0;
}
void render_rtt_store(const uint32_t *argb, int pitch_px, int w, int h)
{
    uint32_t base = PVR(0x060) & 0x7FFFFFu, stride = (PVR(0x04C) & 0x1FFu) * 8u, ctrl = PVR(0x048);
    uint32_t mode = ctrl & 7, thr = (ctrl >> 8) & 0xFF, bpp = mode == 4 ? 3 : mode >= 5 ? 4 : 2;
    int x, y;
    if (!stride) stride = (uint32_t)w * bpp;
    for (y = 0; y < h; y++) {
        uint8_t *row = g_vram + ((base + (uint32_t)y * stride) & 0x7FFFFFu);
        for (x = 0; x < w; x++) {
            uint32_t c = argb[y * pitch_px + x], a = c >> 24, r = (c >> 16) & 255, g = (c >> 8) & 255, b = c & 255, v;
            uint8_t *q = row + (uint32_t)x * bpp;
            if ((uint32_t)(q - g_vram) + bpp > 0x800000u) break;
            switch (mode) {
            case 0: v = (r >> 3) << 10 | (g >> 3) << 5 | b >> 3; break;                            /* 0555 */
            case 1: v = (r >> 3) << 11 | (g >> 2) << 5 | b >> 3; break;                            /* 565 */
            case 2: v = (a >> 4) << 12 | (r >> 4) << 8 | (g >> 4) << 4 | b >> 4; break;            /* 4444 */
            case 3: v = (a >= thr ? 0x8000u : 0) | (r >> 3) << 10 | (g >> 3) << 5 | b >> 3; break; /* 1555 */
            case 4: q[0] = (uint8_t)b; q[1] = (uint8_t)g; q[2] = (uint8_t)r; continue;           /* 888 */
            case 5: v = c & 0xFFFFFFu; break;                                                      /* 0888 */
            default: v = c; break;                                                                 /* 8888 */
            }
            if (bpp == 2) { q[0] = (uint8_t)v; q[1] = (uint8_t)(v >> 8); }
            else { q[0] = (uint8_t)v; q[1] = (uint8_t)(v >> 8); q[2] = (uint8_t)(v >> 16); q[3] = (uint8_t)(v >> 24); }
        }
    }
    sh4_vram_written(base, (uint32_t)h * stride);
}
