# CD-i Video CD player

Dub can put an original CD-i program in the `CDI` folder of a Video CD. A CD-i player with the Digital Video Cartridge starts the program, and the program plays the MPEG tracks and the menus (playback control) of the disc. Dub does not use code or files from Philips or Microware. The standard CD-i program of Video CD discs is Philips code, and Dub does not ship it.

Super Video CD discs get no CD-i program, because the cartridge cannot decode MPEG-2.

**Status.** The program and the engine functions that make the `CDI` folder are complete. Dub cannot make Video CDs yet (roadmap milestone 9, step 4). When it can, the authoring puts this folder on each Video CD. The program was not tested on a CD-i player or with player firmware yet (see [Test on a CD-i player](#test-on-a-cd-i-player)).

## How a CD-i player finds the program

- The volume is a CD-i Bridge volume: ISO 9660 with the CD-ROM XA marks, and the system identifier `CD-RTOS CD-BRIDGE`.
- The application identifier of the volume (offset 574 of the primary volume descriptor) is `CDI/CDI_DCVC.APP`. The player loads the program at this path and starts it.
- `CDI_DCVC.APP` is an OS-9/68000 program module with the name `cdi_dcvc`. Core makes the module (`dc::formats::make_os9_program`).

This is the same method as the [Photo CD viewer](photo-cd-viewer.md).

## Files in the CDI folder

| File | Contents |
| --- | --- |
| `CDI_DCVC.APP` | The player program |
| `VCDPLAY.DAT` | The play index (see below) |

The engine function `dc::dub::vcd_cdi_folder` gives the two files from a `VcdCdiPlan` (`deckcast/dub/vcd_cdi.hpp`). The authoring makes the plan from its tracks, entries and lists. The player does not read `INFO.VCD`, `ENTRIES.VCD` or `PSD.VCD`. Thus the player does not need a parser for these files, and the engine checks all the links before the disc is made.

## The play index

All numbers are big-endian. The file has a header, the items, the lists and the references, in this sequence. The player reads at most 32 768 bytes.

### Header (16 bytes)

| Offset | Size | Contents |
| --- | --- | --- |
| 0 | 4 | `DCVC` |
| 4 | 2 | The version: 1 |
| 6 | 2 | The number of items (1 or more) |
| 8 | 2 | The number of lists |
| 10 | 2 | The first list. $FFFF: no playback control (see [Without playback control](#without-playback-control)) |
| 12 | 2 | The number of references |
| 14 | 2 | The video standard: 0 NTSC (352 x 240), 1 PAL (352 x 288) |

### Item (40 bytes)

An item is a part of an MPEG file that the player can play: a track, a part of a track from an entry point, or a segment (for example a menu picture).

| Offset | Size | Contents |
| --- | --- | --- |
| 0 | 24 | The path of the file from the root, without the version, with zero bytes after it. For example `MPEGAV/AVSEQ01.DAT` |
| 24 | 4 | The first sector to play, from the start of the file |
| 28 | 4 | The number of sectors to play. 0: to the end of the file |
| 32 | 1 | The channel of the video sectors (0 to 31). $FF: none |
| 33 | 1 | The channel of the audio sectors (0 to 31). $FF: none |
| 34 | 1 | The kind: 0 motion video, 1 still picture |
| 35 | 1 | Zero |
| 36 | 2 | The track number that the player shows. 0: none |
| 38 | 2 | Zero |

### List (24 bytes)

The links are list numbers from 0. $FFFF means "no list".

| Offset | Size | Contents |
| --- | --- | --- |
| 0 | 1 | The kind: 1 play list, 2 selection list, 3 end list |
| 1 | 1 | The number of references of the list |
| 2 | 2 | The list for the "previous" key |
| 4 | 2 | The list for the "next" key. A play list also goes to this list after its last item |
| 6 | 2 | The list for the "return" key |
| 8 | 2 | The list for the "default" key |
| 10 | 2 | The list after the wait time of a selection list (timeout) |
| 12 | 2 | Play list: the wait in seconds after the last item. Selection list: the time in seconds before the timeout. $FFFF: no limit |
| 14 | 2 | Selection list: the number of the first selection |
| 16 | 2 | Selection list: the item that it shows (the background). $FFFF: none |
| 18 | 2 | The number of the first reference of the list |
| 20 | 4 | Zero |

### References

After the lists, each reference is a 16-bit number. A play list refers to items, which play in sequence. A selection list refers to lists: the first reference is the list for the first selection, and so on.

## What the player does

1. It opens `/vid` and `/ptr`, and reads `/cd/CDI/VCDPLAY.DAT`. If a name does not open, it tries the name again with `;1`.
2. It makes plane A a CLUT7 plane of 280 lines (240 lines if the player refuses 280). Colour 0 is the colour key, so the MPEG picture of the cartridge shows through the plane. The player writes its text in plane A.
3. It puts its line-A handler at the vector $28 and finds the cartridge. If there is no cartridge, it shows "Insert the Digital Video cartridge" for 5 seconds and stops.
4. It plays the lists from the first list, or the tracks one after the other.
5. At the end, it puts the old line-A vector back.

### Play of an item

1. The player opens the file of the item and goes to its first sector (`I$Seek` to sector × 2048).
2. It starts the play with `I$SetStt` `SS_Play`. The play control block (PCB) asks for the video channel and the audio channel of the item. Video sectors go to the video list, audio sectors to the audio list and other sectors to the data list. Each list is a ring of play control list (PCL) cells, one sector each: 32 for video, 16 for audio and 16 for data. `PCB_AChan` is 0, thus no sector goes to the ADPCM decoder.
3. In each clock tick, the player gives the filled cells to the cartridge by DMA channel 1 of the 68070, in supervisor mode (the line-A handler). Before each pack, the player reads the video decoder status at $E0405E. Bit 13 ($2000) set means that the decoder can take more data. A pack of an audio stream ($C0 to $DF) goes to the audio decoder. All other packs go to the video decoder. The video decoder takes only one video stream. When a pack of another video stream comes (a still picture is on stream $E1 or $E2), the player writes the stream number to $E040C4 first. Sectors that are not MPEG packs (empty sectors) are dropped. The rings are taken in turn.
4. When the video decoder has 5 pictures, the player starts the picture. For a still picture, the player starts the picture at the end of the item.
5. The item ends when the time of its sectors (75 sectors a second) has passed since the first sector came, or when no sector came for 1 second.

The registers of the cartridge and the DMA values are the ones that libcdi of cdi-sdk (clang-retro, MIT license) uses. See the cdi-sdk page "CD-i hardware". The PCB and PCL layouts are in the clean-room description `dub/clean-room/cdi-format.md`, section 16.2, and in the same cdi-sdk page.

| PCB offset | Field | Value |
| --- | --- | --- |
| 4 | `PCB_Rec` | $7FFFFFFF (all) |
| 8 | `PCB_Chan` | The video and the audio channel |
| 12 | `PCB_AChan` | 0 |
| 14 | `PCB_Video` | The channel index list (CIL) of the video ring |
| 18 | `PCB_Audio` | The CIL of the audio ring |
| 22 | `PCB_Data` | The CIL of the data ring |

Each CIL has 32 entries, one for each channel. Only the entries of the channels of the item point to a ring.

### Keys

The CD-i controller is a pointer with two buttons. The player puts the pointer back in the middle of the screen after each movement. One push of the thumbpad (24 units of movement) gives one key, at most one in 0.3 s.

| Control | In a play list, or without playback control | In a selection list |
| --- | --- | --- |
| Thumbpad right | Next | The next number |
| Thumbpad left | Previous | The previous number |
| Thumbpad up, or button 2 | Return | Return |
| Thumbpad down | Default | Default |
| Button 1 | (none) | Select the number that shows |
| Buttons 1 and 2 together | Stop | Stop |

A key that has no list in the current list does nothing. Stop ends the player, and the CD-i player shows its own menu.

### Selection lists

The player plays the background item of the list. Then it shows `< 01 >  01-05` near the bottom of the screen: the number that is selected and the numbers of the list. Button 1 selects the number. When the list has a wait time and no key comes, the player goes to the timeout list (or to the default list when there is no timeout list).

### Without playback control

When the first list is $FFFF, the player plays the items that are not still pictures, one after the other. Next and previous go to the next and the previous item. After the last item, the player stops.

### On-screen text

When an item with a track number starts, the player shows "Track nn" for 3 seconds. The text uses the 5 x 7 font of libcdi (MIT license, `player/vcd/font5x7.h`).

### Exit status

| Status | Reason |
| --- | --- |
| 0 | The end of the play, an end list, or stop |
| $101 | `/vid` did not open |
| $103 | The index is missing |
| $104 | The index is not correct |
| $105 to $107 | The display tables were refused |
| $109 | Not sufficient memory |
| $10A | No Digital Video Cartridge |
| $10B | No item can be played |

## Source and build

The source is in `player/vcd`: `player.c`, `start.s` (the entry point, the line-A handler and the bus error probe) and `font5x7.h`. The system call gate, the 32-bit arithmetic, `os9.h` and the build helper `build68k.py` are in `player/common`, together with the Photo CD viewer. The program has no writable static data, because a module is read-only. The handler finds the state of the player in register a0, not in a global.

1. Install the 68000 cross compiler (`gcc-m68k-linux-gnu` on Ubuntu).
2. Run `python3 -I player/vcd/build.py`. The script writes `libs/engine/src/vcd_player_code.inc`.
3. Commit the new include file. A normal Dub build uses the committed file and does not need the cross compiler.

cdi-sdk builds programs with clang from clang-retro (`--target=m68k-cdi`). That toolchain is not available as a package for CI yet, thus Dub uses GCC, as for the Photo CD viewer. The parts of libcdi that the player needs (the cartridge feed and the font) are in `player/vcd`, with their MIT license (`player/vcd/LICENSE.libcdi` has the license text). `player.c` and `start.s` tell which parts come from libcdi.

The CI job **CD-i programs** builds the program again and stops when the include file is different. Then it runs `player/vcd/smoke_test.py`. This test runs the player on an emulated 68000 (Unicorn) with a fake of the system calls, of real-time play and of the cartridge registers. It checks:

- the packs of two tracks go to the correct decoders, in sequence, with no lost sector;
- the next key, an item that starts at an entry point, and the picture start;
- a selection list with a still background, the selection of a number, the return key and the timeout;
- the text when there is no cartridge, and the exit status for a missing or bad index and a missing file.

The test does not show that a real player shows the video.

## Test on a CD-i player

The program was not tested on a CD-i player yet. It was tested in MAME with player firmware on 13 December 2026.

### Results in MAME

MAME 0.264 has no MPEG decoder. The tests in it showed these items:

- The player starts from the application identifier `CDI/CDI_DCVC.APP`.
- `SS_Play` puts Video CD video sectors in the video list (2324 bytes) and audio sectors in the audio list (2304 bytes).
- `PT_Pos` (function 3) sets the pointer.
- The text, the keys and the sequence of the lists are correct.

MAME from the master branch (commit ba304bcb or later) has the MPEG decoders of the Digital Video Cartridge (`-dvc vmpeg`). The tests in it showed these items:

- The motion picture and the MPEG audio play, and they start at the same time (less than 0.5 seconds between them).
- The player goes from one item to the next item.
- The background still picture of a selection list shows, with the text over it.
- The keys select an item and go to the next list.
- At the end of the last list, the program stops and the player shows its menu again.

The tests found two errors, which are now repaired:

- The status bit for "the decoder can take data" is bit 13 ($2000) of the word at $E0405E, not bit 5. With bit 5, the player did not give packs to the decoder. libcdi of cdi-sdk has the same error.
- The decoder ignored the packs of a still picture (stream $E1) until the player selected the stream.

These items are not sure yet, and only a test on a CD-i player can show them:

- The status bit and the stream selection on the real cartridge.
- `I$Seek` to sector × 2048 in a real-time file, for items that start at an entry point.

### How to do the test

1. Make the test discs: `python3 player/vcd/make_test_vcd.py vcd --module FILE` and `python3 player/vcd/make_test_vcd.py menu --menu --module FILE`. FILE is the program module from `vcd_player_module`. The script needs FFmpeg.
2. Make a CHD file from each CUE sheet with `chdman createcd`.
3. Put your own `cdimono1` firmware and the Digital Video Cartridge firmware in a ROM folder.
4. Start MAME: `mame cdimono1 -dvc vmpeg -rompath ROMS -cdrom vcd.chd`.
5. Select the disc on the player menu.

Do not commit firmware or disc images with firmware.
