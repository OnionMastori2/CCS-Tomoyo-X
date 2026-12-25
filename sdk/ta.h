/* ta.h - decoded PowerVR TA display lists (README §5.5).
 * The TA parser collects what Ninja2/KAMUI2 send to the TA FIFO into per-frame
 * lists of triangle strips; the renderer draws them with D3D. */
#ifndef TA_H
#define TA_H
#include <stdint.h>

enum { TA_OPAQUE = 0, TA_OPAQUE_MOD = 1, TA_TRANS = 2, TA_TRANS_MOD = 3, TA_PUNCH = 4, TA_LISTS = 5 };

typedef struct {
    float x, y, z;          /* screen x, y; z = 1/w */
    float u, v;
    uint32_t base, offset;  /* ARGB8888 */
} TaVertex;

typedef struct {
    uint32_t pcw, isp, tsp, tcw;    /* global parameter words for this strip */
    int list;                       /* TA_OPAQUE ... */
    int first, count;               /* vertex range in TaFrame.verts */
    int sprite;                     /* quad from a sprite parameter (4 verts, strip order) */
} TaStrip;

#define TA_MAX_VERTS  32768   /* the busiest frames seen: ~4500 vertices, 900 strips; each buffer is sized to these (Xbox memory: README) */
#define TA_MAX_STRIPS 8192
#define TA_MAX_MODTRI 2048

typedef struct {
    TaVertex verts[TA_MAX_VERTS];
    TaStrip  strips[TA_MAX_STRIPS];
    float    modtri[TA_MAX_MODTRI][9];   /* modifier-volume triangles (x,y,z x3) */
    int      modlist[TA_MAX_MODTRI];     /* TA_OPAQUE_MOD or TA_TRANS_MOD */
    int nverts, nstrips, nmodtri;
    /* statistics */
    unsigned blocks, globals, vertices, strips_per_list[TA_LISTS], dropped, unsupported, lists_ended;
} TaFrame;

#ifdef __cplusplus
extern "C" {
#endif
void ta_input(const uint32_t *blk);     /* one 32-byte block from the TA FIFO */
void ta_frame_reset(void);              /* start collecting a new frame */
const TaFrame *ta_frame(void);
#ifdef __cplusplus
}
#endif
#endif
