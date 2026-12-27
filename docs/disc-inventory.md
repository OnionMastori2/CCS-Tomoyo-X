# Disc inventory: HDR-0115 V1.001

Produced from `tools/extract_disc.py <track03.bin> --list` on 2026-12-17. See README §3.

## Tracks (.gdi)
```
3
1 0 4 2352 track01.bin 0
2 3472 0 2352 track02.raw 0
3 45000 4 2352 track03.bin 0

```
track03 (high-density area) starts at LBA 45000; all game files live there. 2,796 files.

## Directories

| Directory | Files | MB |
|---|---:|---:|
| (root) | 10 | 4.6 |
| COMMON | 14 | 2.6 |
| DPETC | 9 | 2.2 |
| DPFONT | 4 | 3.8 |
| DPMODEL2 | 49 | 0.4 |
| DPSS | 11 | 0.0 |
| DPTEX | 25 | 1.4 |
| DPWWW | 74 | 1.8 |
| GAMEOVER | 19 | 1.0 |
| INTRO | 234 | 14.9 |
| LABO1 | 6 | 0.2 |
| LCD | 4 | 0.0 |
| LOGO | 4 | 4.5 |
| MAIN_TITLE | 32 | 3.9 |
| MOVIE | 3 | 73.1 |
| MOVIE_MODE | 16 | 0.5 |
| NOTICE | 19 | 1.2 |
| PAZZUL_DATA | 64 | 34.1 |
| RESULT | 95 | 2.4 |
| SOUND | 11 | 91.7 |
| STAGE1_1 | 121 | 8.4 |
| STAGE1_2 | 136 | 11.5 |
| STAGE1_ED | 227 | 11.7 |
| STAGE1_OP | 63 | 3.4 |
| STAGE3_1 | 125 | 7.5 |
| STAGE3_2 | 112 | 7.7 |
| STAGE3_ED | 250 | 13.7 |
| STAGE3_OP | 144 | 8.3 |
| STAGE4_1 | 58 | 5.8 |
| STAGE4_2 | 105 | 5.4 |
| STAGE4_ED | 219 | 12.6 |
| STAGE4_OP | 72 | 4.1 |
| STAGES_1 | 133 | 6.0 |
| STAGES_2 | 98 | 5.5 |
| STAGES_ED | 101 | 7.2 |
| STAGES_OP | 93 | 4.5 |
| STAGE_TITLE | 13 | 0.8 |
| THEATER | 18 | 0.3 |
| VMS_GAME | 6 | 0.0 |

## File types

| Ext | Count |
|---|---:|
| PVR | 1479 |
| NJ | 459 |
| NJM | 446 |
| NSC | 92 |
| NJC | 91 |
| JPG | 68 |
| ADX | 44 |
| PVM | 26 |
| TXT | 21 |
| BIN | 16 |
| GIF | 15 |
| ACX | 10 |
| PVP | 7 |
| DPS | 6 |
| DAT | 4 |
| M1V | 3 |
| DRV | 3 |
| INI | 2 |
| HTML | 2 |
| MLT | 1 |
| AFS | 1 |

## Executables and drivers

| File | Size | What it is | Port? |
|---|---:|---|---|
| `IP.BIN` | 32,768 | Boot header + bootstrap | No (header info only) |
| `1ST_READ.BIN` | 1,027,164 | The game (SH-4, base 0x8C010000) | **Yes, recompile** |
| `2_DP.BIN` | 3,480,282 | Dream Passport 3 browser (SH-4) | No (§2, §5.7) |
| `SG_DPLDR.BIN` / `MAIGO.BIN` | 14,856 each | DP loader (identical size, probably the same loader) | No |
| `MANATEE.DRV` (root, `PAZZUL_DATA/`, `DPETC/`) | 36,960 / 36,768 | ARM7 sound driver | No (native `sd*` API, §5.5) |
| `VMS_GAME/*.BIN` | 4–12 KB | VMU mini-games (LC86K) | No (§2) |
| `LCD/*.BIN`, `PAZZUL_DATA/LCDTITLE.BIN` | 384 | VMU LCD images (48×32 1bpp) | Optional (§5.6) |

## Library version strings in 1ST_READ.BIN

```
Shinobi Ver 2.21 Build:Oct 13 2000 13:49:26
Ninja2 Ver 2.01.010 Build:Oct 10 2000 11:51:20
KAMUI2 Copyright (C) NEC Corporation 1999
KAMUI-Darkness Copyright (C) NEC Corporation 1999
ADXT Ver.5.94 Build:Oct 11 2000 21:38:40
ADXF Ver.5.78 Build:Oct 11 2000 20:37:39
ADXENC Ver.1.00 Build:Oct 11 2000 21:38:50
SJ Ver.5.53 Build:Feb 25 2000 10:11:30
SFA Ver.5.94 Build:Oct 11 2000 21:38:45
CRI SFD  Ver.1.52 Build:Oct 05 2000 20:30:41   (MPV/MPS 1.52)
CRI SFH  Ver.1.07 Build:Apr 14 2000 19:47:19
CRI DCT Ver.1.19 Build:Apr 14 2000 19:45:32
CRI LSC Ver 1.10 Build:Jul 12 2000 15:40:17
```

Other notable strings: `DP3Reboot`, `CCS_TOMOYO_DP3C`, `BUPFILE_CRC`,
`OKU%02d.adx`, `MANATEE.DRV`, GDFS error strings, the VMU game file names.

## Rough code size

| File | `sts.l pr,@-r15` | `rts` |
|---|---:|---:|
| 1ST_READ.BIN | 2,877 | 6,044 |
| 2_DP.BIN | 8,761 | 15,265 |

(These are raw opcode counts that include false positives in data, so treat them only as a scale.)

## Text

The stage `.TXT` files are Shift-JIS asset lists (a scene label, then
`.nj`/`.njm`/`.pvr` names), not dialogue. No meaningful runs of Shift-JIS text
were found in `1ST_READ.BIN`. See README §7.
