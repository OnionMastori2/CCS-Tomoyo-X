/* host_main.c - run the recompiled game on a PC (test host, README §8).
 *
 * Loads 1ST_READ.BIN into guest RAM at 0x8C010000 and calls the recompiled
 * entry point. With no native SDK layer yet, it runs until the game first
 * touches hardware and reports where.
 *
 * Usage: host_main <1ST_READ.BIN>
 */
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <signal.h>
#include <unistd.h>
#include <time.h>
#include <string.h>
#include <sys/stat.h>
#include <pthread.h>
#include <ucontext.h>
#include "../runtime/sh4rt.h"
#include "../sdk/sdk.h"
#include "../sdk/platform.h"
#include "../sdk/ta.h"

static unsigned long s_renders;
static uint32_t s_watch_addr, s_watch_last;   /* CCS_WATCH_ADDR: report changes of a RAM word */

void SH4_CALL f_8C010000(Sh4Ctx *c);
int sh4_init(const void *image, uint32_t size, uint32_t load_addr);
void sh4_set_fault_hook(void (*hook)(const char *, uint32_t, uint32_t));

static unsigned long s_reads, s_writes;
static unsigned long s_vblanks;

/* platform interface (sdk/platform.h) for the test host */
/* CCS_SPEED=<n>: run the guest's clock and vblanks n times faster (to reach later
 * parts of the game within a short test run). */
static unsigned s_speed = 1;
static unsigned long long host_clock_us(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ((unsigned long long)ts.tv_sec * 1000000ull + (unsigned long long)ts.tv_nsec / 1000ull) * s_speed;
}

/* No pad on the test host. CCS_PAD=<hex buttons> presses those Dreamcast buttons for
 * 6 of every 60 vblank ticks, starting 1 second in (e.g. 8 = Start, 4 = A, 2 = B). */
static volatile unsigned long s_ticks;
void plat_pad_read(int port, PlatPad *out)
{
    /* CCS_DUMP=addr,len,sec[,sec...]: hex-dump guest memory at those times (seconds) */
    if (port == 0 && getenv("CCS_DUMP")) {
        static int done[8];
        const char *p = getenv("CCS_DUMP");
        char *e;
        uint32_t a = (uint32_t)strtoul(p, &e, 16), n = (uint32_t)strtoul(e + 1, &e, 0), i;
        int k = 0;
        while (*e == ',' && k < 8) {
            double t = strtod(e + 1, &e);
            if (!done[k] && s_ticks >= (unsigned long)(t * 60)) {
                done[k] = 1;
                fprintf(stderr, "   dump %08X @%.1fs:", (unsigned)a, t);
                for (i = 0; i < n; i += 4) { if (!(i & 31)) fprintf(stderr, "\n   %04X:", (unsigned)i); fprintf(stderr, " %08X", (unsigned)RD32(a + i)); }
                fprintf(stderr, "\n");
            }
            k++;
        }
    }
    /* CCS_UNLOCK=1: set the game's unlock flag bytes (8C1A5728, read by 8C08C4E4 etc.)
     * once the title is up, to reach locked stages, secrets and Snack Hunter here. */
    if (port == 0 && getenv("CCS_UNLOCK") && s_ticks > 40 * 60) {
        uint32_t a;
        for (a = 0x8C1A5728u; a < 0x8C1A5730u; a++) WR8(a, 0xFF);
    }
    out->buttons = 0; out->ltrig = out->rtrig = 0; out->x = out->y = 0x80;
    if (port == 0 && getenv("CCS_PAD") && s_ticks >= 60 && s_ticks % 60 < 6 &&
        (!getenv("CCS_PAD_UNTIL") || s_ticks < (unsigned long)atoi(getenv("CCS_PAD_UNTIL")) * 60))
        out->buttons = (unsigned short)strtoul(getenv("CCS_PAD"), 0, 16);
    /* CCS_PAD_SCRIPT="t:hex,t:hex,...": press buttons for 6 ticks at t seconds
     * (fractions allowed), e.g. "40:8,42:20,42.5:20,43:4" = Start, Down, Down, A. */
    if (port == 0 && getenv("CCS_PAD_SCRIPT")) {
        const char *p = getenv("CCS_PAD_SCRIPT");
        while (*p) {
            double t = strtod(p, (char **)&p);
            unsigned long at = (unsigned long)(t * 60.0), mask;
            if (*p == ':') p++;
            mask = strtoul(p, (char **)&p, 16);
            if (s_ticks >= at && s_ticks < at + 6) out->buttons |= (unsigned short)mask;
            while (*p == ',' || *p == ' ') p++;
        }
    }
}

/* Fibers with ucontext. The first call makes the running code the main fiber. */
typedef struct HostFiber { ucontext_t uc; void (*fn)(void *); void *arg; } HostFiber;
static HostFiber s_main_fiber, *s_cur_fiber;
static void fiber_entry(unsigned hi, unsigned lo)
{
    HostFiber *f = (HostFiber *)(((uintptr_t)hi << 16 << 16) | (uintptr_t)lo);
    f->fn(f->arg);
    fprintf(stderr, "host: fiber function returned\n");
    exit(3);
}
plat_fiber plat_fiber_self(void)
{
    if (!s_cur_fiber) s_cur_fiber = &s_main_fiber;
    return s_cur_fiber;
}
plat_fiber plat_fiber_create(void (*fn)(void *), void *arg)
{
    HostFiber *f = (HostFiber *)calloc(1, sizeof *f);
    static int made;
    if (getenv("CCS_TRACE_FIBER")) fprintf(stderr, "   fiber create #%d\n", ++made);
    size_t size = getenv("CCS_FIBER_STACK") ? (size_t)strtoul(getenv("CCS_FIBER_STACK"), 0, 0) : (1u << 20);   /* Xbox: 256 KB */
    uintptr_t v = (uintptr_t)f;
    f->fn = fn; f->arg = arg;
    getcontext(&f->uc);
    f->uc.uc_stack.ss_sp = malloc(size);
    f->uc.uc_stack.ss_size = size;
    f->uc.uc_link = 0;
    makecontext(&f->uc, (void (*)(void))fiber_entry, 2, (unsigned)(v >> 16 >> 16), (unsigned)v);
    return f;
}
void plat_fiber_delete(plat_fiber f)
{
    HostFiber *h = (HostFiber *)f;
    if (!h || h == s_cur_fiber || h == &s_main_fiber) return;
    if (getenv("CCS_TRACE_FIBER")) fprintf(stderr, "   fiber delete\n");
    free(h->uc.uc_stack.ss_sp);
    free(h);
}
void plat_fiber_switch(plat_fiber to)
{
    HostFiber *from = (HostFiber *)plat_fiber_self();
    s_cur_fiber = (HostFiber *)to;
    swapcontext(&from->uc, &((HostFiber *)to)->uc);
}

/* Save storage: files in CCS_SAVE_DIR (default ./save). */
static void save_path(char *out, size_t n, const char *name)
{
    const char *dir = getenv("CCS_SAVE_DIR") ? getenv("CCS_SAVE_DIR") : "save";
    snprintf(out, n, "%s/%s", dir, name);
}
int plat_save_on_mu(void) { return getenv("CCS_SAVE_MU") != 0; }
int plat_language_english(void) { return getenv("CCS_LANG") && strcmp(getenv("CCS_LANG"), "ja") != 0; }
long plat_save_load(const char *name, void *buf, long size)
{
    char p[512]; FILE *f; long n;
    save_path(p, sizeof p, name);
    if (!(f = fopen(p, "rb"))) return -1;
    n = (long)fread(buf, 1, (size_t)size, f);
    fclose(f);
    return n;
}
void plat_save_store(const char *name, const void *buf, long size)
{
    char p[512]; FILE *f;
    const char *dir = getenv("CCS_SAVE_DIR") ? getenv("CCS_SAVE_DIR") : "save";
    mkdir(dir, 0755);
    save_path(p, sizeof p, name);
    if ((f = fopen(p, "wb")) != 0) { fwrite(buf, 1, (size_t)size, f); fclose(f); }
    if (getenv("CCS_TRACE_SAVE")) fprintf(stderr, "   save %s (%ld bytes)\n", p, size);
}

/* Audio: the vblank thread pulls 44,100 / 60 frames of mix per tick (the Xbox pulls
 * from its DirectSound thread). CCS_WAV=<file> writes the mix out as a WAV. */
static pthread_mutex_t s_audio_mx = PTHREAD_MUTEX_INITIALIZER;
void plat_audio_lock(void)   { pthread_mutex_lock(&s_audio_mx); }
void plat_audio_unlock(void) { pthread_mutex_unlock(&s_audio_mx); }
static FILE *s_wav;
static unsigned long s_wav_frames, s_peak;
static void wav_header(FILE *f, unsigned long frames)
{
    unsigned long data = frames * 4;
    unsigned char h[44] = { 'R','I','F','F', 0,0,0,0, 'W','A','V','E', 'f','m','t',' ', 16,0,0,0, 1,0, 2,0,
                            0x44,0xAC,0,0, 0x10,0xB1,2,0, 4,0, 16,0, 'd','a','t','a', 0,0,0,0 };
    unsigned long riff = data + 36; int i;
    for (i = 0; i < 4; i++) { h[4 + i] = (unsigned char)(riff >> 8 * i); h[40 + i] = (unsigned char)(data >> 8 * i); }
    fseek(f, 0, SEEK_SET); fwrite(h, 1, 44, f); fseek(f, 0, SEEK_END); fflush(f);
}
static void audio_tick(void)
{
    static short buf[2 * 735];
    int frames = 735, i;
    snd_mix(buf, frames);
    for (i = 0; i < 2 * frames; i++) { unsigned long a = (unsigned long)(buf[i] < 0 ? -buf[i] : buf[i]); if (a > s_peak) s_peak = a; }
    if (s_wav) { fwrite(buf, 4, (size_t)frames, s_wav); s_wav_frames += (unsigned long)frames; if (!(s_wav_frames % (735 * 60))) wav_header(s_wav, s_wav_frames); }
}

/* A 60 Hz thread stands in for the display's vertical blank (as the Xbox's vblank
 * callback does); waiting for a vblank means waiting for the next tick. */
static void *vblank_thread(void *arg)
{
    struct timespec ts = { 0, 16666667L };
    ts.tv_nsec /= (long)s_speed;
    (void)arg;
    for (;;) { nanosleep(&ts, 0); s_ticks++; sh4_vblank_tick(); audio_tick(); }
    return 0;
}
void plat_idle(void) { struct timespec ts = { 0, 100000L }; nanosleep(&ts, 0); }
void plat_wait_vblank(void)
{
    unsigned long t = s_ticks;
    struct timespec ts = { 0, 1000000L };
    while (s_ticks == t) nanosleep(&ts, 0);
    s_vblanks++;
}
unsigned long plat_rtc_seconds(void) { return (unsigned long)time(NULL) + 631152000ul; }   /* 1970 -> 1950 */

/* disc files: <data root>/<path with '/'> (root = extracted disc, argv[2]) */
static const char *s_root = ".";
static FILE *s_files[64];
static unsigned long s_opens;
static void host_path(const char *path, char *out, size_t max)
{
    size_t i, n;
    snprintf(out, max, "%s/%s", s_root, path);
    for (i = strlen(s_root), n = strlen(out); i < n; i++) if (out[i] == '\\') out[i] = '/';
}
/* Xbox replacement files (CCS_XBOX_DIR = Media/data/xbox; its en/ first for English). */
static FILE *open_override(const char *path)
{
    int pass;
    FILE *f = 0;
    if (!getenv("CCS_XBOX_DIR")) return 0;
    for (pass = plat_language_english() ? 0 : 1; pass < 2 && !f; pass++) {
        char x[1024]; size_t i;
        snprintf(x, sizeof x, "%s%s/%s", getenv("CCS_XBOX_DIR"), pass == 0 ? "/en" : "", path);
        for (i = strlen(getenv("CCS_XBOX_DIR")); x[i]; i++) if (x[i] == '\\') x[i] = '/';
        f = fopen(x, "rb");
        if (f && getenv("CCS_TRACE_FILES")) fprintf(stderr, "   open %s -> Xbox replacement%s\n", path, pass == 0 ? " (en)" : "");
    }
    return f;
}
int plat_file_open_override(const char *path)
{
    int h;
    for (h = 0; h < 64 && s_files[h]; h++) {}
    if (h == 64) return -1;
    s_files[h] = open_override(path);
    return s_files[h] ? h : -1;
}
int plat_file_open(const char *path)
{
    char full[1024]; int h;
    host_path(path, full, sizeof full);
    for (h = 0; h < 64 && s_files[h]; h++) {}
    if (h == 64) return -1;
    s_files[h] = open_override(path);
    if (!s_files[h]) s_files[h] = fopen(full, "rb");
    if (getenv("CCS_TRACE_FILES")) fprintf(stderr, "   open %s -> %s\n", path, s_files[h] ? "ok" : "MISSING");
    if (!s_files[h]) return -1;
    s_opens++;
    return h;
}
long plat_file_size(int h) { long cur = ftell(s_files[h]), n; fseek(s_files[h], 0, SEEK_END); n = ftell(s_files[h]); fseek(s_files[h], cur, SEEK_SET); return n; }
long plat_file_read(int h, long off, void *dst, long n) { fseek(s_files[h], off, SEEK_SET); return (long)fread(dst, 1, (size_t)n, s_files[h]); }
void plat_file_close(int h) { if (h >= 0 && h < 64 && s_files[h]) { fclose(s_files[h]); s_files[h] = NULL; } }
int plat_dir_exists(const char *path)
{
    char full[1024]; struct stat st;
    host_path(path, full, sizeof full);
    return stat(full, &st) == 0 && S_ISDIR(st.st_mode);
}
static void on_fault(const char *what, uint32_t a, uint32_t b)
{
    int i;
    fprintf(stderr, "\n== stopped: %s %08X %08X\n", what, (unsigned)a, (unsigned)b);
    fprintf(stderr, "   renders %lu\n", s_renders);
    { void thread_debug_print(void); thread_debug_print(); }
#if defined(SH4_CALLSTACK)
    { void prof_report(void); prof_report(); }
#endif
    fprintf(stderr, "   PR (last return address) = %08X, vblanks so far %lu, files opened %lu\n", (unsigned)g_ctx.pr, s_vblanks, s_opens);
    if (s_watch_addr) fprintf(stderr, "   [%08X] = %08X\n", (unsigned)s_watch_addr, (unsigned)RD32(s_watch_addr));
    if (getenv("CCS_DUMP")) {               /* CCS_DUMP=addr,bytes: show guest memory at the stop */
        uint32_t a = (uint32_t)strtoul(getenv("CCS_DUMP"), 0, 16), n = 64, i;
        const char *comma = strchr(getenv("CCS_DUMP"), ',');
        if (comma) n = (uint32_t)strtoul(comma + 1, 0, 16);
        for (i = 0; i < n; i += 4) fprintf(stderr, "%s%08X", i % 32 ? " " : (i ? "\n   " : "   "), (unsigned)RD32(a + i));
        fprintf(stderr, "\n");
    }
    {
        const TaFrame *f = ta_frame();
        fprintf(stderr, "   TA: blocks %u, lists ended %u, strips %u, verts %u | ISTNRM %08X IML6NRM %08X IML4NRM %08X IML2NRM %08X\n",
                (unsigned)f->blocks, (unsigned)f->lists_ended, (unsigned)f->nstrips, (unsigned)f->nverts,
                (unsigned)RD32(0xA05F6900u), (unsigned)RD32(0xA05F6930u), (unsigned)RD32(0xA05F6920u), (unsigned)RD32(0xA05F6910u));
    }
#if defined(SH4_CALLSTACK)
    fprintf(stderr, "   call stack (outermost first):\n");
    for (i = 0; i < g_callstack_depth && i < SH4_CALLSTACK_MAX; i++)
        fprintf(stderr, "     CS %08X\n", (unsigned)g_callstack[i]);
#endif
    for (i = 0; i < 16; i += 4)
        fprintf(stderr, "   r%-2d %08X  r%-2d %08X  r%-2d %08X  r%-2d %08X\n",
                i, (unsigned)g_ctx.r[i], i + 1, (unsigned)g_ctx.r[i + 1],
                i + 2, (unsigned)g_ctx.r[i + 2], i + 3, (unsigned)g_ctx.r[i + 3]);
}

#if defined(SH4_CALLSTACK)
void sh4_set_trace_hook(void (*hook)(uint32_t, int));
static uint32_t s_watch_fn;               /* CCS_WATCH_FN: print args when this is entered */
/* CCS_WATCH_RET=<addr>: print r0 each time that function returns. */
static void on_ret(Sh4Ctx *c)
{
    static int n;
    if (n++ < 40) fprintf(stderr, "   %08X returns %08X (pr %08X)\n", (unsigned)g_trace_ret, (unsigned)c->r[0], (unsigned)c->pr);
}

/* CCS_PROFILE: count function entries, report the most frequent at the stop. */
#define PROF_SIZE 65536
static uint32_t s_prof_addr[PROF_SIZE], s_prof_n[PROF_SIZE];
static int s_profile;
static void prof_hit(uint32_t a)
{
    uint32_t h = (a >> 1) & (PROF_SIZE - 1);
    while (s_prof_addr[h] && s_prof_addr[h] != a) h = (h + 1) & (PROF_SIZE - 1);
    s_prof_addr[h] = a; s_prof_n[h]++;
}
void prof_report(void)
{
    int i, k;
    if (!s_profile) return;
    fprintf(stderr, "   profile (function entries):\n");
    uint32_t lo = getenv("CCS_PROFILE_FROM") ? (uint32_t)strtoul(getenv("CCS_PROFILE_FROM"), 0, 16) : 0;
    for (k = 0; k < 40; k++) {
        int best = -1;
        for (i = 0; i < PROF_SIZE; i++) if (s_prof_n[i] && s_prof_addr[i] >= lo && (best < 0 || s_prof_n[i] > s_prof_n[best])) best = i;
        if (best < 0) break;
        fprintf(stderr, "   %10u  %08X\n", (unsigned)s_prof_n[best], (unsigned)s_prof_addr[best]);
        s_prof_n[best] = 0;
    }
}
static void on_trace(uint32_t addr, int depth)
{
    if (s_profile) { prof_hit(addr); return; }
    if (s_watch_addr) {
        uint32_t v = RD32(s_watch_addr);
        if (v != s_watch_last) {
            fprintf(stderr, "   [%08X] %08X -> %08X before entering %08X (pr %08X, depth %d)\n", (unsigned)s_watch_addr,
                    (unsigned)s_watch_last, (unsigned)v, (unsigned)addr, (unsigned)g_ctx.pr, depth);
            s_watch_last = v;
        }
        if (!s_watch_fn) return;
    }
    if (s_watch_fn) {
        if (addr == s_watch_fn)
            fprintf(stderr, "   %08X(r4=%08X r5=%08X r6=%08X r7=%08X) pr=%08X depth %d\n", (unsigned)addr,
                    (unsigned)g_ctx.r[4], (unsigned)g_ctx.r[5], (unsigned)g_ctx.r[6], (unsigned)g_ctx.r[7], (unsigned)g_ctx.pr, depth);
        return;
    }
    fprintf(stderr, "%*sCS %08X\n", depth * 2, "", (unsigned)addr);
}
#endif

/* Watchdog: a wait on a hardware status bit that never changes shows up as a hang,
 * not a fault. After a few seconds without returning, print where we are. */
#include "../sdk/render.h"
void soft_init(void);
void soft_draw(const RFrame *f);
int  soft_save_ppm(const char *path);

/* STARTRENDER: one frame's lists are complete. Report the first frames, then reset.
 * CCS_SNAP=<n>[,<n>...] draws those frames with the software rasteriser and saves
 * them as snap_<n>.ppm in the current directory; CCS_SNAP_EVERY=<k> every k-th. */
static void on_render(void)
{
    const TaFrame *f = ta_frame();
    s_renders++;
    if (s_renders <= 5 || s_renders % 60 == 0)
        fprintf(stderr, "   frame %lu: blocks %u, lists ended %u, strips %u (op %u, opmod %u, tr %u, trmod %u, pt %u), verts %u, unsupported %u\n",
                s_renders, (unsigned)f->blocks, (unsigned)f->lists_ended, (unsigned)f->nstrips,
                (unsigned)f->strips_per_list[0], (unsigned)f->strips_per_list[1], (unsigned)f->strips_per_list[2],
                (unsigned)f->strips_per_list[3], (unsigned)f->strips_per_list[4], (unsigned)f->nverts, (unsigned)f->unsupported);
    {
        const char *snap = getenv("CCS_SNAP"), *every = getenv("CCS_SNAP_EVERY");
        int want = 0;
        if (snap) {
            const char *p = snap;
            while (*p) { if ((unsigned long)strtoul(p, 0, 10) == s_renders) want = 1; p = strchr(p, ','); if (!p) break; p++; }
        }
        if (every && atoi(every) > 0 && s_renders % (unsigned long)atoi(every) == 0) want = 1;
        {   /* render to texture: draw and copy into VRAM (as main.cpp's RenderToTexture) */
            int rw, rh;
            if (render_rtt(&rw, &rh)) {
                const uint32_t *soft_fb(void);
                soft_draw(render_build(f));
                render_rtt_store(soft_fb(), 640, rw, rh);
                if (getenv("CCS_TRACE_RTT")) fprintf(stderr, "   rtt %08X %dx%d ctrl %08X stride %u\n", (unsigned)g_pvrregs[0x60 / 4], rw, rh, (unsigned)g_pvrregs[0x48 / 4], (unsigned)(g_pvrregs[0x4C / 4] & 0x1FF) * 8);
                ta_frame_reset();
                return;
            }
        }
        if (!want && getenv("CCS_BUILD_EVERY")) {          /* the Xbox's per-frame work, no drawing */
            /* CCS_FRAME_TIMES: processor time of each frame, game and renderer */
            static double last;
            struct timespec z;
            double a, b;
            clock_gettime(CLOCK_THREAD_CPUTIME_ID, &z); a = z.tv_sec * 1e3 + z.tv_nsec / 1e6;
            render_build(f);
            clock_gettime(CLOCK_THREAD_CPUTIME_ID, &z); b = z.tv_sec * 1e3 + z.tv_nsec / 1e6;
            if (getenv("CCS_FRAME_TIMES"))
                fprintf(stderr, "FR %lu t %.1f game %.2f build %.2f tex %u verts %d\n", s_renders, s_ticks / 60.0, a - last, b - a, render_stats()->textures_decoded, f->nverts);
            last = b;
        }
        if (want) {
            char name[64];
            const RFrame *rf;
            const RStats *st = render_stats();
            static uint32_t raw[640 * 480];
            int cmp = getenv("CCS_CLIP_COMPARE") ? 1 : getenv("CCS_MERGE_COMPARE") ? 2 : 0;    /* the same frame without render.c's clipping, or its grouping: is the picture the same? */
            if (cmp) {
                extern int g_render_noclip, g_render_nomerge; const uint32_t *soft_fb(void);
                static TaFrame keep;
                keep = *f; if (cmp == 1) g_render_noclip = 1; else g_render_nomerge = 1;
                soft_draw(render_build(f)); g_render_noclip = g_render_nomerge = 0;
                memcpy(raw, soft_fb(), sizeof raw); *(TaFrame *)f = keep;
            }
            rf = render_build(f);
            soft_draw(rf);
            if (cmp) {
                const uint32_t *soft_fb(void); const uint32_t *fb = soft_fb(); int i, c, n1 = 0, n16 = 0, mx = 0;
                for (i = 0; i < 640 * 480; i++) { int d = 0; for (c = 0; c < 24; c += 8) { int e = abs((int)((raw[i] >> c) & 255) - (int)((fb[i] >> c) & 255)); if (e > d) d = e; } n1 += d > 0; n16 += d > 16; if (d > mx) mx = d; }
                fprintf(stderr, "   CLIPCMP frame %lu clipped %u groups %u: %d pixels differ, %d by more than 16, max %d\n", s_renders, st->clipped, st->groups, n1, n16, mx);
            }
            sprintf(name, "snap_%05lu.ppm", s_renders);
            soft_save_ppm(name);
            {   /* draw calls the Xbox back-end makes (main.cpp SameState batching) */
                int i, b = rf->ns ? 1 : 0;
                for (i = 1; i < rf->ns; i++) {
                    const RStrip *a = &rf->s[i - 1], *c = &rf->s[i];
                    if (!(a->tex == c->tex && a->list == c->list && a->blend_src == c->blend_src && a->blend_dst == c->blend_dst &&
                          a->zfunc == c->zfunc && a->zwrite == c->zwrite && a->shading == c->shading && a->use_alpha == c->use_alpha &&
                          a->ignore_tex_alpha == c->ignore_tex_alpha && a->offset == c->offset && a->filter == c->filter &&
                          a->clamp_u == c->clamp_u && a->clamp_v == c->clamp_v && a->flip_u == c->flip_u && a->flip_v == c->flip_v &&
                          a->alpha_test == c->alpha_test && a->fog == c->fog && (!a->fog || a->fog_color == c->fog_color))) b++;
                }
                fprintf(stderr, "   batches %d\n", b);
            }
            fprintf(stderr, "   snap %s: %u strips, %u verts, %u textured, %u textures decoded, cache %u (%lu KB) evict %u fail %u\n", name,
                    st->strips, st->verts, st->textures_used, st->textures_decoded, st->cache_entries,
                    st->cache_bytes >> 10, st->evictions, st->create_failures);
        }
    }
    ta_frame_reset();
}

static void on_alarm(int sig)
{
    (void)sig;
    if (s_wav) { wav_header(s_wav, s_wav_frames); fprintf(stderr, "   audio: %lu frames written, peak %lu\n", s_wav_frames, s_peak); }
    if (getenv("CCS_GPROF")) exit(0);      /* gprof: exit() writes gmon.out */
    on_fault("watchdog: no progress (probably waiting on hardware)", 0, 0);
    _exit(3);
}

int main(int argc, char **argv)
{
    FILE *f; long n; void *buf;
    if (argc < 2) { fprintf(stderr, "usage: %s 1ST_READ.BIN [disc_root]\n", argv[0]); return 1; }
    if (argc > 2) s_root = argv[2];
    f = fopen(argv[1], "rb");
    if (!f) { perror(argv[1]); return 1; }
    fseek(f, 0, SEEK_END); n = ftell(f); fseek(f, 0, SEEK_SET);
    buf = malloc((size_t)n);
    if (fread(buf, 1, (size_t)n, f) != (size_t)n) { perror("read"); return 1; }
    fclose(f);
    if (sh4_init(buf, (uint32_t)n, 0x8C010000u) != 0) { fprintf(stderr, "no memory\n"); return 1; }
    if (getenv("CCS_TEST_TR")) {          /* comma-separated Shift-JIS hex lines -> their English */
        extern void xbox_text_selftest(const char *items);
        xbox_text_selftest(getenv("CCS_TEST_TR"));
        return 0;
    }
    sh4_set_fault_hook(on_fault);
    sdk_init();
    if (getenv("CCS_TEX_BUDGET")) render_set_tex_budget(strtoul(getenv("CCS_TEX_BUDGET"), 0, 0) << 10);
    snd_mixer_attach();
    if (getenv("CCS_WAV") && (s_wav = fopen(getenv("CCS_WAV"), "wb")) != 0) wav_header(s_wav, 0);
    { pthread_t th; pthread_create(&th, 0, vblank_thread, 0); }
#if defined(SH4_CALLSTACK)
    if (getenv("CCS_WATCH_RET")) { void sh4_set_ret_hook(void (*)(Sh4Ctx *)); g_trace_ret = (uint32_t)strtoul(getenv("CCS_WATCH_RET"), 0, 16); sh4_set_ret_hook(on_ret); }
    if (getenv("CCS_PROFILE")) { s_profile = 1; g_trace_depth = SH4_CALLSTACK_MAX; sh4_set_trace_hook(on_trace); }
    if (getenv("CCS_WATCH_ADDR")) { s_watch_addr = (uint32_t)strtoul(getenv("CCS_WATCH_ADDR"), 0, 16); g_trace_depth = SH4_CALLSTACK_MAX; sh4_set_trace_hook(on_trace); }
    if (getenv("CCS_WATCH_FN")) { s_watch_fn = (uint32_t)strtoul(getenv("CCS_WATCH_FN"), 0, 16); g_trace_depth = SH4_CALLSTACK_MAX; sh4_set_trace_hook(on_trace); }
    if (getenv("CCS_TRACE_DEPTH")) { g_trace_depth = atoi(getenv("CCS_TRACE_DEPTH")); sh4_set_trace_hook(on_trace); }
#endif
    sh4_set_render_hook(on_render);
    soft_init();
    if (getenv("CCS_SPEED") && atoi(getenv("CCS_SPEED")) > 0) s_speed = (unsigned)atoi(getenv("CCS_SPEED"));
    sh4_set_clock(host_clock_us);
    { extern int g_trace_threads; g_trace_threads = getenv("CCS_TRACE_THREADS") != 0; }
    signal(SIGALRM, on_alarm);
    alarm(getenv("CCS_SECONDS") ? (unsigned)atoi(getenv("CCS_SECONDS")) : 10);
    fprintf(stderr, "loaded %ld bytes, starting at 8C010000\n", n);
    f_8C010000(&g_ctx);
    fprintf(stderr, "entry point returned\n");
    (void)s_reads; (void)s_writes;
    return 0;
}
