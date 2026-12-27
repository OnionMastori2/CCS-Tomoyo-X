/* playlog.c - Sega's play log (flash manager "fmMng Ver 1.04"), natively.
 *
 * At boot the game starts the play log, which keeps a record per game (keyed by
 * the product number in IP.BIN) in flash partition 3 and was meant to be sent to
 * Sega through Dream Passport. Initialisation only succeeds once that record
 * exists, and the game retries it in a loop that never yields; on a console with an
 * empty partition nothing creates the record. The play log has no use on the Xbox
 * (no Sega network), so reading always succeeds with an empty record; start-up
 * succeeds once the record exists (see n_pl_init for the first play).
 * Library state: 8C0F2C38 ready flag (byte), 8C11163C-8C111648 init arguments,
 * 8C111638 last error, 8C111654 the cached 240-byte record.
 */
#include <string.h>
#include "sh4rt.h"
#include "platform.h"

#define PL_READY   0x8C0F2C38u
#define PL_ARGS    0x8C11163Cu
#define PL_ERROR   0x8C111638u
#define PL_RECORD  0x8C111654u
#define PL_RECSIZE 0xF0u
#define GAME_RECORD 0x8C221D20u      /* the game's copy of its record (read by 8C09E808) */

/* First play on this console: the game (8C09E734) retries plInit and, after 100
 * failures, sets its first-play flag (8C221D20+124), which shows the health warning
 * ("ちゅうい", 8C0BB5C4) on boot - what happens on a console whose flash has no record
 * for the game yet. Do the same: while there is no record, fail the first 101 calls
 * (error 3, record not found), then the record exists. The flash isn't kept between
 * The record is kept in the platform's save storage (PLAYLOG.BIN, next to the VMU
 * image), stored with the flag already cleared - as the game leaves it once the
 * warning has been shown - so later boots skip the warning, as on a console. */
static int s_pl_record;                 /* a record exists for this game */
static int s_pl_loaded;
static void pl_load(void)
{
    uint8_t rec[PL_RECSIZE];
    uint32_t i;
    if (s_pl_loaded) return;
    s_pl_loaded = 1;
    if (plat_save_load("PLAYLOG.BIN", rec, PL_RECSIZE) != (long)PL_RECSIZE) return;
    for (i = 0; i < PL_RECSIZE; i++) WR8(PL_RECORD + i, rec[i]);
    s_pl_record = 1;
}
static void pl_store(void)
{
    uint8_t rec[PL_RECSIZE];
    uint32_t i;
    for (i = 0; i < PL_RECSIZE; i++) rec[i] = (uint8_t)RD8(PL_RECORD + i);
    rec[124] = rec[125] = 0;            /* first-play flag: warning shown */
    plat_save_store("PLAYLOG.BIN", rec, PL_RECSIZE);
}
static int s_pl_fails;
void playlog_set_record(int exists) { s_pl_record = exists; }

/* 8C0428A8 plInit(work, work2, a, b) -> 1, or 0 while the record doesn't exist yet */
void n_pl_init(Sh4Ctx *c)
{
    WR32(PL_ARGS, R(4)); WR32(PL_ARGS + 4, R(5)); WR32(PL_ARGS + 8, R(6)); WR32(PL_ARGS + 12, R(7));
    pl_load();
    if (!s_pl_record) {
        uint32_t i;
        if (++s_pl_fails <= 101) { WR8(PL_READY, 0); WR32(PL_ERROR, 3); R(0) = 0; return; }
        /* the new record starts as the game's record buffer (8C221D20), which now
         * holds the first-play flag at +124 (= show the warning; the game clears it
         * once shown) */
        for (i = 0; i < PL_RECSIZE; i += 4) WR32(PL_RECORD + i, RD32(GAME_RECORD + i));
        s_pl_record = 1;
        pl_store();
    }
    WR8(PL_READY, 1);
    WR32(PL_ERROR, 0);
    R(0) = 1;
}

/* 8C043958 plRead(name or 0, buffer) -> 1, the cached record copied to buffer */
void n_pl_read(Sh4Ctx *c)
{
    uint32_t i;
    if (R(5)) for (i = 0; i < PL_RECSIZE; i += 4) WR32(R(5) + i, RD32(PL_RECORD + i));
    WR32(PL_ERROR, 0);
    R(0) = 1;
}
