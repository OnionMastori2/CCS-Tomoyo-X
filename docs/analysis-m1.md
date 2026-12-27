# M1 analysis: first pass (2026-12-17)

README §5.1–§5.2, §9 M1. Produced by:

```
python tools/extract_disc.py <track03.bin> <extracted>
python tools/sh4/analyze.py <extracted>/1ST_READ.BIN <analysis>
python tools/sh4/hwmap.py <extracted>/1ST_READ.BIN <analysis>
python tools/sh4/name_functions.py <extracted>/1ST_READ.BIN <analysis> symbols/sdk_symbols.tsv --manual symbols/manual.tsv --regions symbols/regions.tsv
```

Both scripts run in about 5 seconds. The `<analysis>` output stays outside the repo
because it quotes the game's strings. `symbols/sdk_symbols.tsv` holds only
addresses and names, so it is committed.

## Results

```
image            8C010000-8C10AC5C (1027164 bytes)
functions        5133  (call 2810, entry 1, gap 422, leaf 1052, ptr 848)
  with problems  0
instructions     355856 (711712 bytes)
code span        8C010000-8C0E863C (886332 bytes); code+pools cover 94.6% of it
switch tables    66
unresolved       1057 indirect jumps/calls (see unresolved.tsv)
syscalls         23 BIOS vector calls in 22 functions: 8C0000B0x3, 8C0000B8x4, 8C0000BCx13, 8C0000E0x3
string refs      1134
gaps inside code 6170 runs, 47762 bytes, 0 sts.l pr prologues in them (likely missed functions)
```

| Seed source | Functions | Meaning |
|---|---:|---|
| entry | 1 | `0x8C010000` startup stub (sets a hardware register and the stack, then jumps to `0x8C010068`) |
| call | 2810 | reached by `bsr`, `jsr` through a literal, or a tail call |
| ptr | 848 | address stored in data (callback and handler tables) |
| gap | 422 | unreferenced, found by its `sts.l pr,@-r15` prologue |
| leaf | 1052 | unreferenced leaf function at the start of a gap |

"gap" and "leaf" functions are mostly library code that the game never calls
(whole objects get linked). They are recompiled anyway, because some may be
reached through computed pointers. A few "leaf" entries may be data that
happens to decode as code; that costs a little dead C, nothing more.

## What the analysis learned about the code

- **Switch statements** compile to tables of absolute 32-bit addresses:
  `shll2 rX ; mova table,r0 ; mov.l @(r0,rX),r0 ; jmp @r0`. 66 found
  (the s16-offset `braf` form occurs too, but rarely).
- **BIOS syscalls:** 23 calls through the vectors at `8C0000B0` (sysinfo),
  `8C0000B8` (flashrom), `8C0000BC` (GD-ROM/misc) and `8C0000E0`
  (system/menu). Each becomes a native function in the SDK layer.
- **Indirect calls:** about 1,050 `jsr`/`jmp` (see `unresolved.tsv`) go through registers that
  aren't constants (handler tables in structs, callbacks). The runtime
  `dispatch()` (§5.3) covers them with a table of all function entries.
  A miss at runtime means a function was not found here.
- **Code/data boundary:** code ends around `8C0E863C`; after that come
  strings, tables and initialised data.

## Library identification (§5.2)

    named functions   76  (self 59, callee 12, ties 2)
    library-tagged    371  (286 by range fill)
      CRI ADX           120  8C058832-8C05E23E  named 31
      CRI Sofdec         98  8C05E80C-8C070CFC  named 9
      Manatee sd         89  8C04BAE4-8C04F814  named 15
      CRI MW sound       59  8C04983A-8C054700  named 18
      KAMUI2              2  8C02B3CE-8C03419E  named 0
      CRI ADXENC          1  8C05928A-8C05928A  named 0
      CRI LSC             1  8C071B70-8C071B70  named 1
      Ninja               1  8C08A67C-8C08A67C  named 0

- The CRI libraries (ADX, Sofdec, MW sound) and the Manatee `sd*` layer name
  themselves through error strings, so they are well covered: about 75 names,
  and 371 functions with a library tag (286 of them by the address-range
  rule).
- Names ending in `__dupN` are helpers that share an error string with the
  public function. Review them and confirm or rename in `symbols/manual.tsv`.
- **Shinobi, Ninja2 and KAMUI2 carry almost no error strings.** They were
  located by the hardware they touch instead (`tools/sh4/hwmap.py`, below).

## Library map (pass 2, 2026-12-17)

`tools/sh4/hwmap.py` tags each function by the hardware registers it
references (P1/P2 mirrors only, round bit masks ignored) and by its FTRV/FIPR/FSCA/FSRRA use.
The tags group into contiguous blocks, and the call graph confirms the
layering: the game calls everything, Ninja2 → KAMUI2 → Shinobi, the sound and
movie libraries call Shinobi and KAMUI2, and nothing calls back into the game.
The blocks are in `symbols/regions.tsv` (editable; boundaries are function-exact
but still medium confidence):

| Range | Library | Evidence |
|---|---|---|
| `8C010000`–`8C010138` | startup | entry stub, stack fill, section init, `jsr main` |
| `8C010138`–`8C02595E` | Ninja2 | dense vector FPU up to `8C0256AC`; calls KAMUI2; called ~1000× by the game |
| `8C02595E`–`8C036000` | KAMUI2 | PowerVR registers, VRAM, TA FIFO, DMAC/PVR-DMA |
| `8C036000`–`8C04983A` | Shinobi | Holly interrupts, Maple, TMU, INTC, SCIF, RTC, BIOS syscalls, `syMalloc` |
| `8C04983A`–`8C072000` | CRI + Manatee | self-naming error strings |
| `8C072000`–`8C084000` | game engine? | unoptimised code, no hardware access |
| `8C084000`–`8C094000` | C runtime + game framework | `memset`, `main`, float setters, object manager |
| `8C094000`–`8C0E8640` | game | game file names and Japanese text |

### Public API surface

Functions in a library that are called from outside it. These are the entry
points the native SDK layer (§5.4) has to provide; the rest of each library
is internal.

```
library                      functions  called from outside
startup                              3                    0
Ninja2                             410                   95
KAMUI2                             418                   80
Shinobi                           1025                  139
CRI/Manatee                       1719                   57
game engine?                       441                   41
C runtime + game framework         422                  183
game                               695                   10
```

The address lists are in `<analysis>/api_surface.txt`.

### Anchors named by hand (`symbols/manual.tsv`)

| Address | Name | How we know |
|---|---|---|
| `8C010000` | `startup` | entry point |
| `8C010068` | `startup_main` | fills the stack with `SEGA`, init, `jsr main`, endless loop |
| `8C01009C` | `startup_init_sections` | zeroes BSS, copies initialised data |
| `8C08A67C` | `main` | the startup's `jsr` target |
| `8C0857A8` | `memset` | fill loop, returns dst |
| `8C0483DE` | `syMalloc` | allocator thunk; called from `main` with buffer sizes; body masks interrupts, 32-byte rounding |
| `8C0483E8` | `syFree?` | sibling thunk (unconfirmed) |

### Next

Name the ~370 public entry points by behaviour, working down from `main`:
its first calls are the SDK init sequence (system/video setup, memory pools,
sound, pads), then the frame loop. Each name is checked against its call sites
(argument values and types) and recorded in `symbols/manual.tsv` with the
evidence. Official Katana names are used only when the behaviour clearly
matches; otherwise a descriptive name with the library prefix
(for example `km_unknown_set_display_8C0259xx`).

## Files

| File | Where | Contents |
|---|---|---|
| `functions.tsv` | analysis | entry, extent, instruction count, seed source, callers/callees, switches, problems |
| `calls.tsv` | analysis | static call graph |
| `strings_ref.tsv` | analysis | which function loads which string |
| `unresolved.tsv` | analysis | indirect jumps/calls not resolved statically, plus syscalls |
| `gaps.tsv` | analysis | bytes not claimed by code or literal pools |
| `names.tsv` | analysis | names and library tags with their evidence |
| `symbols/sdk_symbols.tsv` | repo | generated symbol list for the recompiler |
| `symbols/manual.tsv` | repo | hand-confirmed names; these override generated ones |
| `symbols/regions.tsv` | repo | library address blocks (lowest-priority tag) |
| `hw.tsv` | analysis | hardware blocks and vector-FPU use per function |
| `api_surface.txt` | analysis | per-library entry points called from outside |
