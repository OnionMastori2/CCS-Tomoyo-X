/* test_divide.c - run the game's own recompiled division routines against C.
 *
 * The SH compiler's runtime divides with chains of div0s/div0u, div1, rotcl,
 * subc and addc, so these routines exercise the trickiest instruction
 * semantics (README §8, §10 R4). Convention: dividend r1, divisor r0,
 * result in r0.
 */
#include <stdio.h>
#include <stdlib.h>
#include <limits.h>
#include "../runtime/sh4rt.h"

int sh4_init(const void *image, uint32_t size, uint32_t load_addr);
void SH4_CALL f_8C0858C8(Sh4Ctx *c);
void SH4_CALL f_8C08597C(Sh4Ctx *c);
void SH4_CALL f_8C085A74(Sh4Ctx *c);
void SH4_CALL f_8C085B3C(Sh4Ctx *c);

typedef uint32_t (*Ref)(uint32_t a, uint32_t b);
static uint32_t sdiv(uint32_t a, uint32_t b) { if ((int32_t)a == INT_MIN && (int32_t)b == -1) return a; return (uint32_t)((int32_t)a / (int32_t)b); }
static uint32_t udiv(uint32_t a, uint32_t b) { return a / b; }
static uint32_t smod(uint32_t a, uint32_t b) { if ((int32_t)b == -1) return 0; return (uint32_t)((int32_t)a % (int32_t)b); }
static uint32_t umod(uint32_t a, uint32_t b) { return a % b; }

static uint32_t rnd(void)
{
    static uint32_t x = 2463534242u;
    x ^= x << 13; x ^= x >> 17; x ^= x << 5;
    switch (x & 7) {                               /* mix magnitudes and signs */
    case 0: return x >> 20;
    case 1: return (uint32_t)-(int32_t)(x >> 20);
    case 2: return x >> 8;
    default: return x;
    }
}

static int run(const char *name, Sh4Fn fn, const char *which[], Ref refs[], int nrefs)
{
    static const uint32_t edge[] = { 0, 1, 2, 3, 7, 10, 255, 0x7FFFFFFFu, 0x80000000u, 0xFFFFFFFFu, 0xFFFFFFFEu, 12345678u, 0x80000001u };
    unsigned long n = 0;
    int r, best = -1;
    unsigned long bad[4] = {0, 0, 0, 0};
    for (r = 0; r < 200000 + 169; r++) {
        uint32_t a, b, got; int k;
        if (r < 169) { a = edge[r / 13]; b = edge[r % 13]; }
        else { a = rnd(); b = rnd(); }
        if (b == 0) continue;
        g_ctx.r[15] = 0x8C00F000u;
        g_ctx.r[1] = a; g_ctx.r[0] = b;
        fn(&g_ctx);
        got = g_ctx.r[0];
        for (k = 0; k < nrefs; k++) if (got != refs[k](a, b)) {
            if (bad[k]++ < 1 && nrefs == 1)
                printf("  %s: %08X / %08X -> %08X, expected %08X\n", name, (unsigned)a, (unsigned)b, (unsigned)got, (unsigned)refs[k](a, b));
        }
        n++;
    }
    for (r = 0; r < nrefs; r++) if (bad[r] == 0) best = r;
    printf("%-10s %lu cases: ", name, n);
    for (r = 0; r < nrefs; r++) printf("%s %lu mismatches  ", which[r], bad[r]);
    printf("%s\n", best >= 0 ? "-> OK" : "-> FAIL");
    return best >= 0 ? 0 : 1;
}

int main(int argc, char **argv)
{
    static uint8_t dummy[4];
    FILE *f; long n; void *buf; int fails = 0;
    const char *names[] = { "sdiv", "udiv", "smod", "umod" };
    Ref refs[] = { sdiv, udiv, smod, umod };
    if (argc < 2) { fprintf(stderr, "usage: %s 1ST_READ.BIN\n", argv[0]); return 2; }
    f = fopen(argv[1], "rb"); if (!f) return 2;
    fseek(f, 0, SEEK_END); n = ftell(f); fseek(f, 0, SEEK_SET);
    buf = malloc((size_t)n); if (fread(buf, 1, (size_t)n, f) != (size_t)n) return 2; fclose(f);
    sh4_init(buf, (uint32_t)n, 0x8C010000u); (void)dummy;
    fails += run("8C0858C8", f_8C0858C8, names, refs, 4);
    fails += run("8C08597C", f_8C08597C, names, refs, 4);
    fails += run("8C085A74", f_8C085A74, names, refs, 4);
    fails += run("8C085B3C", f_8C085B3C, names, refs, 4);
    return fails;
}
