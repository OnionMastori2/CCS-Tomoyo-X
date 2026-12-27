# Native SDK coverage (README §5.4)

Functions listed in `symbols/native.tsv` are replaced by native C in `sdk/`.
The recompiler emits each of them as a thin wrapper (`f_XXXXXXXX` → `n_name`),
so direct calls and `sh4_dispatch()` both reach the native code. A native
function reads its arguments from `r4`–`r7` (then the stack at `r15`) and
returns its result in `r0`. What it needs from the machine goes through
`sdk/platform.h`: on the Xbox `main.cpp` implements it, on the PC test host
`tests/host_main.c` does.

## Workflow: run until the next stop

1. Rebuild and run the PC test host with the call stack enabled:
   ```
   python tools/recomp/recomp.py <extracted>/1ST_READ.BIN generated --symbols symbols/sdk_symbols.tsv --natives symbols/native.tsv
   sh tests/build_host.sh <objdir> -DSH4_CALLSTACK
   <objdir>/host_test <extracted>/1ST_READ.BIN 2>&1 | python tools/sh4/annotate.py symbols/sdk_symbols.tsv symbols/regions.tsv
   ```
   The recompiler only rewrites files that changed, so a rebuild after one new
   native function takes seconds.
2. The stop names the hardware access and the guest call chain. Look at the
   functions with `tools/sh4/fninfo.py`.
3. Replace the right function: the SDK entry point whose job is the hardware
   access, not the register access itself (no hardware emulation, README §1).
   Add it to `symbols/native.tsv`, write `n_name` in `sdk/`, name it in
   `symbols/manual.tsv` with the evidence.
4. If the function also sets up software state that other recompiled code
   reads later (tables, handles), a no-op isn't enough. Replace it together
   with the API that uses that state.

Debug builds on the Xbox also define `SH4_CALLSTACK`; the red stop screen then
shows the last eight functions of the call chain.

## Replaced so far

| Address | Native | Library | What it did on the Dreamcast | Native behaviour |
|---|---|---|---|---|
| `8C02DA80` | `n_kmSetBorderColor` | KAMUI2 | PVR border colour register | no-op (no border on Xbox) |
| `8C036340` | `n_sy_wait_vblank` | Shinobi | polls SPG_STATUS with a TMU timeout | `plat_wait_vblank()` |
| `8C0476CC` | `n_sy_hw_init_regs` | Shinobi | INTC/SCIF reset + table of system-bus, G2, PVR-DMA, Maple register values | no-op |
| `8C046C30` | `n_sy_cache_invalidate` | Shinobi | operand-cache invalidate from the uncached mirror | no-op |
| `8C0463EC` | `n_sy_cache_config` | Shinobi | CCR cache mode | no-op |
| `8C048C10` | `n_sy_mmu_map` | Shinobi | install a UTLB mapping | recorded; store-queue flushes are translated through it |
| `8C041E58` | `n_sy_modem_detect` | Shinobi | modem ID probe over G2 | returns -1 (no modem; online is stubbed, §5.7) |
| `8C045084` | `n_sy_cable_detect` | Shinobi | AV cable bits in AICA `0x2C00` | VGA, so the game picks 640×480 progressive |
| `8C044A5C` | `n_sy_rtc_read` | Shinobi | AICA RTC counter | platform local time, seconds since 1950 |
| 14 `gdFs` functions | `sdk/gdfs.c` | Shinobi | GD-ROM file system (ISO9660 driver, drive layer, BIOS) | file I/O on the extracted disc; see below |
| BIOS vectors | `sdk/bios.c` | BIOS | sysinfo, flash ROM, GD-ROM, font ROM, menu syscalls | sysinfo + flash ROM native (128 KB image, factory partition = Japan); GD-ROM, font ROM and menu stop with a message |

## File system (`sdk/gdfs.c`)

File access is layered as
`game / ADX / Sofdec → cvFs* (CRI CVFS) → "GD" device (gdCi*, table at 8C0F2AFC) → gdFs* (Shinobi) → ISO9660 driver → drive layer → BIOS`.
The game also calls `gdFs*` directly, so `gdFs` is the native cut: CVFS and
the `gdCi` device stay recompiled and call the native functions.

| Address | Function | | Address | Function |
|---|---|---|---|---|
| `8C03A318` | gdFsInit body | | `8C039B7A` | gdFsSeek |
| `8C03A3EC` | gdFsOpen | | `8C039BC6` | gdFsTell |
| `8C039AF4` | gdFsClose | | `8C039C1E` | gdFsRead |
| `8C03A394` | change directory | | `8C039D84` | gdFsReqRd32 |
| `8C03A3D6` | size by name | | `8C03A0A4` | gdFsGetStat |
| `8C039B2C` | gdFsGetFileSize | | `8C03A0BC` | sectors transferred |
| `8C039B46` | gdFsGetFileSctSize | | `8C03A0D2` | stop transfer |

- Handles are 128-byte records in guest low RAM (`8C001200`+) with the
  original field layout (`+12` bytes, `+16` sectors, `+20` position, `+24`
  transferred, `+76` open, `+80` status).
- Reads complete immediately; status goes straight to 1 (complete).
- Names are resolved against the current directory: upper case, `\`
  separators, `;1` dropped, `.`/`..` handled. The directory-record argument of
  `gdFsOpen` is ignored for now.
- Data root: `D:\data\disc\` on the Xbox (`Media\data\disc` in the repo),
  the extracted disc folder on the PC test host. `tools/extract_disc.py --all`
  writes it (2,796 files, 375 MB; the rest of the 1.1 GB track is padding).
- `CCS_TRACE_FILES=1` makes the PC test host log every file it opens.

## Current stop (2026-12-17)

`sbInitSystem` runs to completion: Shinobi hardware init, CVFS with the GD
device, native file system. `main` continues into KAMUI2: `8C02595E` →
`8C02B3CE` → `8C032A00` reads the PowerVR core ID register (`A05F8000`). That
is the start of graphics initialisation: next is the native KAMUI2 → Direct3D
layer (§5.5, §9 M3).

## Findings on the way

- Functions referenced only as data (like CVFS's `8C037620`, a 2-instruction
  "return the interface table" function) can be missed by the analysis. A
  dispatch miss shows them; naming the address in `symbols/manual.tsv` makes
  it an entry point (`--entries symbols/manual.tsv` for `analyze.py` and
  `recomp.py`).
- KAMUI2 reads the Holly revision (`A05F689C`) and applies an early-chip
  workaround below 10; the bus-register store reports `0x11`.

- `sy_exception_init` (`8C047DBC`) runs recompiled after all. A no-op left its
  interrupt-handler table pointers unset, and the next handler registration
  wrote to address 0. The runtime starts with `VBR = 8C00F400` (as the boot
  code leaves it), so the handler code it copies lands harmlessly in RAM. The
  handlers never run; interrupt callbacks are called by the native frame loop.
- Sound RAM (`00800000`–`009FFFFF`) is plain 2 MB storage in the runtime, and
  Holly's bus-control registers (`A05F6800`–`A05F7FFF`) are an inert store
  (writes kept and read back). PowerVR core and AICA registers still stop the
  run.

- The game runs with the MMU on (`MMUCR.AT`). Shinobi maps the store-queue
  area onto main RAM (`E0000000` → `0C000000`), the TA FIFO (`E1000000` →
  `10000000`) and the YUV converter (`10800000`) in 1 MB pages.
- Shinobi's cache routines jump into their own code through the uncached
  P2 mirror (`A…`/`AC…`). Any function doing that must be replaced natively:
  the recompiled code has no entry point at those addresses.

## 2026-12-17: from KAMUI2 init to a running main loop

The PC test host now runs the game's main loop at the display rate (about 57
frames/s, 1,140 frames in 20 s), each frame sending its polygon lists to the TA.
Only `MANATEE.DRV` and `SOUND\SOUND.AFS` have been opened so far: the game is
probably in a start-up wait on sound (still a stub).

What it took:

| Area | What is native now | Where |
|---|---|---|
| PowerVR registers | `A05F8000-A05F9FFF` inert store; ID `17FD11DB`, revision `11`; STARTRENDER calls the render hook and raises render-end events | `runtime/sh4rt.c` |
| AICA registers | `00700000-00710FFF` inert store | `runtime/sh4rt.c` |
| KAMUI2 vblank wait | `8C032960` | `sdk/kamui2.c` |
| Interrupts | Holly SB_ISTNRM/EXT/ERR with IML6/4/2 levels, write-1-to-clear; handlers called from the VBR+0x200 table at function entry and when SR's mask drops; vblank from the platform (D3D vblank callback on the Xbox) | `runtime/sh4rt.c`, `sh4rt.h` |
| TMU | three counters from the platform clock, underflow, UNIE interrupts (IPRA priority) | `runtime/sh4rt.c` |
| DMA | G2 (sound RAM), channel 2 (TA FIFO / texture path), PVR DMA, Maple; each copies at once and raises its end event | `runtime/sh4rt.c` |
| Maple | port A answers as a standard controller (`plat_pad_read`), B-D empty | `sdk/maple.c` |
| gdFs | driver table with 32 slots; `gdFsLoadDir` into directory records, `gdFsSetDir`, server and tray-open slots | `sdk/gdfs.c` |
| Shinobi threads | `8C043EF0` switch and `8C0440F0` switch-at-interrupt-exit: one host fiber per guest context block | `sdk/thread.c` |
| setjmp/longjmp | host setjmp at the 4 call sites of `8C085860` (recomp.py); native longjmp `8C085640`, which also starts or resumes game tasks on fibers | `sdk/crt.c`, `tools/recomp/recomp.py` |
| C runtime | block copy `8C085BF4`/`8C085C00` | `sdk/crt.c` |
| Sound | `sdDrvInit` (`8C04AC88`) silent stub | `sdk/sound.c` |

Recompiler fix: 35 functions own code below their entry (a backwards tail jump
into the function before them). They used to start at their lowest block; they
now begin with a `goto` to the entry. `recomp_report.txt` counts them.

Platform additions (`sdk/platform.h`): `plat_pad_read`, `plat_fiber_self/create/
switch` (Win32 fibers on the Xbox, ucontext on the test host). The Xbox main thread
stack is now 1 MB (`imagebld /stack`).

Test host switches: `CCS_SECONDS`, `CCS_TRACE_DMA`, `CCS_TRACE_MAPLE`,
`CCS_TRACE_THREADS`, `CCS_WATCH_FN=<addr>` (arguments on entry),
`CCS_WATCH_ADDR=<addr>` (changes of a RAM word), `CCS_DUMP=<addr>,<bytes>`.

Next: find what the start-up loop waits on (likely sound or ADX), then the D3D8
renderer for the TA lists (each frame currently has 35 one-vertex strips, so the
sprite path in `sdk/ta.c` needs checking first).

## 2026-12-17 (later): what the start-up screen is

With a pad mapped (Xbox: `plat_pad_read` in main.cpp; test host: `CCS_PAD=<hex>`),
pressing buttons changes nothing: the screen the game draws every frame is CRI's
error print (`8C090420`, text buffer `8C1A5924`):

    E1204:mwRnaCreate Cannot open MWSND

35 characters = the 35 one-vertex strips per frame. The game's own code
(`8C094000`+) never starts. The per-frame engine tasks seen in the profile are the
peripheral/memory-card slot manager (`8C07C6C6`, 8 slots, 25 states).

Cause: CRI's ring-buffer audio (RNA) opens an output port through the MWSND
interface, a table of 24 functions at `8C0F2D30` (`-8` init, `-4` reset, `+0`
OpenPort ... `+92`). The originals build on Manatee's sd* layer (`sdMemBlkCreate`,
`sdPstmOpenPort`, `sdSndMemAllocateBank`), which needs the ARM7 driver that
`sdDrvInit` no longer starts.

Plan: implement the MWSND table natively.
Port block (104 bytes, guest memory): +12 channels, +16 bits per sample,
+20 sampling rate, +24.. per-channel sound-RAM addresses, +48 PSTM handle,
+64 ring-buffer bytes per channel (0x4000), +72 volume.

Entry meanings so far:
- +28 buffer size in samples: `+64` × 8 / bits.
- +36 play position (samples).
- +40/+44 set/get sampling rate.
- +48/+52 set/get bits.
- +56/+60 volume.
- +64/+68 pan.
- +72 extra parameter.
- +80 transfer, +84 no-op, +88 transfer status.

Play position advances with real time at the port's rate; data is copied into
sound RAM (later mixed to the Xbox's audio output).

## 2026-12-17 (evening): past the sound error, stuck in Sega's flash manager

Fixed since the last entry:
- MWSND ports are native (`sdk/mwsnd.c`, 21 entries). Handles are the original
  instances (pool `8C11B12C`, 8 x 104 bytes, word 0 = interface `8C0F2D3C`).
  CRI opens one stereo and six mono ports (16-bit, 44,100 Hz, 8,192-sample rings,
  pan -15/+15). Play position advances with the platform clock; no audio output yet.
- gdFs driver slot +48 is a name lookup that fills GDFS_DIRINFO {+0 FAD, +4 size,
  +8 flags}, not "size by name". Native now fills all three (stand-in FADs mapped
  back to paths by `gdfs_fad_path`). This fixed `memory alloc adxf buf`.
- The flash image formats partition 2 and adds the system-settings block (ID 5,
  Japanese, stereo, clock). Shinobi looped scanning an unformatted partition.
- IP.BIN is loaded at 8C008000 at start-up, as the BIOS does (product number etc.).
- Xbox pad mapped in `plat_pad_read` (main.cpp).

The game now loads COMMON\COMMON.PVM, NULL1.NJ, its SE*.ADX sound effects and the
VMU LCD images (LCD\NG/OK/SHIYOU/BLANK.BIN), renders ~60 empty frames, then stops.

Where it stops: game function `8C09E734` calls Sega's flash manager (`fmMng Ver
1.04`, Shinobi region `8C0426B8`-`8C044E30`) `fmInit` (`8C0428A8`) in a loop that
never yields until it returns non-zero. fmInit reads a record keyed by the product
number from IP.BIN ("HDR-0115  ", built by `8C043AA4` from 8C008000) in flash
partition 3: records are 4 blocks from block 24 (`24 + 4 * slot`), key at block+2.
The search (`8C0429E4`) finds nothing on an empty partition, `8C043958` returns 0
with error 3 in `8C111638`, and nothing is ever written. The game's own flash data
is `sys_cfg_buf`, read/created by the state machine `8C09E808` (fm calls `8C043958`,
`8C043C34`, `8C043C8A`); `8C09E964` shuts fm down (`8C042B88`).

Next: replace the fm API the game uses natively, backed by a file on the Xbox hard
disk (README §5.6 saves): fmInit/fmExit, read, write/create and status, after
working out each call's arguments from 8C09E734/8C09E808. Open question: on a real
console this record must already exist or be created somewhere not yet found.

## 2026-12-17 (night): boot to the title menu (test host)

- Sega's play log (fmMng 1.04) is native (`sdk/playlog.c`): `pl_init` (`8C0428A8`)
  and `pl_read` (`8C043958`) always succeed with an empty record. The game's
  start-up (`8C09E734`) looped on pl_init forever on an empty flash partition.
- 21 data-referenced functions whose real start is a few bytes before the start
  analysis found (literal loads before the `sts.l pr` prologue, or a lone `rts`
  stub) were added to `symbols/manual.tsv`; one of them (`8C0980EC`) was the next
  stop. Found by scanning the data area for pointers that land just before a
  function entry.

Result on the test host: start-up notice screen (NOTICE\*, ~870 strips / ~4,100
vertices a frame, 60 fps), then with Start or A pressed (`CCS_PAD=8` / `4`) the
LOGO and MAIN_TITLE sets load and the title menu runs (models CCS, PICTURE, START,
CREDIT, TOMOYO, BACK2; camera). No stop in 60 s runs.

Next: the D3D8 renderer for the TA lists (README §5.5), then audible sound.

## 2026-12-17 (night): renderer

- `sdk/render.c` / `render.h`: TA strips -> pre-transformed vertices (D3D
  XYZRHW|DIFFUSE|SPECULAR|TEX1 layout; z = 1/(1+1/w), depth compares reversed)
  and render state (blend, depth, alpha test, shading mode, offset colour, UV
  clamp/mirror, filter). Drawn in list order opaque, punch-through, translucent
  (submission order; no translucency sort yet).
- Textures decoded from VRAM into a cache: ARGB1555/565/4444, YUV422, palettised
  4/8-bit (palette RAM at A05F9000, format from PAL_RAM_CTRL), twiddled, linear and
  strided, VQ, mipmaps (top level). VRAM 4 KB pages carry a version
  (`g_vram_ver`, bumped on every VRAM write) so changed textures are decoded again.
- TA parser fix: intensity-mode global parameters of 64 bytes keep the face colour
  in words 8-11 and the offset colour in 12-15 (was read from 4-7: green/yellow
  characters).
- Back-ends: Direct3D 8 in main.cpp (swizzled A8R8G8B8 textures, fixed-function
  stages; depth buffer D24S8; presentation immediate since the game waits for
  vblank); test host: `tests/soft_raster.c`, snapshots with `CCS_SNAP=<frames>` or
  `CCS_SNAP_EVERY=<n>` (snap_NNNNN.ppm), `CCS_DUMP_TEX=1` (tex_NNN.ppm),
  `CCS_RDBG=1/2` (white vertex colours / no textures), `CCS_TRACE_TEX=1`.

Checked on the test host: notice screen (Tomoyo animating), CRI Sofdec/ADX logos,
title menu. Not done yet: modifier volumes (shadows), fog, translucency sorting,
background plane, mip levels below the top, two-volume polygons.

Translucency fix: the game uses autosort (ISP_FEED_CFG = 00800408, bit 0 clear).
Translucent strips are now drawn back to front by average depth (stable, so 2D
layers at one depth keep their order), and translucent texels with alpha 0 are
discarded (`RStrip.alpha_test`), so a quad's transparent area writes no depth.
Fixed: title-menu header cut off along the logo's edge, selected menu item hidden
under its highlight, white boxes round the logos on the illustration title screen.
Seen on the test host since: SEGA logo, CRI logos, animated title logo, illustration
title, autosave notice ("memory card needs 2 free blocks" - no VMU yet), title menu
(with the disabled ホームページ item).

## 2026-12-17 (night): sound output

CRI's sound ports now play. Findings:
- `+80 Trns(h, channel, ring position, source, samples [stack])`: copies decoded PCM
  into the channel's ring (16-bit, 0x240 samples per call for ADX streams). At
  position 0 the original also copies the ring's start past its end (guard samples
  for the AICA's interpolation); the native mixer wraps instead.
- `+88 GetTrnsStat` returns 1 when the transfer has finished. Returning 0 made CRI
  wait forever after the first transfer and never call Play (the cause of silence
  earlier, invisible because the ports only kept time).
- `+56 SetVol(h, vol)`: 0.1 dB steps, 0 = full. `+64 SetPan(h, channel, pan)`: -15..+15;
  the stereo port pans its channels -15/+15, mono ports 0.

`sdk/mwsnd.c` keeps a ring per channel and mixes every playing port in `snd_mix`
(44,100 Hz stereo, linear interpolation, CRI volume and pan). The mixer advances each
port's play position by what it consumed, so CRI's streaming is paced by the audio
hardware. Platforms: Xbox `SoundInit`/`SoundThread` in main.cpp (looping DirectSound
buffer, ~70 ms ahead of the play cursor); test host: the 60 Hz thread pulls 735
frames per tick, `CCS_WAV=<file>` writes them out. Without a mixer attached the
ports keep clock time as before.

Test host, 40 s: Tomoyo's spoken notice plays on a mono port from ~4 s to ~33 s,
clean (no clipping, no ring seams in the spectrum).

## 2026-12-17 (late): untextured surfaces on the Xbox

Xbox screenshots past the menu: title logo a white box, the magic circle, the story
screen's background and the 3D street untextured. The test host drew all of them, so
decoding was fine: the Xbox ran out of texture memory. The cache never freed
anything (entries left only on hash collisions) and kept every texture at 32 bits,
so after a few screens `CreateTexture` failed and strips drew without texture.
(Memory: the XBE is ~10.7 MB of code, plus 16 MB guest RAM and 8 MB VRAM.)

Fixes (`sdk/render.c`, main.cpp):
- Byte budget (`render_set_tex_budget`, Xbox 12 MB): least recently used entries not
  drawn this frame are evicted first; a failed create evicts and retries.
- Textures keep their source precision (`RTEX_1555/565/4444`, 8888 only for 8888
  palettes and bump maps): half the memory, no visible loss.
- Palettised textures are keyed on a hash of their palette entries instead of
  being destroyed and re-created every frame.
- Xbox `TexDestroy` waits for the GPU (`BlockUntilNotBusy`) before releasing.
- Stats: `cache_bytes`, `evictions`, `create_failures`; test host
  `CCS_TEX_BUDGET=<KB>`. With a 2 MB budget the host evicts constantly and every
  screen through the story intro stays textured.

## 2026-12-17 (late): freeze on pause (Xbox), investigation

The street stage now matches a Flycast recording (no shadow under Sakura, no fog
in either). Pausing (Start) on the Xbox shows the ポーズ banner, then the game freezes.
The test host can't reach the stage within one run (the Sofdec opening movie is slow
there), so the Xbox build now reports hangs itself: `FreezeThread` (main.cpp) notices 3 s
without a render, samples PR, the guest call chain (Debug builds), registers, the
current Shinobi thread and activity counters (pad reads, vblank waits, TA blocks,
audio underruns), shows them on the status screen and writes `D:\freeze.txt`
(or `E:\`). Test host: `CCS_SPEED=<n>` scales the guest clock and vblank rate.

Cause found (from the Xbox freeze report): PR 8C055294 is the return from CRI's
stream-buffer error callback (SJRBF, error -3, `jsr @(40,r14)` at 8C055290) whose
default handler 8C054F06 is `bra .` - an endless loop. Pausing stops the ADX stream;
`mwRnaDiscardData` (8C054210) then calls two MWSND entries through the port at
RNA+56: vtable +88 (8C04A6CC, natively a stub returning 0) and +92 (8C04A76C, never
replaced: the original, built on Manatee's sound-RAM copies). Their results adjust
the stream buffers' read/write positions; wrong ones break the chunk check.
Both are native now (`n_mwSndPadToBlock`, `n_mwSndDiscardBlocks`): block = 0x100
bytes of sound RAM (128 samples at 16 bits); +88 returns the samples from pos to the
next block boundary and writes pos + that to *out; +92 returns n rounded down to
whole blocks. Both store their remainder at handle+68 like the originals.
The MWSND table through a handle (word 0 = 8C0F2D3C): +12 Close, +16 Play, +20 Stop,
+24 GetBufSmpl, +28 SetNumChan, +32 GetPlayPos, +36/+40 Sfreq, +44/+48 Bits,
+52/+56 Vol, +60/+64 Pan, +68/+72 ExPrm, +76 Trns, +80 Nop, +84 GetTrnsStat,
+88 PadToBlock, +92 DiscardBlocks (OpenPort is at -4).

Still to do (from the Flycast comparison): the SEGA licence screen before the notice
(drawn by IP.BIN's bootstrap on a real console, not by 1ST_READ), fades between screens,
and the frame rate (below 60 fps).

## 2026-12-18: fades (fog), background plane, the first-play warning

Pause works on the Xbox now (PadToBlock / DiscardBlocks).

Fades: the game fades with fog, not with a polygon. 8C02154E sets the fog colour
(FOG_COL_RAM <- FF000000) and 8C02156A fills all 128 FOG_TABLE entries with one
level (counter / 256) through KAMUI's fog-table call (8C0215AC); every polygon
uses table fog, so the whole screen blends toward black. `sdk/render.c` now does
PowerVR fog: TSP bits 22-23 (table / vertex / none / table 2), the table indexed by
a pseudo-log of FOG_DENSITY x w, entry high byte = amount, FOG_COL_RAM / FOG_COL_VERT.
The factor goes in the vertices' specular alpha (255 = none): D3D vertex fog on the
Xbox (FOGTABLEMODE NONE, FOGENABLE/FOGCOLOR per strip), blended in soft_raster.c.

Background plane (ISP_BACKGND_T 0x08C / ISP_BACKGND_D 0x088): decoded from the
parameter buffer (PARAM_BASE + tag x 4, 32-bit VRAM path; ISP/TSP, TSP, TCW, 3
vertices of x y z [u v] colour [offset], skip = extra words) and drawn first as a
full-screen quad, colour/UV interpolated from its 3 vertices, with its own fog.
Here it is plain black. Test host: CCS_TRACE_BG, CCS_TRACE_PVR (display registers).

The ちゅうい (health warning) screen before Tomoyo's notice: shown by 8C0BB5C4 only
when the play-log record's flag at +124 (game copy at 8C221D20) is 1. A console
with no record for the game: plInit fails, the game (8C09E734) retries and after 100
failures sets the flag in its copy, then the record is created from it; the game
clears the flag after showing the warning. Native plInit (`sdk/playlog.c`) now does
the same: no record -> fail 101 times (error 3), then create the record from
8C221D20. No flash persistence yet, so every boot is a first play (as on an emulator
with a fresh flash); once flash is saved it shows only the first time, as on hardware.

The SEGA licence screen in Flycast's recording comes from the BIOS / IP.BIN
bootstrap, not the game. Frame rate: still to do.

## 2026-12-18: frame rate

Profile (test host, gprof, 40 s through the warning and notice screens, render_build
every frame): 14.8 s of CPU, 13.9 s of it the game's idle loop (Shinobi's scheduler
switching between idle threads ~1.9 M times/s while it waits for the next vblank,
16 hardware-register writes per pass) and only 0.84 s of real work: game code 0.49 s,
renderer 0.17 s, runtime 0.13 s, TA 0.05 s, i.e. ~0.36 ms per frame here. The guest
side fits a 60 fps frame even at the Xbox's clock; the cost is on the D3D side:
one DrawPrimitiveUP and ~20 render-state calls per strip, ~900 strips per frame
(about 18,000 state calls), each a push-buffer method on the Xbox and one emulated
method in xemu.

main.cpp now caches render / texture-stage states and the bound texture (only
changes go to D3D) and draws consecutive strips with identical state as one
triangle list (`SameState`, `DrawBatch`; order kept for the sorted translucent list).
Measured on the test host's frames: 870 strips -> 43 draw calls (notice, title),
170 -> 2 (warning screen).
Test host: CCS_BUILD_EVERY=1 runs render_build every frame (the Xbox's per-frame
work); CCS_GPROF=1 exits normally at the time limit so gmon.out is written.

## 2026-12-22: saves

The xbased emulator runs the game at full speed after the draw batching (xemu's
slowness is its own).

Saves: a VMU is emulated at the Maple level in controller A's expansion slot 1
(`sdk/maple.c`), so the game's own backup library (Shinobi bu) runs unchanged and
keeps its file system on the card. The controller's address announces the sub-unit
(bit 0); the VMU answers DeviceInfo (storage | LCD | clock, "Visual Memory"),
GetMediaInfo (root 255, FAT 254, directory 253 x 13, 200 user blocks),
BlockRead (512 bytes), BlockWrite (4 phases of 128 bytes; LCD and clock writes are
acknowledged and ignored), GetLastError / SetCondition (ack), clock GetCondition.
A missing image starts as a freshly formatted card. The 128 KB image is stored after
~0.5 s without writes (one store per save, kinder to memory units).

Platform: `plat_save_load` / `plat_save_store` (platform.h). Xbox: one save game
"Save Data" (XCreateSaveGame) on the hard disk (U:), or on a memory unit if one is
plugged in at boot and B is pressed on the prompt (A or 5 s = hard disk); falls back
to the hard disk if the memory unit can't be used. Test host: files in
CCS_SAVE_DIR (default ./save), CCS_TRACE_SAVE.

First boot on the test host: the game asks to create a file on "port A, expansion
socket 1" (to become an Xbox wording later), writes CCS_TOMO.SYS (system data,
2 blocks) and ICONDATA_VMS; the "memory card needs 2 blocks" autosave warning is gone.
The play-log record is kept too (PLAYLOG.BIN, first-play flag stored cleared):
the ちゅうい warning shows on the first boot only.

## 2026-12-22: render to texture, Xbox wording, Xbox icons

Saving works on the Xbox (dashboard shows "CCS: Tomoyo's Video Plan / Save Data").

Best shot photo (result screen) showed cyan garbage: the game renders the photo
into a texture, which the renderer didn't support. KAMUI's render start
(8C035DD0-8C035DFE) sets FB_W_CTRL / FB_W_LINESTRIDE / FB_X/Y_CLIP and FB_W_SOF1
from the surface descriptor (+28); a texture target has bit 24 set (64-bit area).
`render_rtt` / `render_rtt_store` (sdk/render.c): the back-end draws the frame
without presenting it (Xbox: back buffer, BlockUntilIdle, LockRect; test host:
soft_raster's framebuffer), reads the clip rectangle back, and it is converted to
the FB_W_CTRL pixel format (0555/565/4444/1555/888/0888/8888) and written to VRAM
at FB_W_SOF1 with the line stride; `sh4_vram_written` marks the pages so the texture
cache re-decodes. The Xbox back buffer is now A8R8G8B8 (alpha for RTT and for
destination-alpha blends). Not reached on the test host (result screen too deep);
no RTT in the first 100 s of normal play.

Dreamcast -> Xbox wording (translation/xbox_terms.tsv -> tools/make_xbox_text.py ->
sdk/xbox_text.c, Shift-JIS byte strings of the terms only): ポートＡのかくちょう
ソケット１ / ポートＡ・ソケット１ / メモリーカード -> ハードディスク (default) or
コントローラ１のメモリユニット / メモリユニット (memory unit chosen at boot);
ビジュアルメモリ -> メモリユニット; ポートＡ/Ｂからコントローラ -> コントローラ１/２.
Patching the stored strings failed: many messages are copied to the stack and the
game writes the port letter / socket digit into fixed byte offsets of the copy
(e.g. 8C097656: +7 = 0x60 + port, +29 = 0x50 + socket), so shifted text got
overwritten. The wording is now applied at draw time: the game's text function
8C08D460 (string r4, x fr4, y fr5; 163 call sites) is hooked - recomp.py
`--hooks symbols/hooks.tsv` emits the body as f_X_orig and f_X calls the hook -
and `h_text_draw` (sdk/xbox_text_apply.c) draws a rewritten copy kept in guest RAM
(16 x 512-byte slots at 8C009000, IP.BIN's bootstrap area). The same hook is the
natural place for the English translation (no length limits).
Verified on the test host: 「ハードディスクに／ファイルをさくせいします。」 and
「コントローラ１のメモリユニットに／…」 (CCS_SAVE_MU=1).

Xbox replacement files: D:\data\xbox (same layout as the disc) is tried before
D:\data\disc (test host: CCS_XBOX_DIR). Media/data/xbox/COMMON/PAD.PVR (black Duke)
and VM.PVR (Memory Unit) from tools/art/make_pad_duke.py / make_vm_mu.py, same sizes
as the originals. Neither is loaded in the normal flow up to the story intro (they
belong to the memory-card screens).
Open: the ＶＭゲーム mode (VMU mini-game download, VMS_GAME) has no Xbox meaning.

## English text, second text routine, memory card select screen

- English (console language not Japanese; Japanese restores the original text): the
  hooks on both text routines (8C08D460 and 8C08DB98, which draws menu items) look up
  the line in translation/strings_en.tsv. Lines the game rewrites at run time match with
  their digits/port letters normalised (`#` = the game's digits, `&` = port letter as
  1-4); printf lines and `+addr` pieces ("%s" + text) are templates whose fields are
  translated in turn (`%1`-`%9`). `$1`/`$2`/`$3` = the save device (`$3` never wraps).
- PVM texture splice accepts a replacement whose PVRT size is up to the disc copy's
  (the disc entries carry 16 bytes of padding), so PAD.PVR / VM.PVR now apply.
- Memory card select (ホームシアター etc., 8C092734): 4 ports x 2 VMUs become one Xbox
  console icon (tools/art/make_pad_console.py, drawn in the sprites' flat style) over one
  slot, centred, labelled with the save device; the highlight boxes (8C08C1B4) move with
  them and the cursor stays on the one slot (sdk/xbox_menu.c).
- English layout: a translation never gets more lines than the Japanese it replaces;
  it may be up to 1.2x the widest Japanese line, is re-wrapped when that fits, and a
  line that still doesn't fit is condensed horizontally (down to 60%).
  tools/check_fit_en.py lists lines that need more room than their Japanese.
- Story typewriter (8C08D824, stage intros): the original runs with its glyphs
  suppressed (counted by the sprite hook) and the same fraction of the English is drawn.
- Freeze loading RESULT\RESULT.PVM (Kero's room, before/after stages): KAMUI2 uploads
  those textures by PVR DMA and its queue (8C16FE40, processed by 8C02F5E0) waits for
  event 0x11 = SB_ISTNRM bit 11, "end of PVR DMA" (ack table 8C0F2A10). The runtime
  raised bit 6 (YUV converter end, event 0x13) instead, so the queue waited forever
  (freeze screen `Q 30 5`, 8C028E4C polling 8C034420). Now bit 11 (runtime/sh4rt.c).
- Freeze screen: own screen, 3 registers a row, KAMUI2 queue state (`REQ`, `Q`).
- The actual Stage 2 / Kero's room freeze: the stuck queue entry was a channel-2 DMA of
  TA data waiting for "ch2 DMA end" (got) and "opaque list end" (W80008001). The data
  was an empty list: an end-of-list word with no global parameter before it, for which
  sdk/ta.c raised no interrupt. Holly takes the list type from the end-of-list word
  itself (as Flycast does), so sdk/ta.c now does the same.
- Dispatch miss 8C065F16 before the bonus mini-game: CRI/Manatee's 8C066718 calls 8C065F14
  two bytes in (past its "mov.l @(..),r4") with its own r4. Added to symbols/manual.tsv;
  a scan of every code-address literal found no other mid-function target.
- English font: ASCII 't'-'~' moved from the first katakana cells to full-width Ａ-Ｋ, so
  all katakana stays intact (the video label keyboard is half-width katakana).
- Result lines "<ordinal>めの<item><ending>" ("%~" template + "~" ending pieces in
  strings_en.tsv) and "%s%s" joins (Kero line + results line, split where both halves
  translate). Test host: CCS_TEST_TR=<sjis hex,...> prints the English for each line.
- YUV converter (TA path 10800000-10FFFFFF, runtime/sh4rt.c): Sofdec movies (opening
  DC_SAKURA_001.M1V, ending ENDING_MASTER_00.M1V) send YUV420/422 macroblocks there;
  they're converted into the YUV422 texture at TA_YUV_TEX_BASE (frame size from
  TA_YUV_TEX_CTRL, TA_YUV_TEX_CNT counted) and "YUV end" (bit 6) is raised after the
  last block, as in Flycast. Before, the first write stopped the game ("write
  B0800000"). Verified with the opening movie on the test host.
- Kero-chan DX mini-game: releasing the store-queue MMU mappings (8C049706) calls
  8C048CA2, which clears entries through the UTLB arrays (F6000000/F7000000): now native
  n_sy_mmu_unmap (runtime: sh4_tlb_remove). The cache/TLB arrays F0000000-F7FFFFFF read
  as 0 and ignore writes (cache flushes elsewhere in Shinobi and CRI).
- Video Swap dispatch miss 8C0B75E0: a function reached only through a pointer table.
  A scan of the data for code addresses found 15 such functions; all are in
  symbols/manual.tsv now.
- Snack Hunter Kero-chan DX: gdFs driver slot +120 (gdFsEntryErrFuncAll, original
  8C038F00) registers an error callback; native reads never fail, so it's accepted and
  never called. Slots +28/+80 (set/get the driver error) added too. Still reporting:
  +20, +32, +52, +56, +60, +68, +72, +84, +88, +96-+116 (disc-level operations not
  used so far). +92 (a drive command, Snack Hunter) returns success.
- Snack Hunter: its own font PAZZUL_DATA\M_FONT.PVR (same layout as the main one) now has
  the English copy too (make_font_en.py writes both). Exiting it read VRAM through the
  area-1 mirror 06xxxxxx; vram_off maps 06/07 onto 04/05.
- After Snack Hunter ("no autosave memory card", then black): exiting re-creates the
  backup library's per-drive tasks (8C07C430 -> 8C07A6A4) in the same jmp_bufs, filled
  in by hand. sdk/crt.c's longjmp still found the old task's fiber for those buffers
  and resumed it, so the drive tasks never ran and the memory unit was never mounted
  again. setjmp now records the sp/pr it stored; a buffer holding something else was
  set up again and gets a new fiber.
- Test host additions: CCS_DUMP=addr,len,sec,... (memory dumps), CCS_UNLOCK=1 (unlock
  flags), CCS_TRACE_TEXT, CCS_TRACE_VMU, CCS_TRACE_MAPLE_ALL. tests/user_save/ (a
  tester's save, gitignored) reproduces late-game screens: copy it to the run's save/.
- Fibers given back: a guest task or thread set up again in the same buffer gets a new
  fiber, and the old one is deleted (plat_fiber_delete) unless a jmp_buf or thread
  still refers to it. Each Xbox fiber has a 256 KB stack; a failed CreateFiber now stops
  with a report instead of crashing the whole title.
- Freeze screen also covers a black screen with the game still running: frames with
  nothing in them for 8 s show the report headed "BLACK: empty frames for 8 s".
- Out of memory on a 64 MB Xbox (CreateFiber failed with 10 fibers live, entering Snack
  Hunter): the TA/renderer frame buffers were sized for 98304 vertices / 24576 strips
  (~7.6 MB) where the busiest frames have ~4500 / 900; now 32768 / 8192 / 2048 modifier
  triangles (~2.3 MB). The texture budget is 10 MB (was 12). A failed CreateFiber first
  gives back cached textures (render_trim) and retries; the stop screen and the status
  row show free memory (FREE nK).
- Textures with Japanese text (English mode): tools/art/make_tex_en.py <disc dir> rebuilds
  them from the extracted disc into Media/data/xbox/en/ (same size and format; derived
  from the game's art, so gitignored) - title logo (art/reference/ccs_logo_en.png) and
  subtitle, "press START" bubble, notice header, stage title cards (STAGE_TITLE and the
  VQ INTRO/STAGEn), the filming HUD label pills in all 8 stage sets, playback labels,
  REC, "Snow bunny", "Leave it to Kero-chan!". tools/art/pvrtex.py reads/writes PVRs
  (rectangle, twiddled, mipmapped, VQ re-matched to the original codebook).
- Speed (xemu showed 11-19 fps in the stages). xemu's processor emulation is very slow at x87 floating point,
  which MSVC emits for nearly all plain C float code even with /arch:SSE, so everything hot is written with SSE
  intrinsics (SSE1 only: Pentium III). Taken over from the Triggerheart port:
  - runtime/sh4rt.[ch]: SSE float helpers, one comparison per memory access, fast paths for store queues, the
    interrupt check every 64 entries; the recompiler (fix_fpu, fschg tracking) fixes the FPU mode at compile time.
  - sdk/idle.c: while the game waits for a frame (8C028C3E calls 8C034AE0 in a loop) the thread rests (plat_idle).
  - sdk/njfast.c: Ninja's vertex loops in SSE, writing straight to the TA lists: 8C01D8A8 (transform and light),
    8C01DAA4 (the same for vertices shared by bones), 8C016460 (strips without the triangles facing away),
    8C023FEC (points). Compared with the recompiled originals during play over 58 million vertices: identical but
    for rounding, and for points almost exactly at the camera.
  - sdk/render.c: textures decoded through tables to 16 bit, off-screen strips dropped, strips with the same state
    grouped (translucent ones only where they don't overlap). 367 frames drawn with and without the grouping: no
    colour differs by more than 1.
  - main.cpp: all vertices of a frame are copied to a vertex buffer before its first draw, then indexed triangle
    lists only (each primitive type is another shader set in xemu). Textures are swizzled in 8x8 blocks.
  - Back + Y: speed readout (GAME, BUILD, DRAW, IDLE, SHOW in milliseconds); Back + X with it on leaves things out.
  In a 32-bit x87 build of the test host under QEMU, a frame of the street stage went from about 50 ms to 18 ms,
  waiting included. The filming stages run at 30 frames a second by the game's own choice, everything else at 60.
- Test host: CCS_FRAME_TIMES=1 with CCS_BUILD_EVERY=1 prints each frame's times; CCS_MERGE_COMPARE=1 /
  CCS_CLIP_COMPARE=1 draw each snapshot also without grouping / clipping and count differing pixels.
