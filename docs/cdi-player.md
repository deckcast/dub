# CD-i player program

The player program plays a Dub CD-i title on a CD-i player. It is an original OS-9/68000 program. The source is in `player/cdi`. The compile (`compile_cdi_project`) writes it to the disc as `/CMDS/cdi_dcplay`, and the disc label names it as the application. The formats that it reads are in [cdi.md](cdi.md).

## 1 State

| Part | State |
| --- | --- |
| DYUV, CLUT7 and RL7 pictures on plane A | Done |
| CLUT7 and RL7 overlay on plane B, colour 0 transparent | Done |
| ADPCM audio to the audio processor | Done |
| Hotspots with the pointer, end actions, quit | Done |
| Cut, fade, wipe up and wipe down | Done |
| Dissolve, mosaic, wipe left and wipe right | The player shows these as a fade through black. The compile gives a warning for each scene that uses them |
| Test in an emulator | Done (MAME, CD-i Mono-I with player firmware that the user supplies) |
| Test on a real player | Not done |

## 2 How the player plays a title

1. The player opens `/vid` (video) and `/ptr` (pointer).
2. It reads `/cd/CDI/scenes.tbl` into memory and checks the `DCPL` header.
3. It makes three drawmaps: two DYUV maps in plane A (one shows, the other loads) and one CLUT7 map in plane B. Each map has 64 sectors (148 736 bytes).
4. It makes one FCT and one LCT for each plane and shows the pointer.
5. For each scene, it starts a play of the record of the scene (`SS_Play`):
   - The data sector on channel 0 (the record header) goes to a one-sector buffer.
   - The video sectors on channel 0 (the picture) go to the map of plane A that does not show.
   - The video sectors on channel 1 (the overlay) go to the map of plane B.
   - The audio sectors on channel 0 go to the audio processor.
6. When the picture and the overlay are in memory, the player writes the display programs:
   - FCT A: the coding of the two planes, the display parameters, plane B in front of plane A, the transparency (plane B is transparent where the colour key is true), the image contribution factor, a black backdrop and, for CLUT7 and RL7 pictures, CLUT banks 0 and 1.
   - FCT B: the display parameters, the colour key (colour 0 of the overlay), the image contribution factor and CLUT banks 2 and 3.
   - LCT A: for each line, a line start pointer and (for DYUV) the start values Y, U and V. The player writes all lines with one `DC_WrLCT` call.
   - LCT B: one line start pointer at line 0.
7. The scene ends at its hold time, or at the end of the play when the hold time is 0 and the scene has audio. Then the end action occurs. A click on a hotspot does its action at once. The last hotspot in the list is on top.
8. "Quit" stops the play and ends the program (`F$Exit`). The player firmware then shows its own menu.

## 3 Transitions

| Transition | What the player does |
| --- | --- |
| Cut | It shows the new picture at once. When the coding changes, the screen is black while the tables change (some frames) |
| Wipe up, wipe down | It changes the line start pointers line by line, from the old map to the new map. Only between two DYUV pictures; else a cut |
| Dissolve, mosaic, wipe left, wipe right | The image contribution factors go to 0 in half the time, then back to 63 in the other half |

## 4 System calls

The numbers come from the public Green Book signatures and from tests in an emulator. No code of the player firmware was read or disassembled. The tests only recorded the numbers of the calls and their results.

| Call | Number | Use |
| --- | --- | --- |
| `F$Exit` | system call $06 | End of the program |
| `F$Sleep` | system call $0A | Wait one clock tick |
| `F$Time` | system call $15, format 3 | Time of day with ticks, for hold times and transitions |
| `F$SRqMem` | system call $28 | Memory for the state and the scene table |
| `I$Open`, `I$Read`, `I$Close` | $84, $89, $8F | Paths |
| `I$GetStt`, `I$SetStt` | $8D, $8E | Device functions |
| `SS_Play`, `SS_Abort` | status codes $2D, $31 | Play and stop a record (CDFM) |
| `SS_DM` | status code $51, `DM_Creat` 0 | Drawmaps |
| `SS_GC` | status code $52, `GC_Show` 1 | Show the pointer |
| `SS_DC` | status code $56 | Display control: `DC_CrFCT` 0, `DC_RdFI` 3, `DC_WrFCT` 2, `DC_WrFI` 4, `DC_CrLCT` 6, `DC_WrLCT` 8, `DC_RdLI` 9, `DC_WrLI` 10, `DC_FLnk` 12, `DC_Exec` 14 |
| `SS_PT` | status code $59, `PT_Coord` 0 | Pointer position and buttons |

Notes from the tests:

- `PCL_BufSz` counts sectors, not bytes. `PCL_Cnt` counts bytes.
- When a PCL buffer is full, the system puts `PCL_Nxt` into the CIL entry. Thus a CIL entry that points at a full PCL with no next PCL gives an overrun error. The player puts its header PCL in the CIL entry of channel 0 only.
- The audio sectors in `PCB_AChan` go to the audio processor when `PCB_Audio` is 0. The player does not open `/ap`.
- `PT_Coord` gives the position in UCM coordinates (twice the pixel numbers of a normal-resolution picture).
- The `DC_WrLCT` buffer has one row for each UCM line, thus two rows for each display line.
- `DM_Creat` gives the address of the drawmap descriptor in a0. The map memory address is at offset 4.

## 5 Build

The player is C (`player.c`, `os9.h`) and 68000 assembly (`start.s`: the entry point, the system call gate and the 32-bit multiply and divide). It has no writable static data, because an OS-9 module is read-only. All state is in memory from `F$SRqMem`. The code is position independent (`-mpcrel`).

`python3 player/cdi/build.py` compiles the player with the `m68k-linux-gnu` GCC tools and writes `libs/cdi/src/cdi_player_code.inc`. The Dub build uses this committed file, thus it does not need the cross tools. The CI job "CD-i player code" builds the player again and fails when the file is not the same.

## 6 Test in an emulator

`dub_cdi_demo_disc <folder>` writes `demo.bin` and `demo.cue`: a title with colour bars and a tone (DYUV), a landscape with two overlay buttons (DYUV and CLUT7, wipe down), and a CLUT7 picture (fade). To play it, open the CUE file in an emulator of a CD-i player, with the player firmware that you own. The scripts that record the system calls are in `dub/clean-room/emulator/` in the project files.

These items were tested in MAME 0.264 (machine `cdimono1`): the pictures of the three codings, the overlay transparency, the 440 Hz tone, the hold time, the end action, a hotspot to a scene, the quit hotspot, the fade and the wipe.
