# arqSAT open BIOS

This directory builds a replacement Saturn BIOS from source: a 512 KiB ROM that the emulated SH-2s
run, as they would the console's. It is GPL-2.0-or-later. The table of functions games call and the
state the machine is left in follow arqSAT's built-in BIOS (`src/hlebios.c`), which is based on the
emulated BIOS of Yabause and Kronos. The intro's lettering is Chakra Petch (OFL-1.1); its sound and
reverb are generated.

`NOTICE` contains the third-party notices and is embedded in the ROM, so a core containing the BIOS
also contains them. The project license is in `../LICENSE`. Keep both files with source
distributions.

No commercial BIOS is an input to this build. The console's BIOS was used only from outside, to
compare the pictures games show and the memory and registers they find after it. This is a description of how the
code was written. It is not a legal certification of clean-room development.

## Build

```sh
./bios/build.sh
```

This needs `sh-elf-gcc` on the PATH (Debian and Ubuntu package `gcc-sh-elf`), or `CROSS=prefix`. It
builds `arqsat-bios.bin` and regenerates `src/bios-image.c`, which the core is built with. Both
generated files must accompany BIOS source changes. `intro/make.py` regenerates `intro/data.h` and
`shell-font.py` regenerates `shell-font.h`; both need Pillow and the arqulators submodule.

## What it does

- Starts both SH-2s, plays the intro, checks the disc and boots it: IP.BIN, then the first file of
  the root directory. The slave SH-2 checks and loads the disc while the intro plays.
- Provides the functions at `0x06000200`: interrupt vectors and masks, semaphores, the clock
  change, and the backup library for the console's memory and a cartridge's.
- Leaves the SH-2s' on-chip registers, the sound chip, both video chips and the CD block as a game
  expects to find them.
- With no game disc, shows the saves in the console's memory and a cartridge's, which can be copied
  across, deleted or formatted, and plays a CD's music. L and R change pages; Start boots a game
  disc.

The long at `0x20` in the ROM holds settings an emulator may change. Bit 0 set skips the intro; the
core's Fast Boot option sets it.

## Layout

| File | Part |
| --- | --- |
| `start.S` | Reset, interrupt entry, the jump into a game |
| `kernel.c` | The work RAM a game finds and the function table |
| `boot.c` | Power-on and booting a disc |
| `cd.c` | The CD block through its commands |
| `bup.c` | The backup library |
| `intro.c`, `intro/` | The intro and its generated pictures, waves and reverb program |
| `shell.c`, `shell-font.py` | The saves and music screen, and its generated letters |
