# LaserDisc and tape captures

A LaserDisc or a video tape is captured with special hardware that records the radio signal of the player. ld-decode (LaserDisc) and vhs-decode (tape) change that signal to video files. Dub opens those files on **Copy › LaserDisc or tape** and with [`deckcast-dub-cli capture`](cli.md#laserdisc-and-tape-captures).

Dub does not decode the raw signal at this time. See milestone 12 of the [roadmap](roadmap.md).

## Files that Dub opens

Open the `.tbc` or `.cvbs` file. Dub finds the other files by their names. Keep them in the same folder.

| Files | Contents |
| --- | --- |
| `NAME.tbc` with `NAME.tbc.db` or `NAME.tbc.json` | The video and its metadata |
| `NAME_chroma.tbc` | The colour of a tape |
| `NAME.pcm` | The analogue sound |
| `NAME.efm` | The digital track of a LaserDisc |
| `NAME.cvbs` with `NAME.meta` | The newer format, with `NAME_audio_0.wav` for the sound |

## Exports

| Export | Use |
| --- | --- |
| Video, lossless (MKV, FFV1) | For an archive. It keeps each pixel of the decoded picture and all the sounds |
| Video for editors (MOV, ProRes) | For video editors |
| This frame (PNG or TIFF) | A still picture with square pixels |
| Analogue sound (WAV or FLAC) | The sound of the disc or the tape |
| Digital sound (WAV or FLAC) | The CD-quality sound of a LaserDisc that has it |
| Digital track (BIN and CUE) | The digital track as a disc image, also for data discs. Open the image in **Explore › Files** |

The video files are interlaced, as the disc and the tape are. The picture keeps its shape through the pixel aspect ratio of the file.

## Limits

- The picture of a SECAM or MESECAM tape is grey.
- Some discs have a digital sound that is a few milliseconds later than the analogue sound. Dub does not move it, and players do the same.
- The export of the digital track needs a disc with a time code in its digital track. A capture of a part of a disc gives an image that starts at the first sector of the capture.
- Dub was tested with captures of parts of LaserDiscs (NTSC and PAL), an LV-ROM disc, and VHS and Video8 tapes. No LaserActive game was tested.

The decoders are in `dc_analog` of core. Its documentation is `docs/modules/analog.md` in the core repository.
