# CTDB, read offsets, CD+G and disc images

This document tells how Dub checks, repairs and sends a rip with the CUETools database (CTDB), how it finds the read offset of a drive, how it keeps the graphics of a CD+G or CD+EG disc and the MIDI data of a CD+MIDI disc, and how it rips a disc image of a CD-i disc or a data disc.

## CTDB

The CUETools database (CTDB) keeps checksums of rips that other users sent. Dub uses it as a second check, together with AccurateRip.

1. When the disc is read, Dub sends the TOC of the disc to the CTDB lookup service (`https://db.cue.tools/lookup2.php`). The TOC is the start sector (LBA) of each track, with `-` before a data track, then the lead-out, with `:` between the values. For example `0:15213:32164:46442`.
2. The service gives an entry for each pressing of the disc. Each entry has a checksum for each audio track and a confidence (the number of rips that gave the entry).
3. During the rip, `dc::cd::CtdbAccumulator` in core calculates the CTDB checksum of each track. It keeps only the checksums and 11760 samples at the edges of each track. Thus it needs little memory.
4. After the rip, Dub compares the checksums with the entries. A track is accurate when an entry has its checksum.

The checksum of a track is the CRC-32 (the zlib form) of the audio bytes of the track. The first 5880 samples (10 sectors) of the disc are not in the checksum of the first track. The last 5880 + r samples of the disc are not in the checksum of the last track. Here r is the audio length in samples modulo 5880.

A different pressing can have its audio at a different offset. Thus Dub also calculates the checksum of each track with the audio shifted by -5880 to 5880 samples. A sliding CRC makes each shift cost a few operations. Dub uses shift 0 when an entry matches at shift 0. Otherwise it uses the shift with the most confidence. The log gives the shift.

Notes:

- The check needs all tracks. A rip of some tracks is not checked.

### CTDB repair

An entry of CTDB can have repair data: Reed-Solomon syndromes of the audio, in columns of 11760 words. Core does the calculation (see `docs/modules/cd.md` in core). Dub does these steps when `RipSettings::ctdb_parity` is set (the default in both programs):

1. During the rip, the accumulator also calculates the syndromes of the rip. The encodes wait until all tracks are ripped, because a repair changes the WAV files.
2. After the rip, `check()` compares the syndromes of the first column with each entry, at each shift. Dub uses an entry that matches with no errors. Otherwise it uses the entry with the most confidence that matches with errors.
3. For that entry, Dub gets the first 4 rows of the repair data with `fetch_ctdb_parity()` (an HTTP Range request). When 4 rows cannot repair the rip, it gets 8 rows, then 16 rows.
4. When the repair gives the checksum of the entry, Dub changes the wrong words in the WAV files. Audio that is in no file (a pregap in leave-out mode) is kept in memory during the rip, so that the checks see it too.
5. Dub calculates the file CRCs, the AccurateRip checksums and the CTDB checksums again from the repaired audio. Then the encodes start.

The log gives the repaired sectors, or why there was no repair. A rip with too many errors in one column cannot be repaired: 16 rows repair up to 8 wrong words in each column.

### CTDB submission

With `RipSettings::ctdb_submit` (the option `--ctdb-submit`, or **Send to CTDB** in the window), Dub makes a submission of a good rip. The user must agree to it. The submission has the checksums, the repair data, the drive name, the catalogue number, the artist and the title. It has no audio and no personal data: the user identifier is a random text in the settings folder (`ctdb-user-id`).

Dub makes a submission only when the rip has all tracks, all tracks are secure, no track differs from its test read, and there was no repair. A rip that matches an entry with no errors confirms that entry. A rip that matches no entry is a new entry only when AccurateRip has the disc and all tracks are accurate in it.

`submit_ctdb()` sends the form first without the repair data. When CTDB asks for the repair data ("parity needed"), it sends the form again with the rows that CTDB asks for. The tests use a fake HTTP client. They send no data to CTDB.

## Read offsets

A rip is accurate only with the correct read offset correction of the drive. Dub has two methods. `deckcast/disc_jobs/drive_offset.hpp` in core has both.

1. The AccurateRip drive offset list. `load_drive_offsets()` gets the list and keeps it in the settings folder (`DriveOffsets.bin`) for 7 days. When the server does not answer, an old file is used. `drive_offset_of()` finds the drive by its INQUIRY vendor and product. The command-line program uses this offset when `--offset` is not given. The window uses it until the user types an offset.
2. Key discs. `detect_offset_with_disc()` reads frame 450 of each track with no offset correction and compares it with the AccurateRip entries at each shift from -3000 to 3000 samples. Use two or more discs that AccurateRip has. `add_key_disc()` keeps the votes of each disc in the settings folder (`offset-votes.txt`), so that discs of different runs count together. The offset is certain when it matches 3 or more tracks on 2 or more discs, and no other offset matches as many tracks.

`find_read_offset()` does both methods. The command `deckcast-dub-cli offset` and the button **Find offset...** of the window use it. The offset of the key discs comes before the offset of the list.

## CD+G, CD+EG and CD+MIDI

A CD+G (karaoke) disc keeps graphics in the R to W sub-channel of the audio tracks. A CD+EG disc adds a second picture plane and 256 colours. A CD+MIDI disc keeps MIDI data for an instrument or a sound module. Symbol 0 of each pack gives the kind: 09h for CD+G, 0Ah for the CD+EG additions, and 18h for CD+MIDI. `dc::cd` in core decodes the packs (see `deckcast/cd/cdg.hpp` and `deckcast/cd/subcode_modes.hpp`).

1. When the disc is read, `detect_cdg()` reads 300 sectors with the sub-channel in up to three audio tracks. It tries the raw sub-channel, then the R to W data of the drive. `detect_subcode()` finds the form of the data from the Reed-Solomon parity of the packs. It counts the CD+G, CD+EG and CD+MIDI packs. The disc kind is then "CD+G", "CD+EG", "CD+MIDI", or graphics and MIDI, for example "CD+EG and CD+MIDI". The status bar and the rip log ("Sub-channel data") show it.
2. After the audio rip, `rip_cdg_files()` reads the sub-channel of the sectors of each track file again.
   - For a disc with graphics, it writes a `.cdg` file with the same name as the audio file, for example `01 Song.flac` and `01 Song.cdg`. This is the form of MP3+G and FLAC+G files. The file has all packs. CD+G players use the 09h packs, and CD+EG players also use the 0Ah packs.
   - For each track with MIDI packs, it writes a Standard MIDI File (`01 Song.mid`). The file has one tick for each pack (300 ticks in each second), and the first sector of the track file is at time 0. The file keeps the channel messages and SysEx.
3. A pack with bad parity gets up to 4 new reads. When the new reads do not repair it, the pack becomes zero (a pack with no command), and the report counts it.

The files cover the same sectors as the audio file in each gap mode. Thus the graphics and the MIDI data stay in time with the audio.

## Disc images

Dub rips a disc image when the disc has no audio track, when the disc is a CD-i disc, or when you ask for an image (**Disc image** in the window, `--image` in the command-line program). The TOC of the disc tells if it is a CD-i disc (point A0h of the full TOC).

An image has these files:

| File | Contents |
| --- | --- |
| `.bin` | Each sector of each session as 2352 raw bytes: audio, mode 1 or mode 2 data. The sessions are one after the other, without the gaps between them |
| `.cue` | A CUE sheet with one `FILE ... BINARY` line and a `TRACK` for each track: `AUDIO`, `MODE1/2352` or `MODE2/2352`. A CD-i disc gets `REM DISCTYPE "CD-i"` |
| `.sub` | The sub-channel of each sector: 96 bytes, 12 bytes for each channel P to W. The file is there when the drive gives the sub-channel. Turn it off with `--no-sub` |
| `.cdt` | The CD-TEXT packs of the disc: 18 bytes for each pack. The file is there when the disc has CD-TEXT |

The image rip reads each block of sectors two times and compares the reads. A sector with different reads gets more reads, up to the maximum. The report gives the sectors that did not get two equal reads, and the sectors that no read gave. The image has zeros for those sectors.

A disc with more than one session, for example an enhanced CD, gets these lines in the CUE sheet:

- `REM SESSION nn` before the tracks of each session.
- `REM LEAD-OUT mm:ss:ff` after a session: the length of its lead-out.
- `REM LEAD-IN 01:00:00` at the start of a later session, and `PREGAP 00:02:00` on its first track.

The audio tracks get the read offset correction of the drive (`--offset`, or the AccurateRip drive offset list). The correction moves each run of audio tracks in a session. Past the start or the end of the run, the samples are zero.

The `TITLE`, `PERFORMER` and `SONGWRITER` lines of the CUE sheet are the album data that the user sees and edits. When the disc has CD-TEXT, the image also gets a `.cdt` file and a `CDTEXTFILE` line. The `.cdt` file has the CD-TEXT of the disc with the same text as the CUE sheet (`album_cd_text()`): the other blocks and fields of the disc stay. A burn of the CUE sheet writes the packs of the `CDTEXTFILE` without a change. When you change a title, a performer or a songwriter that the CD-TEXT of the disc has, the CUE sheet keeps the value of the disc in a `REM ORIGINAL` line before the line with your value, for example:

```
REM ORIGINAL TITLE "Disc Title"
TITLE "My Title"
```

Notes:

- The image name is the album title, in the folder of the name pattern. A disc with no album data gets the disc kind and a number from its TOC, for example `CD-i 1A2B3C4D.bin`.

## SACD images

`copy_sacd()` (`deckcast/dub/sacd_copy.hpp`) copies the tracks of an SACD image to files. The reader of the image is `dc::fs::read_sacd()` in core: Scarlet Book images without encryption, with 2048, 2054 or 2064 bytes in each sector. Dub cannot read an SACD in a drive: the drives do not give the audio.

| Output | Plain DSD area | DST area |
| --- | --- | --- |
| DSF | The DSD bits without a change | The DSD of the decoded DST frames (`dc::dsp::DstDecoder`) |
| DSDIFF | The DSD bits without a change, with the track title and artist (`DITI`, `DIAR`) and a track start marker | The DST frames without a change (`FRTE` and one `DSTF` chunk for each frame) |
| FLAC | 24-bit PCM at 88.2 or 176.4 kHz through `dc::dsp::DsdToPcm`. SACD 0 dB is PCM full scale. The tags come from the text of the image | The same, from the decoded DST frames |

The DST decoder of core is lossless, so a DSF file of a DST area has the same DSD as the disc. The copy reads one second at a time and writes each file part by part (`dc::formats::DsdFileWriter`), so a track is never all in memory. A frame that the image does not have becomes DSD silence (or is left out, for DST frames to DSDIFF), and `SacdTrackResult::missing_frames` counts it. A DST frame that does not decode becomes DSD silence, and `SacdTrackResult::bad_frames` counts it.

The file names use the name pattern and the text of the image: the album artist and title (or the disc text), the date, and the title, performer, composer and ISRC of each track (`sacd_album()`). The command-line program has the `sacd` command (see [cli.md](cli.md#sacd-images)). The window copies SACD images on the page **Copy › SACD image** (see [window.md](window.md#copy-an-sacd-image)). The Explore tab does not show SACD images yet.

## Photo CD

`copy_photo_cd()` (`deckcast/dub/photo_cd_copy.hpp`) copies the pictures of a Kodak Photo CD to PNG or TIFF files. The reader is `dc::fs::decode_image_pac()` in core (see `docs/modules/fs.md` in core). It was written from a clean-room description of the format.

- `PhotoCdImage::open` opens a CUE sheet (the first file and track), a raw BIN file with 2352-byte Mode 1 or Mode 2 sectors, or an ISO file. It finds `PHOTO_CD/INFO.PCD`, `OVERVIEW.PCD` and the Image Pacs in `PHOTO_CD/IMAGES`.
- The user selects the size: Base/16 (192 x 128) to 16Base (3072 x 2048). A picture that does not have the size gives its largest size, and `PhotoCdPictureResult::level` tells which.
- The colours are Kodak's display formula (the default) or sRGB. The picture is turned upright with its rotation code, unless `upright` is false.
- PNG files are 8-bit RGB, compressed with zlib, with an `sRGB` chunk. TIFF files are baseline RGB, not compressed.
- A coded row of 4Base or 16Base that does not decode keeps the lower resolution, and `bad_rows` counts it.
- `thumbnail()` gives the thumbnail of a picture from `OVERVIEW.PCD`, upright, for the window.

To keep a Photo CD as a disc image, rip it as a disc image: a Photo CD has no audio track, so the rip writes BIN, CUE and SUB with Mode 2 sectors. The command-line program has the `photocd` command (see [cli.md](cli.md#photo-cds)). The window copies Photo CDs on the page **Copy › Photo CD** (see [window.md](window.md#copy-a-photo-cd)). The Explore tab (milestone 4) does not show Photo CDs yet.

## New Photo CDs

`make_photo_cd()` (`deckcast/dub/photo_cd_make.hpp`) makes a new Photo CD disc image from pictures. Photo CD readers, computers and Photo CD players can read the disc. The writer is `dc::fs::write_photo_cd_disc()` in core.

- `read_picture_file()` reads JPEG, PNG, BMP, GIF (the first frame) and TGA files with stb_image. A transparent pixel is put on black.
- Each picture becomes an Image Pac with `dc::fs::make_image_pac()`: the picture is scaled to fit the frame of the largest size (Base, 4Base or 16Base), with black bars. A portrait picture is stored on its side with the rotation code that turns it upright. An Image Pac (`.pcd`) source goes on the disc as it is.
- The Image Pacs go into a temporary folder next to the BIN file, and Dub removes the folder after the make. Thus the pictures are not all in memory at the same time.
- The disc image is a BIN file with raw Mode 2 Form 1 sectors (2352 bytes) and a CUE sheet with one `MODE2/2352` track. The volume is ISO 9660 with the CD-ROM XA marks, `PHOTO_CD/INFO.PCD`, `OVERVIEW.PCD`, `IMAGES/IMGnnnn.PCD` and a `CDI` folder. A disc holds up to 80 minutes of sectors: about 100 pictures at 16Base.
- The `CDI` folder has the Dub CD-i viewer, an original program, and each picture again as a 384 x 280 DYUV file. The application identifier of the volume names the viewer, so a CD-i player starts it. The viewer shows the pictures as a slideshow; a click goes to the next or the previous picture. Set `cdi_viewer` to false to leave out the viewer. See [photo-cd-viewer.md](photo-cd-viewer.md).
- The disc has no Philips or Kodak programs. Burn the image as a CD-ROM XA disc (for example `cdrdao` with the CUE sheet).
- The make does not add a session to a multisession Photo CD, and it does not burn the disc yet (milestone 2).

The command-line program has the `photocd-make` command (see [cli.md](cli.md#photo-cds)). The window makes Photo CDs on the page **Create › Photo CD** (see [window.md](window.md#make-a-photo-cd)).

## Tests

These parts were tested with emulated discs only, because no real CD+G or CD-i disc and drive were available. Core tests the CTDB checksums against a slow CRC of each window, and with the answer format of the live service (see `docs/modules/cd.md` in core). The repair tests rip an emulated disc with sectors that always give the same wrong bytes, so the rip is secure but wrong. Repair data from the correct audio repairs the rip in each gap mode, and the tests compare the files, the CRCs and the AccurateRip checksums with a good rip. Other tests check too many errors, repair data that cannot be read, the wait of the encodes, and when a rip gets a submission. The offset tests emulate drives that need corrections of 0, 667 and -1164 samples, and check the cache of the drive offset list and the votes of key discs in more than one run.

The SACD tests build images with `external/core/libs/fs/tests/sacd_image.hpp`: a plain stereo area, a six-channel area and a DST area, also with three real DST frames from the DST test vectors of core. They check each byte of each channel in DSF and DSDIFF, the DST frames, the DSDIFF text, the FLAC rate, bits, length and tags, and the errors. A manual copy of the clean-room vector `tiny-stereo-dsd.iso` to DSDIFF gave the SHA-256 of each channel that the vector names.

## Sources

The implementation follows public descriptions. No code was copied.

- CTDB: the lookup and the checksum were found in the public source code of CUETools (https://github.com/gchudov/cuetools.net, GPL 2.0 or later) and of Rip Rip Hooray! and cdtoc by Blobfolio (WTFPL), read for the method only, and checked with the live lookup service. The repair and the submission use the methods of core (see `docs/modules/cd.md` in core). The rule for a new entry (an accurate AccurateRip result) is the choice of Dub.
- Read offsets: the methods of core (see `docs/modules/cd.md` in core).
- CD+G, CD+EG, CD+MIDI and the disc type: see the Sources of `docs/modules/cd.md` in core.
