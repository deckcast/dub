# LaserDisc and tape captures

A LaserDisc or a video tape is captured with special hardware that records the radio signal of the player. A decoder changes that signal to video files. Dub decodes the raw capture of a LaserDisc, a VHS tape or an S-VHS tape, and opens the video files that ld-decode (LaserDisc) and vhs-decode (tape) made. Use **Copy › LaserDisc or tape** or [`deckcast-dub-cli capture`](cli.md#laserdisc-and-tape-captures).

For the raw captures of other tapes, for example Video8 or Betamax, use vhs-decode first.

## Files that Dub opens

Open the `.tbc` or `.cvbs` file. Dub finds the other files by their names. Keep them in the same folder.

| Files | Contents |
| --- | --- |
| `NAME.tbc` with `NAME.tbc.db` or `NAME.tbc.json` | The video and its metadata |
| `NAME_chroma.tbc` | The colour of a tape |
| `NAME.pcm` | The analogue sound |
| `NAME.efm` | The digital track of a LaserDisc |
| `NAME.cvbs` with `NAME.meta` | The newer format, with `NAME_audio_0.wav` for the sound |

## Raw captures

| Files | Contents |
| --- | --- |
| `NAME.ldf`, `NAME.flac` | Samples in a FLAC file |
| `NAME.lds` | Packed 10-bit samples of the Domesday Duplicator |
| `NAME.s16`, `NAME.u16`, `NAME.s8`, `NAME.u8` | Plain samples |

Dub finds the medium, the system (NTSC, PAL or PAL-M) and the digital track. The usual sample rate is 40 MHz. The `capture decode` command can use other rates.

The decode writes `NAME.tbc`, `NAME.tbc.db`, `NAME.pcm` and, for a disc with a digital track, `NAME.efm`. For a tape it writes `NAME.tbc`, `NAME.tbc.db` and `NAME_chroma.tbc`. These files have the form that ld-decode and vhs-decode use, so other programs for these files can also open them. Then Dub opens the result.

One hour of video needs 100 to 130 GB for the `.tbc` file. For a quick look, decode only a few seconds.

The decode uses all processor cores and the vector instructions of the processor. On a computer with four cores, it was faster than the playback of a disc. It does not use the graphics processor: the measurements in core show that a graphics processor can do only about a quarter of the work.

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

- The decode of a raw capture does not expand analogue sound with CX noise reduction, and does not decode an AC-3 track.
- The decode of a raw tape capture gives no sound. The sound of a tape is on other tracks, and needs its own capture.
- The colours of an NTSC tape with the speed LP are too strong. Use `capture decode` with `--long-play` for such a tape.
- Dub can take the raw capture of a U-matic, EIAJ or Hi8 tape for VHS or S-VHS. The picture is then not correct.
- The picture of a SECAM or MESECAM tape is grey.
- Some discs have a digital sound that is a few milliseconds later than the analogue sound. Dub does not move it, and players do the same.
- The export of the digital track needs a disc with a time code in its digital track. A capture of a part of a disc gives an image that starts at the first sector of the capture.
- Dub was tested with captures of parts of LaserDiscs (NTSC and PAL), an LV-ROM disc, and VHS and Video8 tapes. No LaserActive game was tested.

The decoders are in `dc_analog` of core. Its documentation is `docs/modules/analog.md` in the core repository.
