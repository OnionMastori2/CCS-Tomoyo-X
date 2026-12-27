/* xbox_menu.c - menu changes for the Xbox (README §7.1).
 *
 * Tomoyo's room (ともよのこべや) loses "ミニゲームのセーブ": it copies a mini-game to
 * the VMU to play on the VMU itself, which has no Xbox counterpart. The menu is a
 * descriptor (8C10623C) with parallel arrays, one entry per item: labels 8C106188,
 * action codes 8C1061D0 (-1 = greyed out), hints 8C1061AC, two voice/sound id lists
 * 8C1061F4 / 8C106218, and the item count (8C106254 = 8). Its set-up function
 * 8C0B5DE0 (hooked, symbols/hooks.tsv) rewrites some entries by index each time the
 * menu opens (おんがく's and ひみつ's action codes, ひみつ's label), so the hook puts the
 * original arrays back, lets it run, then removes the item from every array.
 * The chosen item's action code still comes from the action array, so the other
 * items keep doing what they did.
 */
#include <string.h>
#include "sh4rt.h"
#include "platform.h"

#define KB_COUNT  0x8C106254u
#define KB_ITEMS  8
#define KB_HIDE   4                  /* ミニゲームのセーブ */
static const uint32_t s_kb_arrays[5] = { 0x8C106188u, 0x8C1061D0u, 0x8C1061ACu, 0x8C1061F4u, 0x8C106218u };
static uint32_t s_kb_orig[5][KB_ITEMS + 1];
static int s_kb_saved;

void h_kobeya_menu(Sh4Ctx *c, Sh4Fn original)
{
    int a, i;
    if (!s_kb_saved) {
        for (a = 0; a < 5; a++) for (i = 0; i <= KB_ITEMS; i++) s_kb_orig[a][i] = RD32(s_kb_arrays[a] + 4u * (uint32_t)i);
        s_kb_saved = 1;
    }
    for (a = 0; a < 5; a++) for (i = 0; i <= KB_ITEMS; i++) WR32(s_kb_arrays[a] + 4u * (uint32_t)i, s_kb_orig[a][i]);
    WR32(KB_COUNT, KB_ITEMS);
    original(c);
    for (a = 0; a < 5; a++) {
        for (i = KB_HIDE; i < KB_ITEMS; i++)
            WR32(s_kb_arrays[a] + 4u * (uint32_t)i, RD32(s_kb_arrays[a] + 4u * (uint32_t)(i + 1)));
    }
    WR32(KB_COUNT, KB_ITEMS - 1);
}

/* Memory card select screen (ホームシアター and the other save/load pickers; drawn by
 * 8C092734, hooked): the Dreamcast layout is 4 controller ports x 2 VMU sockets. The
 * Xbox saves to one device (the hard disk, or a memory unit picked at boot) and the
 * VMU emulation only has slot A1, so only port 0 / socket 0 is drawn, centred: the
 * "pad" texture (COMMON.PVM, replaced by Media/data/xbox/COMMON/PAD.PVR) is the Xbox
 * console, its label reads the save device, and the socket numbers go.
 * Inside the draw, the port index is in r14 and the socket index in r13 (callee-saved
 * loop counters); each sprite or label is told apart by its return address. */
#define VS_SPRITE   0x8C0F5A30u      /* sprite descriptor: +0 x, +4 y (floats) */
#define VS_CURSOR   0x8C220BD4u      /* selected slot, port*2 + socket */
#define VS_PAD_RET    0x8C0929EAu    /* sprite draw: the controller (console) */
#define VS_SLOT_RET   0x8C092B46u    /* sprite draw: a VMU socket */
#define VS_PLABEL_RET 0x8C092856u    /* text draw: port label */
#define VS_SLABEL_RET 0x8C092A5Eu    /* text draw: socket number */
#define VS_SHIFT    216.0f           /* port 0's pad centre 104 -> 320, the panel's centre */
#define VS_SLOT_SHIFT (VS_SHIFT + 32.0f)   /* socket 0 (centre 72) under the pad */
static int s_vmsel;

void h_vmsel_draw(Sh4Ctx *c, Sh4Fn original)
{
    if (RD32(VS_CURSOR) != 0) WR32(VS_CURSOR, 0);       /* only one slot exists */
    s_vmsel = 1;
    original(c);
    s_vmsel = 0;
}

int g_sprite_suppress, g_sprite_count;  /* xbox_text_apply.c: counts the typewriter's glyphs */

void h_sprite_draw(Sh4Ctx *c, Sh4Fn original)
{
    uint32_t x;
    float f;
    if (g_sprite_suppress) { g_sprite_count++; return; }
    if (!s_vmsel || (c->pr != VS_PAD_RET && c->pr != VS_SLOT_RET)) { original(c); return; }
    if (R(14) != 0 || (c->pr == VS_SLOT_RET && R(13) != 0)) return;
    x = RD32(VS_SPRITE);
    memcpy(&f, &x, 4);
    f += c->pr == VS_PAD_RET ? VS_SHIFT : VS_SLOT_SHIFT;
    { uint32_t y; memcpy(&y, &f, 4); WR32(VS_SPRITE, y); }
    original(c);
    WR32(VS_SPRITE, x);
}

/* Called by the text hooks: 1 = don't draw this label; may move it. */
int xbox_vmsel_text(Sh4Ctx *c)
{
    if (!s_vmsel) return 0;
    if (c->pr == VS_SLABEL_RET) return 1;
    if (c->pr == VS_PLABEL_RET) {
        extern float g_text_center;
        if (R(14) != 0) return 1;
        FR(4) += VS_SHIFT;
        if (plat_language_english()) g_text_center = 104.0f + VS_SHIFT;   /* centred over the console */
        else FR(4) -= 24.0f;             /* ハードディスク / メモリユニット: 7 cells where ポートＡ had 4 */
    }
    return 0;
}

/* 8C08C1B4 draws the screen's highlight boxes (x in fr4): the selected port's box and
 * the selected socket's box follow the moved icons. */
#define VS_PBOX_RET 0x8C0927A2u
#define VS_SBOX_RET 0x8C0927EAu
void h_box_draw(Sh4Ctx *c, Sh4Fn original)
{
    if (s_vmsel && c->pr == VS_PBOX_RET) FR(4) += VS_SHIFT;
    else if (s_vmsel && c->pr == VS_SBOX_RET) FR(4) += VS_SLOT_SHIFT;
    original(c);
}

