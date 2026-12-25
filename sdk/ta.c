/* ta.c - PowerVR TA parameter stream parser (README §5.5).
 *
 * Input: 32-byte blocks as written to the TA FIFO. Parameters are 32 or 64 bytes;
 * a 64-byte one arrives as two blocks. Parameter control word (word 0):
 *   31-29 para type: 0 end of list, 1 user tile clip, 2 object list set,
 *         4 polygon/modifier global, 5 sprite global, 7 vertex
 *   28    end of strip (vertex)
 *   26-24 list type: 0 opaque, 1 opaque modvol, 2 translucent, 3 trans modvol, 4 punch-through
 *   7 shadow, 6 volume (two volumes), 5-4 colour type (0 packed, 1 float,
 *   2 intensity, 3 intensity with the previous face colour), 3 texture, 2 offset,
 *   1 Gouraud, 0 16-bit UV
 */
#include <string.h>
#include "ta.h"

void sh4_holly_event(int bit);           /* runtime: raise a Holly interrupt event */

static TaFrame s_frame;

static int s_list = -1;                  /* current list type, -1 = none open */
static uint32_t s_pcw, s_isp, s_tsp, s_tcw;
static int s_vtype = -1;                 /* vertex parameter type for the current global */
static int s_sprite;
static float s_face[4] = { 1, 1, 1, 1 }, s_faceoff[4];   /* intensity colours (A R G B) */
static uint32_t s_sprite_base, s_sprite_off;
static int s_strip = -1;                 /* index of the open strip, -1 = none */
static uint32_t s_pend[16];              /* first half of a 64-byte parameter */
static int s_pending;                    /* 0, or 1 when waiting for the second half */

static float f32(uint32_t v) { float f; memcpy(&f, &v, 4); return f; }
static float uv16(uint32_t bits16) { return f32(bits16 << 16); }

static uint32_t argbf(float a, float r, float g, float b)
{
    #define C(x) ((uint32_t)((x) <= 0 ? 0 : (x) >= 1 ? 255 : (int)((x) * 255.0f + 0.5f)))
    return (C(a) << 24) | (C(r) << 16) | (C(g) << 8) | C(b);
    #undef C
}
static uint32_t intensity(const float *face, float i)
{
    return argbf(face[0], face[1] * i, face[2] * i, face[3] * i);
}

void ta_frame_reset(void)
{
    s_frame.nverts = s_frame.nstrips = s_frame.nmodtri = 0;
    s_frame.blocks = s_frame.globals = s_frame.vertices = s_frame.dropped = s_frame.unsupported = s_frame.lists_ended = 0;
    memset(s_frame.strips_per_list, 0, sizeof s_frame.strips_per_list);
    s_list = -1; s_strip = -1; s_pending = 0; s_vtype = -1;
}

const TaFrame *ta_frame(void) { return &s_frame; }

/* vertex parameter type for the current global parameter (PowerVR "vertex
 * parameter types" 0-17), or -1 if unsupported */
static int vertex_type(uint32_t pcw, int list, int sprite)
{
    int tex = (pcw >> 3) & 1, col = (pcw >> 4) & 3, uv = pcw & 1, vol = (pcw >> 6) & 1;
    if (list == TA_OPAQUE_MOD || list == TA_TRANS_MOD) return 17;
    if (sprite) return tex ? 16 : 15;
    if (vol) return -1;                                   /* two-volume (types 9-14): not used so far */
    if (!tex) return col == 0 ? 0 : col == 1 ? 1 : 2;
    if (col == 0) return uv ? 4 : 3;
    if (col == 1) return uv ? 6 : 5;
    return uv ? 8 : 7;
}
static int vertex_size(int t) { return (t == 5 || t == 6 || t >= 11) ? 64 : 32; }

static int global_size(uint32_t pcw)
{
    int col = (pcw >> 4) & 3, off = (pcw >> 2) & 1, vol = (pcw >> 6) & 1;
    if (((pcw >> 29) & 7) == 5) return 32;                /* sprite */
    if (vol) return col == 2 ? 64 : 32;
    return (col == 2 && off) ? 64 : 32;
}

static void open_strip(void)
{
    TaStrip *st;
    if (s_frame.nstrips >= TA_MAX_STRIPS) { s_strip = -1; return; }
    st = &s_frame.strips[s_frame.nstrips];
    st->pcw = s_pcw; st->isp = s_isp; st->tsp = s_tsp; st->tcw = s_tcw;
    st->list = s_list; st->first = s_frame.nverts; st->count = 0; st->sprite = 0;
    s_strip = s_frame.nstrips++;
    s_frame.strips_per_list[s_list]++;
}

static void add_vertex(float x, float y, float z, float u, float v, uint32_t base, uint32_t off)
{
    TaVertex *tv;
    if (s_strip < 0) open_strip();
    if (s_strip < 0 || s_frame.nverts >= TA_MAX_VERTS) { s_frame.dropped++; return; }
    tv = &s_frame.verts[s_frame.nverts++];
    tv->x = x; tv->y = y; tv->z = z; tv->u = u; tv->v = v; tv->base = base; tv->offset = off;
    s_frame.strips[s_strip].count++;
}

static void global_param(const uint32_t *w)
{
    s_pcw = w[0]; s_isp = w[1]; s_tsp = w[2]; s_tcw = w[3];
    s_sprite = ((w[0] >> 29) & 7) == 5;
    if (s_list < 0) s_list = (w[0] >> 24) & 7;           /* the first global of a list sets its type */
    if (s_list >= TA_LISTS) s_list = TA_OPAQUE;
    s_vtype = vertex_type(w[0], s_list, s_sprite);
    if (s_sprite) { s_sprite_base = w[4]; s_sprite_off = w[5]; }
    else if (((w[0] >> 4) & 3) == 2) {                    /* intensity: face colour (and offset) */
        if (global_size(w[0]) == 64) {                    /* type 2: words 4-7 other fields, face 8-11, offset 12-15 */
            s_face[0] = f32(w[8]); s_face[1] = f32(w[9]); s_face[2] = f32(w[10]); s_face[3] = f32(w[11]);
            s_faceoff[0] = f32(w[12]); s_faceoff[1] = f32(w[13]); s_faceoff[2] = f32(w[14]); s_faceoff[3] = f32(w[15]);
        } else {                                          /* type 1: face colour in words 4-7 */
            s_face[0] = f32(w[4]); s_face[1] = f32(w[5]); s_face[2] = f32(w[6]); s_face[3] = f32(w[7]);
        }
    }
    s_strip = -1;
    s_frame.globals++;
}

static void vertex_param(const uint32_t *w)
{
    int t = s_vtype, eos = (w[0] >> 28) & 1;
    float x = f32(w[1]), y = f32(w[2]), z = f32(w[3]);
    s_frame.vertices++;
    switch (t) {
    case 0: add_vertex(x, y, z, 0, 0, w[6], 0); break;
    case 1: add_vertex(x, y, z, 0, 0, argbf(f32(w[4]), f32(w[5]), f32(w[6]), f32(w[7])), 0); break;
    case 2: add_vertex(x, y, z, 0, 0, intensity(s_face, f32(w[6])), 0); break;
    case 3: add_vertex(x, y, z, f32(w[4]), f32(w[5]), w[6], w[7]); break;
    case 4: add_vertex(x, y, z, uv16(w[4] >> 16), uv16(w[4] & 0xFFFF), w[6], w[7]); break;
    case 5: add_vertex(x, y, z, f32(w[4]), f32(w[5]),
                       argbf(f32(w[8]), f32(w[9]), f32(w[10]), f32(w[11])),
                       argbf(f32(w[12]), f32(w[13]), f32(w[14]), f32(w[15]))); break;
    case 6: add_vertex(x, y, z, uv16(w[4] >> 16), uv16(w[4] & 0xFFFF),
                       argbf(f32(w[8]), f32(w[9]), f32(w[10]), f32(w[11])),
                       argbf(f32(w[12]), f32(w[13]), f32(w[14]), f32(w[15]))); break;
    case 7: add_vertex(x, y, z, f32(w[4]), f32(w[5]), intensity(s_face, f32(w[6])), intensity(s_faceoff, f32(w[7]))); break;
    case 8: add_vertex(x, y, z, uv16(w[4] >> 16), uv16(w[4] & 0xFFFF), intensity(s_face, f32(w[6])), intensity(s_faceoff, f32(w[7]))); break;
    case 15: case 16: {                                   /* sprite: quad A B C D, D's z from the plane */
        float ax = f32(w[1]), ay = f32(w[2]), az = f32(w[3]), bx = f32(w[4]), by = f32(w[5]), bz = f32(w[6]);
        float cx = f32(w[7]), cy = f32(w[8]), cz = f32(w[9]), dx = f32(w[10]), dy = f32(w[11]);
        float au = 0, av = 0, bu = 0, bv = 0, cu = 0, cv = 0, du, dv, dz;
        if (t == 16) { au = uv16(w[13] >> 16); av = uv16(w[13] & 0xFFFF); bu = uv16(w[14] >> 16); bv = uv16(w[14] & 0xFFFF);
                       cu = uv16(w[15] >> 16); cv = uv16(w[15] & 0xFFFF); }
        du = au + cu - bu; dv = av + cv - bv; dz = az + cz - bz;
        s_strip = -1; open_strip();
        if (s_strip >= 0) s_frame.strips[s_strip].sprite = 1;
        add_vertex(ax, ay, az, au, av, s_sprite_base, s_sprite_off);
        add_vertex(bx, by, bz, bu, bv, s_sprite_base, s_sprite_off);
        add_vertex(dx, dy, dz, du, dv, s_sprite_base, s_sprite_off);
        add_vertex(cx, cy, cz, cu, cv, s_sprite_base, s_sprite_off);
        s_strip = -1;
        return;
    }
    case 17:                                              /* modifier-volume triangle */
        if (s_frame.nmodtri < TA_MAX_MODTRI) {
            int k;
            for (k = 0; k < 9; k++) s_frame.modtri[s_frame.nmodtri][k] = f32(w[1 + k]);
            s_frame.modlist[s_frame.nmodtri++] = s_list;
        } else s_frame.dropped++;
        return;
    default:
        s_frame.unsupported++;
        return;
    }
    if (eos) s_strip = -1;
}

void ta_input(const uint32_t *blk)
{
    const uint32_t *w = blk;
    uint32_t full[16];
    int para, need;
    s_frame.blocks++;
    if (s_pending) {                                      /* second half of a 64-byte parameter */
        memcpy(full, s_pend, 32); memcpy(full + 8, blk, 32);
        s_pending = 0;
        para = (full[0] >> 29) & 7;
        if (para == 7) vertex_param(full); else global_param(full);
        return;
    }
    para = (w[0] >> 29) & 7;
    switch (para) {
    case 0:                                               /* end of list */
        {   /* Holly: end-of-list interrupt for that list. An empty list (no global
             * parameter, just this word) takes its type from the end-of-list word's own
             * list-type field, as hardware does: KAMUI2 sends empty lists and waits for
             * their interrupt (its transfer queue stalled on an empty opaque list). */
            static const int bits[5] = { 7, 8, 9, 10, 21 };
            int list = s_list >= 0 ? s_list : (int)((w[0] >> 24) & 7);
            if (list < TA_LISTS) sh4_holly_event(bits[list]);
        }
        s_list = -1; s_strip = -1; s_frame.lists_ended++;
        return;
    case 1: case 2:                                       /* user tile clip / object list set */
        return;
    case 4: case 5:
        need = global_size(w[0]);
        if (need == 64) { memcpy(s_pend, w, 32); s_pending = 1; return; }
        global_param(w);
        return;
    case 7:
        if (s_vtype >= 0 && vertex_size(s_vtype) == 64) { memcpy(s_pend, w, 32); s_pending = 1; return; }
        vertex_param(w);
        return;
    default:
        s_frame.unsupported++;
        return;
    }
}
