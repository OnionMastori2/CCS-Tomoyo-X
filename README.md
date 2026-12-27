# CCS-Tomoyo-X

A work-in-progress static recompilation of **Cardcaptor Sakura: Tomoyo no Video Daisakusen** (Dreamcast, JP HDR-0115) for the original Xbox, with a built-in English translation.

It is not an emulator. The game's SH-4 code is translated ahead of time into C and built with Team-Resurgent's RXDK, and the Dreamcast SDK layer the game calls into (Shinobi, Ninja, KAMUI, the sound driver) runs natively on the Xbox. No PowerVR, AICA or ARM7 is emulated: the game's polygon lists are drawn with Direct3D, and its sound and file calls are handled natively. It targets a stock 64 MB console.

## Current status

- Tested in the xemu and xbased emulators with 64 MiB of guest RAM: boot, title screen, story mode through stage 3, the bonus mini-game, Snack Hunter Kero-chan DX, Video Swap, saving and the ending movie, with sound.
- Not yet tested on a physical Xbox.
- There is no playable Xbox release or installation package yet.

## Features

- English translation, on when the Xbox language is set to anything but Japanese; Japanese restores the original text. Text baked into the game's pictures (title logo, stage titles, filming HUD) is replaced too.
- Saves go to the hard disk (default) or a memory unit; Dreamcast references (VMU, controller ports) are changed to Xbox ones.
- Runs at the game's own rates: 60 frames a second in menus and cutscenes, 30 in the filming stages. In xemu, choose the **Vulkan** renderer (Settings > Display); OpenGL can be much slower. Back + Y shows a speed readout.

## Build and data preparation

You need your own Dreamcast disc dump (.gdi) of the game, Visual Studio with Team-Resurgent's RXDK, and Python 3 with Pillow, NumPy and OpenCV.

1. Extract the disc: `python tools/extract_disc.py <track03.bin> Media/data/disc --all` (see `Media/data/README.txt`).
2. Recompile the game code into `generated/`:
   `python tools/recomp/recomp.py Media/data/disc/1ST_READ.BIN generated --symbols symbols/sdk_symbols.tsv --natives symbols/native.tsv --entries symbols/manual.tsv --hooks symbols/hooks.tsv`
3. Build the English textures from your disc: `python tools/art/make_tex_en.py Media/data/disc --font <MPLUSRounded1c-ExtraBold.ttf>` ([M PLUS Rounded 1c](https://fonts.google.com/specimen/M+PLUS+Rounded+1c)).
4. Open `CCSTNVDXbox.slnx` in Visual Studio and build. Copy the output and the `Media` folder to the Xbox, or build the disc image.

How it works is documented in `docs/`: `design.md` (the original plan; code cites it as "README §N"), `recompiler.md` and `native-coverage.md`.

## Game data

No game data is included. The extracted disc, the recompiled C code and the textures rebuilt from the game's art are all generated locally from your own copy and are gitignored. Do not commit or redistribute extracted game data, recompiled code, disc images or Xbox firmware.

## Disclaimer

This is vibecoded: AI coding agents (Claude) wrote practically all of it; the author steered, play-tested it and made the calls. Expect AI-written code: verbose, uneven, sometimes over-engineered. The testing is the part to trust: recorded input tapes replay the game frame for frame and every change had to keep them identical, alongside picture comparisons with the Dreamcast version and play-testing in Xbox emulators.

## Credits

- SEGA, ROSSO, CLAMP, Kodansha and NEP21, for the original game.
- [Team-Resurgent](https://github.com/Team-Resurgent) for RXDK; [xemu](https://github.com/xemu-project/xemu) and xbased for testing.
- The M PLUS fonts project, for the M PLUS Rounded 1c typeface used in the English textures.

This is an unofficial fan project and is not endorsed by the game's publishers or rights holders.
