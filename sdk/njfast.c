/* njfast.c - Ninja drawing routines written directly.
 *
 * On the SH-4 they push every vertex through the store queues as a 32-byte block; these do
 * the same arithmetic with SSE and write the result in one go. When something isn't as
 * expected, the recompiled original runs instead. (From the Triggerheart port.)
 *
 *   8C01D8A8  a model's vertices to the screen, one light and highlight
 *   8C01DAA4  the same for vertices that several bones share, added up bone by bone
 *   8C016460  strips of those, leaving out what faces away   -> TA vertex type 7
 *   8C023FEC  points as TA sprites (particles)
 *
 * A lit vertex, 32 bytes: w, x, y, 1/w, light, highlight (light to the 17th), the normal's x
 * and minus y (for reflections). */
#include <string.h>
#include "sh4rt.h"
#include "ta.h"

void sh4_report(const char *what, uint32_t a, uint32_t b);
int g_nj_original;                        /* test host: run the recompiled originals */

#define SCREEN_XF   0x8C10ACE0u           /* scale x, y, centre x, y */

static int ram_range(uint32_t a, uint32_t n) { return SH4_IS_RAM(a) && (a & 0xFFFFFFu) + n <= 0x1000000u; }
static uint8_t *ram(uint32_t a) { return (uint8_t *)SH4_RAMP(a); }

/* light^17, the highlight. Below 0.1 it is nothing a colour could show (and would sink into
 * denormal numbers, which are very slow to calculate with). */
static __m128 highlight(__m128 d)
{
    __m128 p;
    if (!_mm_comigt_ss(d, _mm_set_ss(0.1f))) return _mm_setzero_ps();
    p = _mm_mul_ss(d, d); p = _mm_mul_ss(p, p); p = _mm_mul_ss(p, p); p = _mm_mul_ss(p, p);
    return _mm_mul_ss(p, d);
}
/* The matrix for both: positions with x and y already times the screen scale; normals giving
 * x, minus y and the light in one go. */
typedef struct { __m128 p[4], n[3], centre; } Xf;
static void xf_light(Sh4Ctx *c, const float *q, Xf *m)
{
    const float *k = (const float *)ram(SCREEN_XF);
    __m128 scale = _mm_set_ps(0.0f, 1.0f, k[1], k[0]);
    int j;
    m->centre = _mm_set_ps(0.0f, 0.0f, k[3], k[2]);
    for (j = 0; j < 4; j++) m->p[j] = _mm_mul_ps(_mm_loadu_ps(&XF(j * 4)), scale);
    for (j = 0; j < 3; j++) {
        __m128 col = _mm_loadu_ps(&XF(j * 4)), t = _mm_mul_ps(_mm_loadu_ps(q), col), y;
        t = _mm_add_ss(_mm_add_ss(t, _mm_shuffle_ps(t, t, 1)), _mm_shuffle_ps(t, t, 2));
        t = _mm_mul_ss(t, SS(q[3]));                      /* the light's part: L . column, times its strength */
        y = _mm_sub_ss(_mm_setzero_ps(), SS(XF(j * 4 + 1)));
        m->n[j] = _mm_movelh_ps(_mm_unpacklo_ps(col, y), t);
    }
}
/* The end of a vertex: v = x, y (scaled), -w; nl = normal x, minus y, light. */
static uint32_t finish(float *d, __m128 v, __m128 nl, __m128 centre)
{
    __m128 z = _mm_shuffle_ps(v, v, 2), iz = _mm_div_ss(_mm_set_ss(-1.0f), z), l = _mm_shuffle_ps(nl, nl, 2);
    v = _mm_add_ps(_mm_mul_ps(v, _mm_shuffle_ps(iz, iz, 0)), centre);
    z = _mm_sub_ss(_mm_setzero_ps(), z);
    SS_PUT(d[0], z);
    _mm_storel_pi((__m64 *)&d[1], v);
    SS_PUT(d[3], iz);
    SS_PUT(d[4], l); SS_PUT(d[5], highlight(l));
    _mm_storel_pi((__m64 *)&d[6], nl);
    return (uint32_t)!_mm_comigt_ss(z, _mm_set_ss(1.0f));     /* near: w <= 1 */
}

void h_nj_light_spec(Sh4Ctx *c, Sh4Fn original)
{
    uint32_t a = R(4), src, dst, to, n, i, near_count = 0;
    const float *s;
    Xf m;
    if (g_nj_original || !ram_range(a, 36) || (c->fpscr & (FPSCR_SZ | FPSCR_PR))) { original(c); return; }
    n = RD32(a + 20); src = RD32(a + 24); dst = to = RD32(a + 32);
    if (!n || n > 0x8000u || !ram_range(src, n * 24)) { original(c); return; }
    if ((dst & 0xFC000000u) == 0xE0000000u) to = sh4_sq_target(dst, n * 32);
    if (!to || !ram_range(to, n * 32)) { original(c); return; }
    xf_light(c, (const float *)ram(a), &m);
    s = (const float *)ram(src);
    for (i = 0; i < n; i++, s += 6) {
        __m128 v = _mm_add_ps(_mm_mul_ps(m.p[0], _mm_load1_ps(&s[0])), _mm_mul_ps(m.p[1], _mm_load1_ps(&s[1])));
        __m128 nl = _mm_add_ps(_mm_mul_ps(m.n[0], _mm_load1_ps(&s[3])), _mm_mul_ps(m.n[1], _mm_load1_ps(&s[4])));
        v = _mm_add_ps(v, _mm_add_ps(_mm_mul_ps(m.p[2], _mm_load1_ps(&s[2])), m.p[3]));
        nl = _mm_add_ps(nl, _mm_mul_ps(m.n[2], _mm_load1_ps(&s[5])));
        near_count += finish((float *)ram(to + i * 32), v, nl, m.centre);
    }
    R(2) = dst + n * 32;
    R(0) = near_count;
}

/* Vertices with a weight per bone: 28 bytes, the last word the target's index and the weight.
 * r5's second byte: 0 the first bone (stores), 1 others (add), 2 the last (adds and finishes). */
#define WEIGHT_SCALE 0x8C10B11Cu
void h_nj_light_bones(Sh4Ctx *c, Sh4Fn original)
{
    uint32_t a = R(4), src, dst, n, i, near_count = 0, mode = (R(5) >> 8) & 0xFFu;
    const float *s, *q, *k;
    __m128 p0, p1, p2, p3, n0, n1, n2, ws, scale, centre, l;
    if (g_nj_original || !ram_range(a, 32) || (c->fpscr & (FPSCR_SZ | FPSCR_PR))) { original(c); return; }
    n = RD32(a + 20); src = RD32(a + 24); dst = RD32(a + 28);
    if (!n || n > 0x8000u || !ram_range(src, n * 28) || !SH4_IS_RAM(dst)) { original(c); return; }
    q = (const float *)ram(a); k = (const float *)ram(SCREEN_XF);
    {   /* normals have no 4th part, positions a 1 there: the weight itself is kept in it */
        const __m128 xyz = _mm_set_ps(0.0f, 1.0f, 1.0f, 1.0f);
        p0 = _mm_mul_ps(_mm_loadu_ps(&XF(0)), xyz); p1 = _mm_mul_ps(_mm_loadu_ps(&XF(4)), xyz); p2 = _mm_mul_ps(_mm_loadu_ps(&XF(8)), xyz);
        n0 = p0; n1 = p1; n2 = p2;
        p3 = _mm_mul_ps(_mm_loadu_ps(&XF(12)), xyz);
        if (!mode) p3 = _mm_add_ps(p3, _mm_set_ps(1.0f, 0.0f, 0.0f, 0.0f));
    }
    ws = SS(*(const float *)ram(WEIGHT_SCALE));
    scale = _mm_set_ps(0.0f, 1.0f, k[1], k[0]); centre = _mm_set_ps(0.0f, 0.0f, k[3], k[2]);
    l = _mm_mul_ps(_mm_loadu_ps(q), _mm_set1_ps(q[3]));
    s = (const float *)ram(src);
    for (i = 0; i < n; i++, s += 7) {
        uint32_t w4 = *(const uint32_t *)&s[6];
        float *d = (float *)ram(dst + (uint32_t)((int32_t)(int16_t)w4 * 32));
        __m128 w = _mm_mul_ss(_mm_cvtsi32_ss(_mm_setzero_ps(), (int)(w4 >> 16)), ws), v, m;
        w = _mm_shuffle_ps(w, w, 0);
        v = _mm_add_ps(_mm_mul_ps(p0, _mm_load1_ps(&s[0])), _mm_mul_ps(p1, _mm_load1_ps(&s[1])));
        v = _mm_mul_ps(_mm_add_ps(v, _mm_add_ps(_mm_mul_ps(p2, _mm_load1_ps(&s[2])), p3)), w);
        m = _mm_add_ps(_mm_mul_ps(n0, _mm_load1_ps(&s[3])), _mm_mul_ps(n1, _mm_load1_ps(&s[4])));
        m = _mm_mul_ps(_mm_add_ps(m, _mm_mul_ps(n2, _mm_load1_ps(&s[5]))), w);
        if (mode) { v = _mm_add_ps(v, _mm_loadu_ps(d)); m = _mm_add_ps(m, _mm_loadu_ps(d + 4)); }
        if (mode < 2) { _mm_storeu_ps(d, v); _mm_storeu_ps(d + 4, m); continue; }
        {   /* all bones in: light and to the screen */
            __m128 t = _mm_mul_ps(l, m), y = _mm_sub_ss(_mm_setzero_ps(), _mm_shuffle_ps(m, m, 1));
            t = _mm_add_ss(_mm_add_ss(t, _mm_shuffle_ps(t, t, 1)), _mm_shuffle_ps(t, t, 2));
            near_count += finish(d, _mm_mul_ps(v, scale), _mm_movelh_ps(_mm_unpacklo_ps(m, y), t), centre);
        }
    }
    R(6) = near_count;
    R(0) = near_count;
}

/* Strips as in 8C01DAA4's output, without the triangles that face away: what is left goes out
 * as shorter strips. r4 strips, r5 vertices, r6 how many | user words << 14, r7 destination,
 * fr4 the least light, fr5 UV scale. */
#define NVERT_TOTAL 0x8C10AD58u
#define NOUT_TOTAL  0x8C10AD5Cu
#define FLIP_FLAG   0x8C10AD44u           /* bit 31: the other side faces us */
typedef struct { const uint32_t *v; const int16_t *uv; } Corner;
static void put_uv(float *o, const int16_t *p, __m128 uvs)
{
    __m128 t = _mm_unpacklo_ps(_mm_cvtsi32_ss(_mm_setzero_ps(), p[0]), _mm_cvtsi32_ss(_mm_setzero_ps(), p[1]));
    _mm_storel_pi((__m64 *)o, _mm_mul_ps(t, uvs));
}
static uint32_t beyond(int32_t x, int32_t y)
{
    return (uint32_t)(x < 0) | (uint32_t)(x > 0x44200000) << 1 | (uint32_t)(y < 0) << 2 | (uint32_t)(y > 0x43F00000) << 3;
}
static uint32_t put_strip(const Corner *q, int n, uint32_t a, int direct, __m128 least, __m128 uvs)
{
    int k;
    if (direct) {
        uint32_t out = 15;
        TaVertex *v = ta_strip_direct(n);
        if (v) {
            for (k = 0; k < n; k++) {
                const uint32_t *s = q[k].v;
                uint32_t *o = (uint32_t *)&v[k];
                if (out) out &= beyond((int32_t)s[1], (int32_t)s[2]);
                o[0] = s[1]; o[1] = s[2]; o[2] = s[3];
                SS_PUT(((float *)o)[4], _mm_max_ss(_mm_add_ss(SS(((const float *)s)[4]), least), least));
                o[5] = s[5];
                put_uv(&v[k].u, q[k].uv, uvs);
            }
            if (out) ta_strip_cancel(n); else ta_shade_spec(v, n);
        }
        return a + (uint32_t)n * 32u;
    }
    for (k = 0; k < n; k++, a += 32) {
        const uint32_t *s = q[k].v;
        uint32_t t = sh4_sq_target(a, 32), *o;
        if (!t || !SH4_IS_RAM(t)) { sh4_report("Ninja strips: no place for them", a, t); return a; }
        o = (uint32_t *)ram(t);
        o[0] = k == n - 1 ? 0xF0000000u : 0xE0000000u;
        o[1] = s[1]; o[2] = s[2]; o[3] = s[3];
        put_uv((float *)&o[4], q[k].uv, uvs);
        SS_PUT(((float *)o)[6], _mm_max_ss(_mm_add_ss(SS(((const float *)s)[4]), least), least));
        o[7] = s[5];
    }
    return a;
}
void h_nj_strip_spec(Sh4Ctx *c, Sh4Fn original)
{
    static Corner run[1024];
    uint32_t count = R(6) & 0x3FFFu, user = (R(6) >> 14) & 3u, total = 0, sent = 0, a = R(7), i;
    __m128 least = SS(FR(4)), uvs = _mm_load1_ps(&FR(5));
    const int16_t *p;
    const uint8_t *base;
    int direct, flip0;
    if (g_nj_original || !count || !ram_range(R(4), 4) || !SH4_IS_RAM(R(5)) || (c->fpscr & (FPSCR_SZ | FPSCR_PR)) ||
        (a & 0xFC00001Fu) != 0xE0000000u) { original(c); return; }
    direct = sh4_sq_is_ta(a);
    if (direct ? !ta_direct(7) : !(i = sh4_sq_target(a, 32)) || !SH4_IS_RAM(i)) { original(c); return; }
    p = (const int16_t *)ram(R(4)); base = ram(R(5));
    flip0 = (int)(RD32(FLIP_FLAG) >> 31);
    for (i = 0; i < count; i++) {
        int n = *p++, flip = flip0, k, m = 0;
        Corner q0, q1, q2;
        if (n < 0) { n = -n; flip ^= 1; }
        total += (uint32_t)n;
        q0.v = (const uint32_t *)(base + p[0] * 32); q0.uv = p + 1; p += 3;
        q1.v = (const uint32_t *)(base + p[0] * 32); q1.uv = p + 1; p += 3;
        for (k = 2; k < n; k++, flip ^= 1) {
            const float *f0 = (const float *)q0.v, *f1 = (const float *)q1.v, *f2;
            __m128 x1 = SS(f1[1]), y1 = SS(f1[2]), l, r;
            int seen;
            q2.v = (const uint32_t *)(base + p[0] * 32); q2.uv = p + 1; p += 3 + user;
            f2 = (const float *)q2.v;
            l = _mm_mul_ss(_mm_sub_ss(SS(f2[1]), x1), _mm_sub_ss(SS(f0[2]), y1));
            r = _mm_mul_ss(_mm_sub_ss(SS(f0[1]), x1), _mm_sub_ss(SS(f2[2]), y1));
            seen = flip ? _mm_comigt_ss(l, r) : _mm_comilt_ss(l, r);
            if (seen) {
                if (!m) run[m++] = q0;
                run[m++] = q1;
                if (m >= 1022) { run[m] = q2; a = put_strip(run, m + 1, a, direct, least, uvs); sent += (uint32_t)m + 1; m = 0; }   /* (no strip is this long) */
            } else if (m) {
                run[m++] = q1;
                a = put_strip(run, m, a, direct, least, uvs); sent += (uint32_t)m; m = 0;
            }
            q0 = q1; q1 = q2;
        }
        if (m) { run[m++] = q1; a = put_strip(run, m, a, direct, least, uvs); sent += (uint32_t)m; }
    }
    WR32(NVERT_TOTAL, RD32(NVERT_TOTAL) + total);
    WR32(NOUT_TOTAL, RD32(NOUT_TOTAL) + sent);
    R(7) = a; R(0) = a;
}

/* 8C023FEC  points as small squares facing the camera (njDrawSprite-like): r4 points (x, y, z), r5 how many, fr4 and fr5 half the size.
 * Each becomes a TA sprite, 64 bytes, in the list at *8C10B10C, which moves on. Points nearer
 * or farther than the limits at 8C10AD10 are left out; here also those beside the screen. */
#define POINT_LIST  0x8C10B10Cu
#define POINT_LIMIT 0x8C10AD10u            /* farthest, nearest */
#define POINT_SCALE 0x8C10ACF8u
void h_nj_points(Sh4Ctx *c, Sh4Fn original)
{
    uint32_t n = R(5), a = RD32(POINT_LIST), t, i;
    const float *p, *k = (const float *)ram(SCREEN_XF), *lim = (const float *)ram(POINT_LIMIT);
    __m128 c0, c1, c2, c3, scale, centre, size, far_, near_, minus1 = _mm_set_ss(-1.0f);
    if (g_nj_original || !n || n > 0x10000u || !ram_range(R(4), n * 12) || (c->fpscr & (FPSCR_SZ | FPSCR_PR)) ||
        (a & 0xFC00001Fu) != 0xE0000000u || !(t = sh4_sq_target(a, n * 64)) || !ram_range(t, n * 64)) { original(c); return; }
    p = (const float *)ram(R(4));
    scale = _mm_set_ps(0.0f, 1.0f, k[1], k[0]); centre = _mm_set_ps(0.0f, 0.0f, k[3], k[2]);
    c0 = _mm_mul_ps(_mm_loadu_ps(&XF(0)), scale); c1 = _mm_mul_ps(_mm_loadu_ps(&XF(4)), scale);
    c2 = _mm_mul_ps(_mm_loadu_ps(&XF(8)), scale); c3 = _mm_mul_ps(_mm_loadu_ps(&XF(12)), scale);
    size = _mm_mul_ps(_mm_unpacklo_ps(SS(FR(4)), SS(FR(5))), _mm_load1_ps((const float *)ram(POINT_SCALE)));
    far_ = SS(lim[0]); near_ = SS(lim[1]);
    for (i = 0; i < n; i++, p += 3) {
        union { float f[4]; uint32_t u[4]; } lo, hi;     /* x - w, y - h; x + w, y + h */
        uint32_t *o, iz;
        __m128 v, w, z, h;
        v = _mm_add_ps(_mm_mul_ps(c0, _mm_load1_ps(&p[0])), _mm_mul_ps(c1, _mm_load1_ps(&p[1])));
        v = _mm_add_ps(v, _mm_add_ps(_mm_mul_ps(c2, _mm_load1_ps(&p[2])), c3));
        z = _mm_shuffle_ps(v, v, 2);                      /* -w */
        w = _mm_sub_ss(_mm_setzero_ps(), z);
        if (_mm_comigt_ss(near_, w) || _mm_comigt_ss(w, far_)) continue;
        w = _mm_div_ss(minus1, z);
        _mm_store_ss((float *)&iz, w);
        w = _mm_shuffle_ps(w, w, 0);
        v = _mm_add_ps(_mm_mul_ps(v, w), centre); h = _mm_mul_ps(size, w);
        _mm_storeu_ps(lo.f, _mm_sub_ps(v, h)); _mm_storeu_ps(hi.f, _mm_add_ps(v, h));
        if ((int32_t)hi.u[0] < 0 || (int32_t)hi.u[1] < 0 || (int32_t)lo.u[0] > 0x44200000 || (int32_t)lo.u[1] > 0x43F00000) continue;
        o = (uint32_t *)ram(t);
        o[0] = 0xF0000000u;
        o[1] = lo.u[0]; o[2] = hi.u[1]; o[3] = iz;
        o[4] = lo.u[0]; o[5] = lo.u[1]; o[6] = iz;
        o[7] = hi.u[0]; o[8] = lo.u[1]; o[9] = iz;
        o[10] = hi.u[0]; o[11] = hi.u[1]; o[12] = 0;
        o[13] = 0x00003F80u; o[14] = 0; o[15] = 0x3F800000u;
        a += 64; t += 64;
    }
    R(1) = a;
    WR32(POINT_LIST, a);
}
