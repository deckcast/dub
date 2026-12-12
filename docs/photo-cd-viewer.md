# CD-i Photo CD viewer

Dub puts an original CD-i program on each new Photo CD. A CD-i player starts the program, and the program shows the pictures of the disc as a slideshow. Dub does not use code or files from Philips, Kodak or Microware.

## How a CD-i player finds the viewer

- The volume is a CD-i Bridge volume: ISO 9660 with the CD-ROM XA marks, and the system identifier `CD-RTOS CD-BRIDGE`.
- The application identifier of the volume (offset 574 of the primary volume descriptor) is `CDI/CDI_DCPC.APP`. The player loads the program at this path and starts it.
- `CDI_DCPC.APP` is an OS-9/68000 program module with the name `cdi_dcpc`. Core makes the module (`dc::formats::make_os9_program`).

The cdi-sdk project (clang-retro) uses the same method for its Bridge discs, and tests it in MAME.

## Files in the CDI folder

| File | Contents |
| --- | --- |
| `CDI_DCPC.APP` | The viewer program |
| `PICTURES.DAT` | The index: 16 bytes (see below) |
| `P0001.DYV`, `P0002.DYV`, ... | One file for each picture, in the order of the disc |

`PICTURES.DAT` has these fields. All numbers are big-endian.

| Offset | Size | Contents |
| --- | --- | --- |
| 0 | 4 | `DCPV` |
| 4 | 2 | The version: 1 |
| 6 | 2 | The number of pictures |
| 8 | 2 | The hold time of each picture in seconds. 0: the next picture comes only after a click |
| 10 | 6 | Zero |

Each picture file has 108 360 bytes:

1. The DYUV pixels: 280 lines of 384 bytes.
2. The start values of each line: 280 groups of 3 bytes (Y, U and V).

Dub scales each picture to fit 384 x 240 pixels and puts it in the middle of a black 384 x 280 picture. Then the DYUV encoder of core codes it (`dc::formats::encode_dyuv`). An Image Pac source gives its Base picture, turned upright.

## What the viewer does

1. It opens `/vid` and `/ptr`, and reads `/cd/CDI/PICTURES.DAT`. If a name does not open, it tries the name again with `;1`.
2. It makes two DYUV drawmaps of 280 lines in plane A, and the display tables. If the player refuses 280 lines, it uses 240 lines and shows the lines 20 to 259 of each picture. Plane B is off.
3. It reads the next picture into the hidden drawmap. Then it fades to black, writes the line table of the new picture, and fades in (0.3 s each).
4. A click on the left third of the screen shows the previous picture. A click on the other part shows the next picture. After the last picture, the first picture comes again. If the index gives a hold time, the next picture comes after that time.

The exit status tells why the viewer stopped: $101 means that `/vid` did not open, $103 that the index is missing, $104 that the index is not correct, $105 to $107 that the display tables were refused, and $108 that no picture can be read. The player then shows its own menu.

The system calls and the display instructions are the ones in the clean-room description `dub/clean-room/cdi-format.md` (sections 15 and 16).

## Source and build

The source is in `player/photocd`: `viewer.c` and `start.s` (the entry point). The system call gate and the 32-bit arithmetic (`os9gate.s`), `os9.h` and the build helper `build68k.py` are in `player/common`, together with the [VCD player](vcd-cdi-player.md). The program has no writable static data, because a module is read-only.

1. Install the 68000 cross compiler (`gcc-m68k-linux-gnu` on Ubuntu).
2. Run `python3 -I player/photocd/build.py`. The script writes `libs/engine/src/photo_cd_viewer_code.inc`.
3. Commit the new include file. A normal Dub build uses the committed file and does not need the cross compiler.

The CI job **CD-i programs** builds the program again and stops when the include file is different. Then it runs `player/photocd/smoke_test.py`. This test runs the viewer on an emulated 68000 (Unicorn) with a small fake of the system calls. It checks the order of the pictures, the clicks, the line tables, the 240-line fallback and the exit status. It does not show that a real player shows the pictures.

## Test on a CD-i player

The viewer was not tested on a CD-i player or with player firmware yet. To test it:

1. Make a Photo CD with Dub (`deckcast-dub-cli photocd-make PICTURES --out DISCS`).
2. Make a CHD file from the CUE sheet with `chdman createcd`.
3. Start MAME with the `cdimono1` machine, your own player firmware and the CHD file.
4. Select the disc on the player menu. The first picture shows after a short time.

The tools of cdi-sdk (`tools/cdi-mame-run.py`) can start MAME in the same way. Do not commit firmware or disc images with firmware.
