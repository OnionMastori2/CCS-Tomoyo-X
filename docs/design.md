# Design: CCS Tomoyo no Video Daisakusen → Original Xbox static recompilation

Code and reports cite this file as **README §N**. Keep section numbers stable:
add new material as sub-sections or append new sections at the end. Don't renumber.

Status: **draft 1 (2026-12-17)**, written after the first disc survey. Anything
marked *(verify)* is an inference from that survey and still needs confirming.

---

## §1 Goal

Run *Cardcaptor Sakura: Tomoyo no Video Daisakusen* (Dreamcast, Sega, JP,
HDR-0115 V1.001, 2000-11-22) natively on a **stock 64 MB Original Xbox**
(Pentium III 733 MHz, NV2A), with an English translation built in.

- **Static recompilation:** every SH-4 function in the game executable becomes
  one C function. The translation happens ahead of time and the output is
  compiled with RXDK (MSVC, x86 + SSE1).
- **Native SDK:** the Katana SDK layer (Shinobi, Ninja2, KAMUI2, the Manatee
  sound driver interface) plus the CRI middleware (ADX, Sofdec) is written in
  C for the Pentium III. Game code calls it directly.
- **No hardware emulation:** no PowerVR2/TA, no AICA, no ARM7, no GD-ROM
  controller, no Maple bus. The native layer talks to D3D8, DirectSound, XAPI
  file I/O and XInput.
- **Behaves like the original:** checked by input-tape replay (§8).

## §2 Non-goals

- Not a general Dreamcast recompiler. Tools may be general where that is
  cheap, but this one game is the target.
- **No Dream Passport 3.** The disc also carries a full web browser
  (`2_DP.BIN`, 3.4 MB of SH-4, about 3× the game's code) that the game reboots
  into (`DP3Reboot`) for its online features. That service is long dead. The
  reboot gets a stub (§5.7); `2_DP.BIN`, `SG_DPLDR.BIN`, `MAIGO.BIN` and
  `DP*/` are not ported.
- **No VMU mini-games.** `VMS_GAME/*.BIN` are LC86K programs that the game
  downloads to the VMU. The Xbox can't run them, so the download option is
  hidden or replaced (§5.6).
- No widescreen, upscaling or other enhancements before §9 M6. Faithful first.

## §3 Disc inventory (survey of 2026-12-17)

Full notes: `docs/disc-inventory.md`. Summary:

| Item | Detail |
|---|---|
| IP.BIN | `SEGA SEGAKATANA`, HDR-0115, V1.001, 20001122, area J, boot `1ST_READ.BIN` |
| Main executable | `1ST_READ.BIN`, 1,027,164 bytes, loads at `0x8C010000` |
| Rough function count | ~2,900 `sts.l pr,@-r15` prologues, ~6,000 `rts`, so about 4–6k functions including statically linked SDK code |
| Code overlays | none found yet *(verify: search for loaders that read into executable memory and jump to it)* |
| Shinobi | 2.21 (Build Oct 13 2000) |
| Ninja | Ninja2 Ver 2.01.010 (Build Oct 10 2000) |
| KAMUI | KAMUI2 / "KAMUI-Darkness" (NEC 1999) |
| Sound | Manatee driver (`MANATEE.DRV`, 36,960 bytes, ARM7), `sdPstm*` streaming API |
| CRI | ADXT 5.94, ADXF 5.78, SJ 5.53, LSC 1.10, ADXENC 1.00, SFD/MPV/MPS 1.52 (Sofdec), SFH 1.07, DCT 1.19 |
| Assets | 1,479 PVR, 26 PVM, 459 NJ, 446 NJM, 92 NSC, 91 NJC, 44 ADX, `SOUND/SOUND.AFS` (92 MB), 3 Sofdec M1V movies (73 MB) |
| Total data | ~1.1 GB (fits a DVD-5 XISO; the HDD is not needed) |

## §4 Hardware gap

| Dreamcast | Original Xbox | Consequence |
|---|---|---|
| SH-4 200 MHz, big ISA quirks (delay slots, T bit, MAC, banked regs) | PIII 733 MHz | Plenty of headroom for one C function per SH-4 function, with guest registers in a context struct |
| 16 MB main RAM + 8 MB VRAM + 2 MB sound RAM | 64 MB unified (≈ 50–55 MB usable by a title) | Guest RAM is one 16 MB host block. Textures live in D3D. Budget in §6 |
| PowerVR2 tile renderer: per-pixel translucency sort, modifier volumes, twiddled/VQ textures | NV2A immediate-mode | Translucent lists need sorting; modifier volumes become stencil; VQ is decoded at load (up to 4× size, see §10) |
| SH-4 FPU: FPSCR.PR/SZ modes, FIPR/FTRV/FSCA/FSRRA, denormals flushed | SSE1 scalar/vector, x87 | Single precision goes through SSE scalar ops; FSCA uses the real hardware table; FSRRA reproduced bit-exactly. PIII has FTZ but **no DAZ** *(verify)*, so denormal inputs need care |
| AICA + ARM7 running Manatee | MCPX APU via DirectSound | The `sdXxx` API and ADX decode are native (§5.5) |
| GD-ROM, ISO9660 via GDFS | DVD (XDVDFS) / HDD | GDFS maps to `D:\` file I/O, async semantics kept |
| Maple controller, VMU, Puru Puru | XInput pad, HDD saves, rumble | §5.6 |

## §5 Architecture

```
 tools/ (host, Python)                     Xbox build (RXDK)
 ─────────────────────                     ─────────────────────────────────
 extract_disc.py  ─► 1ST_READ.BIN          generated/*.c   (one C fn per SH-4 fn)
 sh4dis/          ─► CFG + function list        │ calls
 sigmatch/        ─► SDK function names         ▼
 recomp/          ─► generated/*.c  ──────► runtime/  guest ctx, memory, dispatch
                                            sdk/      Shinobi, Ninja2, KAMUI2, sd*
                                            cri/      ADX, AFS, Sofdec
                                            platform/ D3D8, DSound, XInput, saves
```

### §5.1 Recompiler pipeline (host)
1. **Load** `1ST_READ.BIN` at `0x8C010000`. Data regions come from the
   analysis, not guesswork.
2. **Discover functions** by recursive descent from the entry point, `bsr`/`jsr`
   targets, constant-pool `mov.l @(disp,pc)` targets used by `jsr`/`jmp`, and
   pointer tables. Report anything unreached.
3. **Identify the SDK.** Match statically linked library functions by
   signature (§5.2), so calls to them bind to native code rather than being
   recompiled.
4. **Lift** each game function to C: delay slots handled explicitly, T bit as
   a variable, PC-relative loads folded to constants, `jsr`/`bsr` as direct C
   calls, `jsr @rN`/`jmp @rN` through `dispatch(addr)` (§5.3).
5. **Emit** `generated/funcs_XXXX.c` plus a sorted address→function table.
   Each function carries a `/* 8C0xxxxx */` comment and the original
   disassembly as comments, so it can be debugged.

Language: Python for the host tools (fast to iterate; speed doesn't matter
for a ~1 MB input).

### §5.2 SDK identification
Shinobi, Ninja2, KAMUI2 and CRI are statically linked without symbols. Plan:
- **Decided (2026-12-17): no Katana SDK libraries are available**, so there
  are no signatures to match. SDK functions are identified by hand, in this
  order:
  1. **Error and version strings.** The CRI libraries name their own
     functions in error messages (`ADXF_Open`, `ADXT_StartAfs`,
     `mwPlyCreateSofdec`, `sdPstmPlay`, …). Every function that references
     such a string is labelled directly.
  2. **Call-graph propagation.** Known callers and callees narrow down
     neighbours (`mwSndOpenPort` calls `sdPstmOpenPort`, and so on).
  3. **Public Katana headers and documentation** for prototypes and
     argument order, plus Dreamcast homebrew references (KallistiOS,
     Flycast's HLE notes) for hardware-facing behaviour.
  4. **Usage patterns:** the PVR/NJ loaders are found through the file names
     they open; KAMUI2 through the store-queue writes to `0x10000000` (TA
     FIFO); Ninja matrix functions through FTRV/FIPR density.
  5. Whatever is left unnamed is recompiled like game code (§5.4).
- Output: `sdk_symbols.txt` (address → name → native binding or
  "recompile"). Anything unbound gets recompiled like game code, which is a
  valid fallback (§5.4).

### §5.3 Runtime (Xbox side)
- `Sh4Ctx`: r0–r15, banked r0–r7, sr (T/S/Q/M kept as separate fields),
  gbr, mach/macl, pr, fpscr, fpul, fr/xf banks. One global instance; the game
  is single-threaded apart from interrupt-driven callbacks (§5.4).
- **Memory:** guest addresses are translated by region.
  `0x8C000000–0x8CFFFFFF` (and the P0/P2 mirrors) → `g_ram + (a & 0xFFFFFF)`.
  The fast path is an inline mask-and-add. Any other region traps in debug
  builds; in release it goes to handlers (store queues at `0xE0000000`, a few
  memory-mapped registers if the game touches hardware directly).
- **Endianness:** both sides are little-endian, so no swapping is needed.
- **Dispatch:** `dispatch(addr)` does a binary search of the function table.
  A miss is a hard error that logs the address, so the analysis can be fixed.
  No interpreter in release; an optional SH-4 interpreter in debug builds
  helps with triage.

### §5.4 Native SDK boundary
- The boundary is the **public SDK API** (`sb*`, `nj*`, `km*`, `sd*`, `gd*`,
  `bu*`, `per*`, `syTmr*`, `ADX*`, `mwPly*`/`mwSfd*`). The game's calls bind to
  native C implementations with the same semantics. Arguments are read from
  r4–r7, fr4–fr11 and the stack per the SH C ABI; results go to r0/fr0.
- **Interim fallback (allowed, tracked):** a library function can be
  recompiled from its SH-4 code instead of reimplemented. Ninja2 is the
  obvious case: recompiling Ninja over a native KAMUI2 gets a picture on screen
  sooner. Each such function is listed in `docs/native-coverage.md` and
  swapped for native code over time, so that by §9 M5 the README's claim
  ("compiled for the Pentium III") holds.
- **Interrupts and callbacks:** the V-blank and other callbacks the game
  registers (`syChain*`, `njSetVSyncFunction` and similar *(verify)*) are
  called from the native frame loop at the same logical points. Nothing
  preempts generated code, which keeps runs deterministic.

### §5.5 Graphics and audio
- **KAMUI2 → D3D8, via the TA lists (decided 2026-12-17):** Ninja2 does not
  call a vertex API. 109 of its functions write polygon data straight into the
  PowerVR's input (TA parameter blocks) through store queues, which the game's
  MMU set-up maps onto the TA FIFO. So:
  - KAMUI2's set-up functions (display mode, frame buffers, texture memory,
    scene begin/end, render, flip) are native.
  - Store-queue flushes and writes aimed at the TA FIFO go to a native TA
    parser (`sdk/ta.c`), which collects the polygon lists per frame: opaque,
    punch-through, translucent and modifier volumes, with their ISP/TSP/texture
    control words.
  - At render time the lists become D3D8 draws. Translucent polygons are
    sorted per frame, as PowerVR's auto-sort would do. Modifier volumes become
    stencil.
  - VRAM is plain 8 MB storage; textures are decoded from it (twiddled, VQ,
    palettised, ARGB1555/4444/565) into swizzled Xbox textures and cached by
    address and format.
  - Nothing renders like the PowerVR (no tile renderer, no ISP/TSP
    emulation); only its input format is decoded. Later, Ninja2's drawing
    entry points can be made native one by one so they feed D3D directly
    (§5.4).
  - 640×480 native; 480p and 480i both supported.
- **Audio:** Manatee `sdXxx` calls → a small native mixer on DirectSound.
  ADX decode is native (the format is well documented), streamed from
  `SOUND.AFS` through an ADXF/AFS implementation.
- **Sofdec movies:** MPEG-1 elementary video (`.M1V`) decoded natively (a
  pl_mpeg-style decoder fits the PIII budget at 320×240–640×480 *(verify the
  resolutions)*), with ADX audio.

### §5.6 Input and saves
- Maple pad → XInput (A/B/X/Y, triggers, D-pad/stick). Rumble maps to the
  pad motors if the game uses Puru Puru *(verify)*.
- VMU/BUP saves → Xbox save games (`XCreateSaveGame`), keeping the BUP file
  names, with the CRC handled as the game expects (`BUPFILE_CRC` is checked).
- **Storage: hard disk plus memory units, hard disk by default** (decided
  2026-12-17). The native BUP layer exposes the hard disk (`U:`) and any
  inserted memory units (`XMountMU`) as save devices:
  - Hard disk is device 0 and is preselected, including for autosave.
  - Memory units appear in the game's own card-select screens as
    "Memory Unit (controller N, slot A/B)", drawn with the memory-unit icon.
  - Removing an MU mid-save follows the game's existing "card removed" path,
    with Xbox wording (§7.1).
  - Copying saves between devices keeps working through the game's existing
    copy screens (コピーもと/コピーさき).
- VMU LCD graphics (`LCD/*.BIN`, 48×32 1bpp) can be drawn as a small
  on-screen icon, or dropped.

### §5.6.1 Controller artwork
- `COMMON/PAD.PVR` (256×128 ARGB1555, rectangle) is the game's controller
  icon: a pixel-art Dreamcast pad, 1-px black outline, white body, with a
  dimmed copy at +128 px for the inactive state (dim colour = 41 + 0.52·c).
- Replaced by an Xbox "Duke" drawn in the same style, with a **black body**
  (chosen 2026-12-17; `--white` gives the game-style white one). Because
  darkening black art barely changes it, its inactive copy is washed toward
  mid-grey instead of darkened:
  `tools/art/make_pad_duke.py` → `Media/override/COMMON/PAD.PVR`. Same size,
  same positions, same GBIX index (7), so it is a drop-in override.
- `COMMON/VM.PVR` (128×64 ARGB4444, GBIX 0x0A), the VMU icon, is replaced by
  a black Xbox memory unit in the same style and footprint, keeping the soft
  alpha edges: `tools/art/make_vm_mu.py` → `Media/override/COMMON/VM.PVR`.
- **Dashboard icons** (`tools/art/make_title_icons.py` → `generated/icons/`,
  built from the user's disc, not committed):
  - `TitleImage.xbx` (128×128 DXT1): Kero, from `COMMON/M_KEROFACE.PVR`.
  - `SaveImage.xbx` (64×64 DXT1): Tomoyo, the game's own VMU icon for its
    system save, doubled with nearest-neighbour scaling. The VMU icons are in
    `1ST_READ.BIN`: six ARGB4444 palettes at `8C0EE140`, then six 32×32 4bpp
    frames at `8C0EE200` (Tomoyo, VTR1–VTR4, VTR1 again).
  - `SaveImage_VTR1..4.xbx`: the video-save icons, for per-save images.
- Any other button glyphs or prompts the game shows (found while translating,
  §7) get Duke versions in the same style. `art/reference/` holds the Duke
  reference art: the 3D render and the button-prompt sheet.
- Button mapping shown to the player follows §5.6 (Dreamcast A/B/X/Y → Duke
  A/B/X/Y by position).

### §5.7 Dream Passport stub
`DP3Reboot` and the `CCS_TOMOYO_DP3C` handoff are replaced by a native stub.
It shows a translated message ("Online features are no longer available")
and returns control the way a cancelled connection would *(verify the
game's cancel path)*.

## §6 Memory budget (stock 64 MB)

| Consumer | Estimate |
|---|---|
| Kernel + XAPI + D3D/DSound runtime | ~8–10 MB |
| XBE code (generated C + SDK), compiled | ~8–10 MB measured for the recompiled code (32-bit, `/O1`–`/O2`), plus the native SDK; reductions in `docs/recompiler.md` |
| Guest RAM (DC main RAM image) | 16 MB |
| Textures (DC VRAM ≤ 8 MB; VQ decoded may grow up to 4×) | ~8–20 MB, the main risk (§10 R3) |
| Vertex/command buffers | ~2 MB |
| Audio buffers + ADX/Sofdec streaming | ~2–4 MB |
| **Total** | ~40–60 MB |

If textures don't fit, the fallbacks are: keep VQ textures compressed as DXT1
(converted offline at build time, decoded on the GPU), plus an LRU texture
cache with eviction.

## §7 English translation

- **Where the text lives:**
  - **`1ST_READ.BIN` holds the system and story text as Shift-JIS strings**:
    823 strings, about 12,300 characters, written mostly in hiragana with
    full-width capitals, and carrying inline control codes (`@A`, `@1`, `@5`, …).
    `tools/dump_strings.py` dumps them with their guest addresses. (The first
    survey missed them: its scan only printed false positives from code.)
  - **`COMMON/M_FONT.PVR` is the glyph font** they are drawn with (512×512
    ARGB4444, twiddled with mips): punctuation, 0–9, **A–Z capitals only**,
    hiragana, katakana and a few symbols, white with a red outline.
  - English needs lowercase. Plan: a redrawn font texture in the same style
    with a–z plus punctuation, either in place of unused kana cells or as a
    second page, plus a native text-layout hook for proportional widths.
    English strings are longer than the originals, so they are not patched
    into the binary in place: the recompiler redirects string loads at known
    addresses to an English table compiled into the XBE.
  - Other text is baked into textures (e.g. `NOTICE/M_NOTICETEXT.PVR`),
    spoken in **ADX voice**, or in the **M1V movies**.
- **Approach:**
  - Redrawn English PVRs ship as override files next to the originals
    (`Media/en/...`). The native texture loader prefers an override when one
    exists. The disc data itself is never patched.
  - Subtitles for voiced scenes and movies come from a native subtitle layer
    keyed by AFS cue / movie timecode, from `translation/subtitles/*.tsv`.
  - Translation source files live in `translation/`. The tools build the
    override assets.
- Only translation-authored assets go into the repo. Original-derived assets
  are generated locally from the user's own disc.

### §7.1 Dreamcast → Xbox wording
The translation replaces Dreamcast hardware references with their Xbox
equivalents. Fixed terms live in `translation/glossary.tsv`.
- Memory card / VMU → **hard disk** (the default device) or **memory unit**
  where the player picks one (§5.6). The save-device screens list Hard Disk
  first, then Memory Unit (controller N, slot A/B), using the memory-unit
  icon (`Media/override/COMMON/VM.PVR`, §5.6.1).
- Controller ports A–D → controller ports 1–4. Controller-removal messages use
  the standard Xbox wording.
- Block counts are recomputed for the Xbox save size (Xbox blocks are 16 KB).
- Strings that only exist for the VMU mini-games or Dream Passport go unused
  (§2, §5.7).

## §8 Testing

- **Input tapes:** the native Maple/XInput layer can record and replay
  per-frame pad state (`tapes/*.tape`). Replay is deterministic because of
  §5.4 (no preemption, fixed-step frames, seeded timers).
- **State hashes:** during replay, hash guest RAM (and the KAMUI2 submission
  stream) every frame. A change must keep existing tapes' hashes identical
  unless the change is a known fix, recorded in `docs/tape-changes.md`.
- **Picture comparisons:** captures at tape frame numbers, compared against
  reference captures from an accurate emulator (Flycast) run on the same tape.
- **Real hardware:** every milestone is checked on a softmodded stock 64 MB
  Xbox, not only in xemu.
- A **Win32 test host** build (same runtime, null/D3D9 backends) lets tapes
  run fast on PC. It's optional, but very useful for bisecting.

## §9 Milestones

| | Milestone | Done when |
|---|---|---|
| M0 | Groundwork | Disc tools, design doc, repo layout *(this commit)* |
| M1 | Analysis | Function list + CFG for `1ST_READ.BIN`, SDK functions named, unreached-code report. *2026-12-17: 5,133 functions, 94.6% coverage; CRI/sd named from strings; Ninja2/KAMUI2/Shinobi located by hardware use; ~370 public SDK entry points listed. Next: name them by behaviour (`docs/analysis-m1.md`)* |
| M2 | First code | Recompiled C for all functions compiles under RXDK and links against stub SDK; boots to the game's `main` loop in the test host. *2026-12-17: all 5,133 functions recompiled, warning-free with gcc, test host runs startup → `main` → SDK init up to the first PowerVR access; builds with RXDK and runs on xemu to the same point. Native SDK layer started: Shinobi init, BIOS syscalls, gdFs file system native; `sbInitSystem` completes, next stop is KAMUI2 graphics init (`docs/native-coverage.md`)* |
| M3 | Picture | KAMUI2 → D3D8: logos and title screen render on hardware |
| M4 | Sound + movies | ADX/AFS, Manatee API, Sofdec. Intro movie plays |
| M5 | Playable | All stages finish; saves work; Ninja fully native; tapes for each stage |
| M6 | English | Translated textures, subtitles, DP3 stub message; release candidate |

## §10 Risks

- **R1 SDK identification without symbols.** Mitigation: the Katana SDK libs
  for signatures; otherwise error strings + manual work. The recompile
  fallback (§5.4) keeps progress unblocked.
- **R2 Indirect jumps and jump tables** (switch tables, function pointers in
  data). Mitigation: table detection in M1; `dispatch()` misses are logged
  with tape and frame so they can be added.
- **R3 Texture memory** (VQ expansion, §6). Mitigation: offline DXT1, LRU cache.
- **R4 FPU exactness** (denormals, FSRRA/FSCA, double-precision mode
  switches). Mitigation: unit tests against known SH-4 results, tape hashes.
- **R5 Translucency sorting differences** vs PowerVR. Mitigation: picture
  comparisons; per-list sorting rules tuned against Flycast.
- **R6 Self-modifying code or code copied into RAM** (unlikely for a
  Katana-era title, but SDK internals sometimes copy routines). Found in M1
  analysis.

## §11 Open questions

1. ~~Are Katana SDK libraries available?~~ No: manual identification (§5.2).
2. Are there code overlays after all, or is `1ST_READ.BIN` everything?
3. Which text is drawn from `M_FONT.PVR`, where are its string tables, and which text is baked into textures?
4. Exactly what does the game use DP3 for, and what is its cancel path?
5. Does the game use ADXENC at runtime (recording?) or is it just linked in?
