# CD-i authoring

Dub makes CD-i titles (roadmap milestone 9). This document describes the parts that are done: the project model, the project file, the compile to a CD-i disc track, and the preview. The code is in `libs/cdi` (target `dub_cdi`). The disc format comes from the clean-room description `dub/clean-room/cdi-format.md` in the project files.

## 1 State

| Part | State |
| --- | --- |
| Project model and project file | Done |
| Compile to a BIN/CUE disc image, with a rate check | Done |
| Player program (OS-9/68000) | Done. See [cdi-player.md](cdi-player.md). Tested in an emulator; not tested on a real player |
| Preview engine (`CdiPreview`) | Done |
| Workspace in the window program | Done. Page **Create › CD-i title**. The preview does not play the audio yet |
| Burn | Not done. Use the CD writer of milestone 2 with the BIN/CUE image |

## 2 Project model

A project (`CdiProject`) has a title, a publisher, a display standard and a list of scenes. The first scene starts the title.

| Display standard | Screen size (normal resolution) |
| --- | --- |
| PAL | 384 × 280 pixels |
| NTSC | 384 × 240 pixels |

A scene (`CdiScene`) has these parts:

- **Picture** on plane A. The coding is DYUV (photographs), CLUT7 or RL7 (graphics, 128 colours).
- **Overlay** on plane B (optional). The coding is CLUT7 or RL7. Plane B cannot show DYUV. The colour of the top-left pixel of the overlay becomes colour 0, which the player shows as transparent.
- **Audio** (optional), with a level (A, B or C), mono or stereo, and emphasis.
- **Hold time**. 0 means that the scene stays until the audio ends.
- **End action**: none, go to a scene, next, previous or quit.
- **Transition** into the scene: cut, dissolve, wipe (left, right, up, down) or mosaic, and its length.
- **Hotspots**: rectangles on the screen, each with an action.

`validate_cdi_project` gives a list of problems. The compile refuses a project that has problems.

## 3 Project file

Dub saves a project as JSON (`save_cdi_project`, `load_cdi_project`). The paths of pictures and audio are relative to the project file. The file has `"format": "deckcast-dub-cdi"` and `"version": 1`. Dub refuses a file with a higher version. Missing keys keep their default values, and unknown keys are ignored.

## 4 Compile

`compile_cdi_project` writes one CD-i track (2352-byte sectors) to a block sink. `cdi_cue_sheet` gives the cue sheet for the BIN file. The window program gives the pictures and the audio through `CdiAssetSource`. The compile does these steps for each scene:

1. Scale the picture to the screen. The aspect ratio stays the same, and the edges are black.
2. Encode the picture and the overlay (DYUV, or a 128-colour table and CLUT7 or RL7 data).
3. Encode the audio to ADPCM sound blocks at the level of the scene.
4. Plan one real-time record with `dc::fs::plan_cdi_record`: the record header, the picture, the overlay and the audio.
5. Do the rate check. The picture and the overlay must be read in `picture_deadline_ms` (2 s by default). A late picture gives a warning, not an error, so that the author can change the scene.

### 4.1 Disc layout

| Path | Contents |
| --- | --- |
| `/CMDS/cdi_dcplay` | The player program, an OS-9 program module ([cdi-player.md](cdi-player.md)). The disc label names it as the application |
| `/CDI/scenes.tbl` | The scene table (section 5) |
| `/CDI/s001.rtf`, `/CDI/s002.rtf`, … | One real-time record for each scene, in list order |

### 4.2 Record of a scene

All sectors have file number 1. The audio sectors have channel 0, start at sector 1 and repeat at the interleave of the audio level (for example every 16 sectors for level C mono). The other sectors are in this order:

1. The record header: one Form 1 data sector (section 6).
2. The picture: Form 2 video sectors, channel 0, with the video coding byte (DYUV 5, CLUT7 1, RL7 4).
3. The overlay, when the scene has one: Form 2 video sectors, channel 1.

The last picture sector has the trigger bit. The last sector of the record has EOR and EOF. Empty Form 2 sectors fill the places between audio sectors when no other data is left.

## 5 Scene table

All numbers are big-endian. The value 0xFF (one byte) or 0xFFFF (two bytes) means "none".

Header, 16 bytes:

| Offset | Size | Value |
| --- | --- | --- |
| 0 | 4 | `DCPL` |
| 4 | 2 | Version: 1 |
| 6 | 2 | Number of scenes |
| 8 | 2 | Number of the first scene, from 0 |
| 10 | 1 | Display: 0 PAL, 1 NTSC |
| 11 | 5 | Zero |

Each scene, 32 bytes, followed by its hotspots:

| Offset | Size | Value |
| --- | --- | --- |
| 0 | 2 | Scene number |
| 2 | 1 | Video coding byte of the picture |
| 3 | 1 | Video coding byte of the overlay, or 0xFF |
| 4 | 1 | Transition: 0 cut, 1 dissolve, 2 wipe left, 3 wipe right, 4 wipe up, 5 wipe down, 6 mosaic |
| 5 | 1 | Audio coding byte, or 0xFF |
| 6 | 2 | Transition length in ms |
| 8 | 4 | Hold time in ms (0: until the audio ends) |
| 12 | 1 | End action: 0 none, 1 go to, 4 quit |
| 13 | 1 | Zero |
| 14 | 2 | Target scene of the end action |
| 16 | 2 | Number of hotspots |
| 18 | 2 | Zero |
| 20 | 12 | File name of the record in `/CDI`, zero-padded |

Each hotspot, 12 bytes:

| Offset | Size | Value |
| --- | --- | --- |
| 0 | 2 | Left edge (pixels) |
| 2 | 2 | Top edge |
| 4 | 2 | Width |
| 6 | 2 | Height |
| 8 | 1 | Action: 0 none, 1 go to, 4 quit |
| 9 | 1 | Zero |
| 10 | 2 | Target scene |

The compile changes "next" and "previous" into "go to" with a scene number. "Next" on the last scene and "previous" on the first scene become "none".

## 6 Record header

The first sector of each record. All numbers are big-endian.

| Offset | Size | Value |
| --- | --- | --- |
| 0 | 4 | `DCSC` |
| 4 | 2 | Version: 1 |
| 6 | 1 | Video coding byte of the picture |
| 7 | 1 | Video coding byte of the overlay, or 0xFF |
| 8 | 2 | Width in pixels |
| 10 | 2 | Height in lines |
| 12 | 4 | Bytes of picture data |
| 16 | 4 | Bytes of overlay data (0 when there is no overlay) |
| 20 | n | Picture side data: for DYUV, the Y, U and V start values of each line (3 × height bytes); for CLUT7 and RL7, 128 colours of 3 bytes (R, G, B) |
| 20 + n | m | Overlay side data: 128 colours of 3 bytes, when there is an overlay |

## 7 Preview

`CdiPreview` plays a compiled disc the way the player program will. Because it reads the disc and not the project, the author sees the losses of the CD-i codings.

- `CdiPreview::open` reads the disc label, the scene table and the record of the first scene.
- For each scene it reads the record, decodes the picture (DYUV, CLUT7 or RL7), puts the overlay on it (colour 0 is transparent), and decodes the audio to 16-bit samples. `audio()` gives the samples at `audio_rate()`. The workspace does not play them yet.
- `advance` moves the time. A scene ends at its hold time, or at the end of its audio when the hold time is 0. Then the end action occurs.
- `click` tests the hotspots from the last to the first, so that the last hotspot is on top.
- `frame` gives the screen at the current time. During a transition it mixes the picture of the scene before with the new picture (`cdi_transition_frame`).
- `parse_cdi_scene_table` refuses a table with a bad header, too few bytes, or an action to a scene that does not exist.

## 8 Workspace

The page **Create › CD-i title** of the window program edits a project (`app/cdi_workspace.cpp`).

- The header has **New**, **Open...**, **Save**, **Save as...** and **Make disc...**. A project file has the extension `.dcdi`.
- The project row sets the title, the publisher, the display standard (PAL or NTSC) and the first scene.
- The scene table adds, removes and moves scenes. The editor below it sets the fields of the selected scene and its hotspots. When you change the id of a scene, the workspace also changes the actions that go to it.
- **Compile and play** compiles the project into memory on a worker thread, then plays it in the preview. Click the preview to use a hotspot.
- **Make disc...** writes the BIN file and its CUE sheet.
- `FileCdiAssets` (`app/cdi_assets.cpp`) reads the pictures (PNG or JPEG) and the audio files. It finds a relative path from the folder of the project file.

To draw the page with a compiled project into a PNG file, use `deckcast-dub --screenshot OUT.png --cdi-project FILE`.

## 9 Tests and benchmarks

`dub_cdi_tests` checks the project rules, the JSON round trip, the scene table bytes, and a compiled disc that the core CD-i reader reads back (label, player module, scene table, record sectors and the audio level). The preview tests play a compiled disc: the picture colours, the audio rate and length, the end of a scene, a dissolve, hotspots, quit, overlay transparency, each transition and bad scene tables. `dub_app_tests` edits a scene list in the workspace, saves and opens a project, compiles and plays the preview, clicks a hotspot and makes a disc. `dub_cdi_bench` has `BM_CdiCompileProject` (four DYUV scenes with 5 s of audio), `BM_CdiFitPicture`, `BM_CdiTransitionFrame` (dissolve, wipe and mosaic) and `BM_CdiPreviewLoadScene`.
