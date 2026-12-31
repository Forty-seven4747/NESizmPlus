# NESizm+ v1.47

Unofficial fork of NESizm by tswilliamson, for Casio Prizm calculators (FX-CG10, FX-CG20, FX-CG50, Graph 90+ E). Not affiliated with the original author. Released under the MIT license; see `LICENSE`.

## Install

Copy `NESizm+.g3a` to the calculator's storage (use `NESizm+_cg10.g3a` on the FX-CG10). `.nes` ROMs can live in any directory, including subdirectories. NES 2.0 headers, 8 KB RAM banks and 512-byte trainers are handled.

## Controls

Arrows navigate, SHIFT or ENTER selects, ALPHA backs out. MENU exits a game to the settings screen; MENU again returns to the OS.

Default keys (remappable in Settings > Controls):

- Dpad: Dpad, A: SHIFT, B: OPTN, Select: F5, Start: F6
- Save State: X, Load State: ->, Fast Forward: ^ (opens a temporary speed prompt)
- Screenshot: F1, Reset Cart: AC/On

Pressing Fast Forward opens the custom speed prompt. The entered speed applies only until the game is exited and does not change the Speed setting.

The main menu lists the five most recently played ROMs. Selecting the ROM of the paused game resumes it; selecting another recent ROM loads it from the start.

## Saves

- Ten save slots per ROM (0-9). Slot 0 uses `.fcs`, slots 1-9 use `.fc1`-`.fc9`. Thumbnails go to `\NZMPL\<rom name>.pht` / `.ph1`-`.ph9`.
- In the slot menu, DEL deletes the selected slot after confirmation. Saving to a used slot asks before overwriting.
- New saves store their date and time in the thumbnail header and show it under the slot as `MM/DD HH:MM`; older thumbnails have no timestamp.
- Screenshots (F1) save a BMP of the screen to `\NZMPL`.
- Battery backed RAM is written to a `.sav` next to the ROM (up to eight 8 KB banks; Bandai 16/159 use a 256-byte EEPROM `.sav`).
- Save states are mostly compatible with FCEUX when compression is disabled there.

## Mappers

MMC1/2/3/4/6, CNROM, NROM, UNROM, AxROM, GxROM, BNROM, Color Dreams, NINA-03/06, Camerica, Sunsoft 3/4/5, RAMBO-1, JF-11/14, VRC1, VRC2/VRC4 (21/22/23/25), VRC3, VRC6 (24/26), MMC5, Bandai FCG (16/159), CNROM with protection (185), Nanjing 163, MMC3 multicarts (37/44/45/47/49/52, 15, 59).

Known limitations: VRC6/VRC2-4/MMC5 expansion audio is silent; MMC5 vertical split uses CL-mode fine scroll; VRC6/VRC2-4 IRQs are scanline-accurate; Bandai EEPROM has no analog timing; Standard mode rendering is scanline based, not cycle-exact (Settings > System > Accuracy > Full switches to a cycle-stepped CPU and dot-stepped PPU core, much slower and without save states). The added mappers were checked with a host-side probe, not yet game by game on a calculator.

## Building

Needs a Prizm SDK. Set `FXCGSDK` and run `make.exe CONFIG=DeviceRelease` or `make-DeviceRelease.bat`.

## License

MIT, original Copyright (c) 2017 tswilliamson. The added mappers were written from the NESdev wiki hardware documentation. Thanks to the NESdev wiki and the FCEUX team for debugging tools.
