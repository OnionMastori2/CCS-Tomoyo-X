# Recompiler (README §5.1, §5.3, §9 M2)

## Pipeline

```
python tools/extract_disc.py <track03.bin> <extracted>
python tools/sh4/analyze.py   <extracted>/1ST_READ.BIN <analysis>
python tools/sh4/hwmap.py     <extracted>/1ST_READ.BIN <analysis>
python tools/sh4/name_functions.py <extracted>/1ST_READ.BIN <analysis> symbols/sdk_symbols.tsv --manual symbols/manual.tsv --regions symbols/regions.tsv
python tools/recomp/recomp.py <extracted>/1ST_READ.BIN generated --symbols symbols/sdk_symbols.tsv --natives symbols/native.tsv --entries symbols/manual.tsv --hooks symbols/hooks.tsv
```

`generated/` is not in git: it is derived from the game's code. Rerun the last
step whenever the analysis, symbols or recompiler change. Then extract the disc into `Media/data/disc/`
(`python tools/extract_disc.py <track03.bin> Media/data/disc --all`) and build in
Visual Studio.

## Output

| File | Contents |
|---|---|
| `generated/funcs.h` | a prototype for every function |
| `generated/funcs_NNN.c` | 35 files, ~150 functions each, ~742k lines in total |
| `generated/functab.c` | sorted guest address → function table, used by `sh4_dispatch()` |
| `generated/recomp_report.txt` | counts (tail calls, dynamic calls/jumps, switches, unsupported) |

Each SH-4 function becomes `void SH4_CALL f_XXXXXXXX(Sh4Ctx *c)`. Every
instruction is preceded by a comment with its address and disassembly.

## Translation rules

- **Registers** live in the guest context (`runtime/sh4rt.h`), reached through
  the pointer `c`. On the Xbox `SH4_CALL` is `__fastcall`, so `c` arrives in a
  register and every guest-register access is a short `[reg+disp]` instruction.
- **Memory:** `RD*/WR*` check whether the address is main RAM (inline fast
  path) and otherwise go to the runtime's slow path (CPU control registers,
  store queues, then hooks for the native SDK layer). Accesses based on `r15`
  (the stack) skip the check.
- **Literal pools:** `mov.l/mov.w @(disp,PC)` and `mova` are folded to constants
  at recompile time.
- **Calls:** `bsr`, and `jsr` through a constant, become direct C calls. `PR`
  is still set, for code that saves or inspects it. Other `jsr` go through
  `sh4_dispatch()`.
- **Returns and tail calls:** `rts` becomes `return`. `bra` or `jmp` to
  another function's entry becomes call + return.
- **Switch tables** (`mova` + `mov.l @(r0,rX)` + `jmp`, and the `braf` form)
  become C `switch` statements over the possible targets.
- **Delay slots** run inline after the branch condition or target has been
  read, as on hardware.
- **FPU:** single/double precision (`FPSCR.PR`) and 32/64-bit moves
  (`FPSCR.SZ`) are checked at run time; `FPSCR.FR` swaps the register banks.

## Status (2026-12-17)

```
functions      5133
C lines        ~742,000
tail calls     613
dynamic calls  979   (through function pointers)
dynamic jumps  98    (75 handler-table jumps + 23 BIOS syscalls)
switches       66
unsupported    0
```

- Builds without warnings with gcc (`-std=c99 -Wall -Wextra`). It has not been
  built with RXDK/MSVC yet; that is the next check.
- **Test host:** `tests/host_main.c` links everything on a PC and runs from the
  entry point. Startup, BSS init, `main`, `sbInitSystem` and the start of
  Shinobi/KAMUI2 init run as recompiled code, until the first PowerVR register
  read (`A05F810C`, display status, polled while waiting for vertical blank).
  That is where the native KAMUI2/Shinobi layer takes over (§5.4).
- **Tests:**
  - `tests/test_divide.c` runs the game's own division routines
    (`__divls`, `__divlu`, `__modls`, `__modlu`) against C on ~200,000 cases
    each: no mismatches.
  - `tests/test_helpers.c` checks shifts, `negc`, `ftrc`, `fsca`, double
    precision and the bank swap.

## Code size and the 64 MB console (§6)

Measured on one generated file, compiled as 32-bit x86, then scaled to the
whole program:

| Build | Size (all functions, estimate) |
|---|---:|
| first version, global context | ~15.5 MB at `-O1`, ~10.8 MB at `-Os` |
| context pointer + stack fast path | **~9.9 MB at `-O1`, ~7.8 MB at `-Os`** |

Recommended for the Xbox build: optimise for size (`/O1`). Further savings, in
order of expected payoff:
1. Keep guest registers in C locals inside a function, written back around
   calls.
2. Drop the per-instruction PR store on calls whose callee never reads PR.
3. Leave out the ~1,470 functions nobody references (about 7% of the code),
   with a dispatch-miss log to add back any that turn out to be needed.

## Building with RXDK

`CCSTNVDXbox.vcxproj` compiles `runtime\sh4rt.c` and `generated\*.c` (C
files are compiled as C) and disables the unreferenced-label/unused warnings
(C4102, C4100, C4189). `main.cpp` loads `D:\data\disc\1ST_READ.BIN` and calls the
entry point; when the game stops at a hardware access, the address is printed
with `OutputDebugString`.

Expect a long first build: about 24 MB of C. Debug builds are quicker than
Release, where whole-program optimisation also runs over all of it.

### XBE title, icons and memory limit

The post-build step passes these to `imagebld`:

| Option | Value |
|---|---|
| `/TESTID` | `0x43430001` ("CC" + 1) |
| `/TESTNAME` | `CCS: Tomoyo's Video Plan` (40 characters max; the dashboard title bar shows about 25) |
| `/TITLEIMAGE` | `generated\icons\TitleImage.xbx` (Kero, 128×128), if present |
| `/DEFAULTSAVEIMAGE` | `generated\icons\SaveImage.xbx` (Tomoyo VMU icon, 64×64), if present |
| `/LIMITMEM` | the title only gets 64 MB even on 128 MB consoles or xemu, so every test matches a stock console (§6) |

Make the icons with `python tools/art/make_title_icons.py <extracted> generated/icons`.
To check the result, run `imagebld /DUMP default.xbe`.

## Native functions and the debug call stack

- `--natives symbols/native.tsv` replaces listed functions with wrappers that call native C in `sdk/` (see `docs/native-coverage.md`).
- Every generated function starts with `SH4_ENTER(addr)` and returns through `SH4_RET`. With `SH4_CALLSTACK` defined (Debug builds, `tests/build_host.sh … -DSH4_CALLSTACK`) they keep a shadow call stack that faults print; otherwise they compile to nothing.
