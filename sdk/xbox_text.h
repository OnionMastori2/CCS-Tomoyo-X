/* xbox_text.h - Dreamcast hardware wording -> Xbox in the game's text (README §7.1). */
#ifndef XBOX_TEXT_H
#define XBOX_TEXT_H
typedef struct { const char *dreamcast, *hard_disk, *memory_unit; } XboxTerm;   /* Shift-JIS */
extern const XboxTerm g_xbox_terms[];                 /* sdk/xbox_text.c (generated) */
/* Applied at draw time by the hook on the game's text function (sdk/xbox_text_apply.c). */
#endif
