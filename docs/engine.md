# The rip engine

The rip engine is the library `dub_engine` in `libs/engine`, namespace `dc::dub`. It has no UI. The window program and the command-line program use it on a worker thread.

## Contents

| Header | Contents |
| --- | --- |
| `deckcast/dub/disc.hpp` | `DiscInfo`, `read_disc`, `identify_disc` and `to_disc_toc`: the TOC, CD-TEXT, pregaps, ISRCs, catalogue number and disc IDs |
| `deckcast/dub/album.hpp` | `AlbumMetadata`, `TrackMetadata`, `album_from_cd_text`, `album_from_release`, `empty_album` and `track_tags` |
| `deckcast/dub/accuraterip_db.hpp` | `AccurateRipData` and `fetch_accuraterip` |
| `deckcast/dub/cover_art.hpp` | `fetch_cover_art`, `embed_cover`, `write_cover_file` and `image_mime_type`: the front cover from the Cover Art Archive |
| `deckcast/dub/ctdb.hpp` | `fetch_ctdb` (the CTDB lookup), `fetch_ctdb_parity` (the repair data) and `submit_ctdb`. The checksums, the check, the repair and the submission form are in core (`deckcast/cd/ctdb.hpp`) |
| `deckcast/dub/drive_offset.hpp` | `load_drive_offsets`, `fetch_drive_offsets`, `drive_offset_of`, `detect_offset_with_disc` and `add_key_disc`: the read offset of the drive |
| `deckcast/dub/user_dirs.hpp` | `config_dir`, `home_dir`, `drive_offsets_file` and `ctdb_user_id`: the settings folder of Dub |
| `deckcast/dub/raw_reader.hpp` | `RawSectorReader` and `DriveRawReader`: raw sectors of any type, with the sub-channel |
| `deckcast/dub/karaoke.hpp` | `CdgFormat`, `detect_subcode`, `detect_cdg`, `rip_cdg`, `CdgReport`, `cdg_file_for` and `midi_file_for` |
| `deckcast/dub/disc_image.hpp` | `ImageSettings`, `ImageReport`, `rip_image`, `make_image_cue_sheet` and `data_sector_mode` |
| `deckcast/dub/gap_plan.hpp` | `GapMode`, `TrackFile` and `plan_track_files` |
| `deckcast/dub/wav_writer.hpp` | `WavWriter` and `cd_wav_header` |
| `deckcast/dub/sacd_copy.hpp` | `SacdCopySettings`, `SacdOutput`, `SacdCopyReport`, `sacd_album`, `copy_sacd`, `copy_sacd_file` and `read_sacd_file`: the copy of an SACD image. See [discs.md](discs.md#sacd-images) |
| `deckcast/dub/photo_cd_copy.hpp` | `PhotoCdImage` (`open`, `disc`, `read_pac`, `thumbnail`), `PhotoCdCopySettings`, `PictureFormat`, `PhotoCdCopyReport`, `copy_photo_cd`, `copy_photo_cd_file`, `convert_image_pac`, `decode_picture`, `picture_file_name`, `encode_png` and `encode_tiff`: the copy of a Photo CD to PNG or TIFF files. See [discs.md](discs.md#photo-cd) |
| `deckcast/dub/photo_cd_make.hpp` | `PhotoCdMakeSettings`, `PhotoCdMakeReport`, `make_photo_cd`, `read_picture_file`, `is_photo_cd_source`, `list_photo_cd_sources` and `photo_cd_cue_text`: a new Photo CD disc image from pictures. See [discs.md](discs.md#new-photo-cds) |
| `deckcast/dub/photo_cd_cdi.hpp` | `photo_cd_viewer_code`, `photo_cd_viewer_module`, `photo_cd_cdi_index`, `photo_cd_cdi_picture_name` and `photo_cd_cdi_picture`: the CD-i viewer and the DYUV pictures of a new Photo CD. See [photo-cd-viewer.md](photo-cd-viewer.md) |
| `deckcast/dub/vcd_cdi.hpp` | `vcd_player_module`, `vcd_cdi_index` and `vcd_cdi_folder`: the CD-i player and the play index for the `CDI` folder of a new Video CD. See [vcd-cdi-player.md](vcd-cdi-player.md) |
| `deckcast/dub/dsd_input.hpp` | `is_dsd_file`, `DsdPcm` and `read_dsd_as_pcm`: a DSF or DSDIFF file (plain DSD or DST, mono or stereo) as PCM, through the DSD to PCM converter of core. The CD master uses it for DSD tracks |
| `deckcast/dub/cd_copy.hpp` | `CopySource`, `CopySettings`, `CopyImage`, `CopyReport`, `check_temp_space`, `copy_cue_sheet`, `read_copy_image`, `read_drive_image`, `remove_copy_image`, `write_copies` and `copy_cd`: Copy CD through an image in the temporary folder, with one drive or two. A CD+G or CD+EG disc also gives `copy.cdg`, the R-W data of the whole disc, and the copies get it. See [cli.md](cli.md#copy-an-audio-cd) |
| `deckcast/dub/data_build.hpp` | `FileSystems`, `file_systems_name`, `parse_file_systems`, `parse_udf_revision`, `DataBuildSettings`, `DataBuildReport`, `BootImage`, `parse_boot_emulation`, `file_date` and `build_data_image`: a data image (`.iso` or `.udf`) from files and folders with `dc::fs::IsoBuilder` of core (ISO 9660, Joliet and UDF 1.02 to 2.60). See [cli.md](cli.md#data-images) |
| `deckcast/dub/data_session.hpp` | `DriveBlockSource`, `SessionTarget`, `read_session_target`, `SessionAppend`, `plan_data_session` and `append_data_session`: a new session on an appendable disc that keeps the files of the earlier sessions (`DataBuildSettings::previous` and `dc::fs::import_session` of core). See [cli.md](cli.md#add-a-session) |
| `deckcast/dub/data_burn.hpp` | `DataImage`, `read_data_image`, `is_data_image_name`, `DataBurnSettings` (with `layer_break` and `kBalancedLayerBreak`), `DataBurnResult`, `burn_data_image`, `describe_data_disc`, `DataVerify`, `verify_data_disc` and `describe_data_verify`: the burn of a data image (`.iso` or `.udf`) to a CD, DVD or BD with `dc::cd::write_data_disc` of core. See [cli.md](cli.md#data-discs) |
| `deckcast/dub/disc_verify.hpp` | `VerifySettings`, `DiscVerify`, `verify_against` and `verify_log`: the comparison of a written disc with its image, with the MD5 of both. `cue_burn.hpp` adds `verify_cue`, and `BurnSettings::verify` and `CopySettings::verify` verify each disc after its write. `cue_burn.hpp` also has `burn_subcode`, the R-W sub-channel of `CDG` tracks. See [cli.md](cli.md#verify-a-disc) |
| `deckcast/dub/cd_master.hpp` | `CdMasterSettings`, `CdMasterReport`, `master_cd` and `hdcd_check_summary`: an audio CD master from audio files, with dither or HDCD. See [cli.md](cli.md#cd-masters) |
| `deckcast/dub/cue_burn.hpp` | `CueBurnPlan`, `plan_cue_burn`, `read_cue_burn`, `burn_stream`, `BurnSettings`, `BurnReport` and `burn_cue`: an audio CD from a CUE sheet, written at once with the writer of core (`deckcast/cd/burn.hpp`). See [cli.md](cli.md#audio-cds-from-a-cue-sheet) |
| `deckcast/dub/drive_tools.hpp` | `DriveTool`, `DriveToolRequest`, `run_drive_tool`, `check_drive_tool`, `describe_capabilities`, `describe_region` and `hex_dump`: the drive tools of the window and of `drive` with the commands of core (`deckcast/cd/drive_tools.hpp`). See [cli.md](cli.md#drive-tools) |
| `deckcast/dub/media_state.hpp` | `MediaState`, `read_media_state`, `describe_media`, `erase_media`, `MediaCapacity`, `kMediaCapacities` and `smallest_media_for`: the capacities of the common blank discs (CD, DVD and BD, with layer 0 of dual-layer DVDs), the state of a writable disc (blank, appendable or closed, the sessions, the used and the free space) and the erasure of a CD-RW. See [cli.md](cli.md#erase-a-cd-rw) |
| `deckcast/dub/usb_write.hpp` | `UsbWriteMode`, `usb_write_mode_name`, `parse_usb_write_mode`, `UsbWriteSettings`, `UsbImageFacts`, `inspect_usb_image`, `describe_usb_image`, `UsbTarget`, `UsbDriveResult`, `UsbWriteResult`, `write_usb_image`, `write_usb_devices`, `describe_removable_drive` and `describe_usb_drive`: the write of an image to one or more removable drives as it is, or as a FAT32 drive that boots with UEFI (`dc::fs::write_fat32` and `dc::fs::make_mbr` of core), with the verify. The drive list and the raw drive access are in core (`deckcast/fs/removable_drive.hpp`). See [cli.md](cli.md#usb-drives) |
| `deckcast/dub/hdcd_scan.hpp` | `HdcdScan`, `hdcd_summary`, `hdcd_output_for` and `write_hdcd_wav`: HDCD on rips |
| `deckcast/dub/cue_sheet.hpp` | `CueTrackFile` and `make_cue_sheet` |
| `deckcast/dub/rip_session.hpp` | `RipSettings`, `TrackResult`, `RipReport`, `CtdbRepairReport`, `RipEvents`, `rip_album`, `rip_cdg_files` and `image_path` |
| `deckcast/dub/time_format.hpp` | `format_sector_time` ("m:ss.ff") and `format_size` |
| `deckcast/dub/version.hpp` | `version` and `program_name` |

## The steps of a rip

1. `read_disc()` reads the drive identity, the TOC, the CD-TEXT, and the Q sub-channel. It finds the pregap of each track, the ISRCs and the catalogue number with `dc::cd::scan_layout()`. When the scan fails, the rip continues with pregaps of 0, and the log tells why. It also looks for CD+G, CD+EG and CD+MIDI data (`detect_cdg()`). A disc with no audio track gets no scan: `DiscInfo::needs_image()` is true, and the program rips a disc image.
2. The program gets the album data: `album_from_release()` for a MusicBrainz release (`dc::net::MusicBrainzClient::lookup_disc()` with `to_disc_toc()`), `album_from_cd_text()`, or the text that the user types.
3. `fetch_accuraterip()` gets the AccurateRip database file of the disc, and `fetch_ctdb()` gets the CTDB entries. A disc that is not in a database is not an error.
4. `rip_album()` rips the tracks, writes the files, repairs them with the CTDB repair data when necessary, waits for the encodes, and checks the tracks against AccurateRip and CTDB. With `ctdb_submit`, it also makes the CTDB submission, which `submit_ctdb()` sends.
5. For a CD+G or CD+EG disc, `rip_cdg_files()` writes a `.cdg` file for each track. For a CD+MIDI disc, it writes a `.mid` file for each track with MIDI data.

When `AlbumMetadata::cover` has a cover, `rip_album()` puts it into the tags of each encoded file as the front cover (with `dc::tags`), and writes it into the folder of the rip as `cover.jpg` or `cover.png`. `fetch_cover_art()` gets the 500-pixel front cover of a MusicBrainz release from the Cover Art Archive. A cover that fails does not fail the rip: `RipReport::cover_error` and the log tell why.

See [discs.md](discs.md) for CTDB, read offsets, CD+G, CD+EG, CD+MIDI and disc images. See [HDCD](#hdcd) for HDCD discs.

## Gap modes

A track can have a pregap (index 0) before its start (index 1). `GapMode` sets the file that holds the pregap:

| Mode | The pregap of track N is | CUE sheet |
| --- | --- | --- |
| `append_to_previous` (default) | At the end of the file of track N-1 | The TRACK line and INDEX 00 of track N are in the file of track N-1. INDEX 01 is at 00:00:00 of file N |
| `leave_out` | In no file | A PREGAP line: players add silence |
| `append_to_next` | At the start of the file of track N | INDEX 00 at 00:00:00 and INDEX 01 after the pregap |

The pregap of track 1 and audio before track 1 (a hidden track) are not ripped in this version.

## The rip

For each audio track, `rip_album()` calls `dc::cd::rip_track()` on the TOC range of the track: from its index 1 to the index 1 of the next track. Thus each sector is read once, and the AccurateRip checksums do not change with the gap mode. The engine sends the audio of each sector to the file that the gap plan gives for it, and drops audio that is in no file.

- Each file is first a WAV file. The writer writes to `<name>.wav.part`, and gives the file its name when it is complete.
- When a file is complete, its encode job goes to a `dc::media::EncodeQueue`. Thus the encode of a track runs while the next track rips. After a good encode, the WAV file is removed (`keep_wav` keeps it).
- The CRCs of the log ("copy CRC") cover the audio in the file, so that you can check them against the file. The AccurateRip checksums cover the TOC range.
- A sector that does not give `min_reads` equal reads in `max_reads` reads is suspicious. The track is kept, and the report and the log give the sector.
- `cancel` stops the rip at the next block. The rip then fails with `conflict`, and the files of the track that was ripping are removed. The files of the tracks before it stay.
- A file that exists stops the rip before it reads the disc, with `conflict`, unless `overwrite` is set.

## Output files

The name of each track file comes from `name_pattern` and the tags (see `dc::media::expand_output_template()`). The default is `{album_artist}/{album}/{track:2} {title}`. The CUE sheet and the log are in the folder of the first track file, with the album title as their name. The text of the CUE sheet is the album data that the user sees and edits. The CUE sheet is written only for a rip of all tracks.

The tags have the FFmpeg names that `dc_media` writes: `artist`, `album_artist`, `album`, `title`, `track` ("3/12"), `disc`, `date`, `genre`, `composer`, and `ISRC`, `BARCODE`, `MUSICBRAINZ_ALBUMID`, `MUSICBRAINZ_TRACKID` and `MUSICBRAINZ_DISCID` when they are known.

## HDCD

An HDCD disc has control codes in the low bit of its 16-bit audio. A player with an HDCD decoder uses the codes to give about 20 bits of range. The rip engine uses the decoder of core (`dc::dsp::HdcdDecoder`) to find the codes. It does not change the rip.

- While a file is written, `HdcdScan` decodes its audio and counts the codes. After a CTDB repair, the engine scans the repaired audio again.
- `TrackResult::hdcd` holds the report of a file with HDCD: the codes, peak extension and the largest gain step. It is empty for a file without HDCD.
- The file keeps the audio of the disc, bit for bit. Thus the CRCs, AccurateRip and CTDB do not change.
- An encoded file with HDCD gets the tag `HDCD` with the value `Yes`.
- The log gives the tracks with HDCD, for example `Track 2: peak extension permanent, gain down to -6.0 dB, 812 codes`, or `HDCD: not found`.

With `RipSettings::hdcd_decode`, each file with HDCD also gets a decoded 24-bit file in the folder `HDCD 24-bit` next to it, with the same name:

- With a codec, the decoded file is a 24-bit FLAC file with the tag `HDCD` set to `Decoded`. The engine writes a 24-bit WAV file first (`write_hdcd_wav()`), encodes it, and removes it after a good encode (`keep_wav` keeps it).
- Without a codec, the decoded file is the 24-bit WAV file.
- The decoded level is 6 dB below the disc level when no code is active. Peak extension gives back the full level of the loud peaks.
- A file that exists is not replaced unless `overwrite` is set. A decoded file that fails does not stop the rip: `TrackResult::hdcd_error` and the log tell why, and `RipReport::ok()` is false.

Track 6 of the demo disc (`kDemoHdcdTrack`) is HDCD audio, made with the HDCD encoder of core, so that the window and its tests show HDCD.

Only a file with HDCD gets a decoded file. A track without codes on an HDCD disc keeps its 16-bit file only.

### HDCD masters

`master_cd()` makes an audio CD master from audio files with the mastering chain of core (`dc::mastering::master_album()`). With `CdEncoding::hdcd`, the last step is the HDCD encoder of core in place of the dither. The chain decodes each track again with the HDCD decoder and compares it with the float master: `CdMasterReport::mastering.hdcd` gives the result, and `hdcd_check_summary()` gives it in one line. The CUE sheet of an HDCD master has `REM COMMENT HDCD`. The tracks then go to WAV files, a CUE sheet and, if asked, a DDP fileset.

The window has no CD mastering page yet (milestone 6). The command-line program has the `master` command.

## Tests

The tests rip an emulated disc (`external/core/libs/cd/tests/emulated_disc.hpp`) of three tracks with pregaps. They check the sectors of each file in each gap mode, the read offset correction, the FLAC encode, the AccurateRip result, a rip of one track, a suspicious sector, a cancel and a file that exists. A fake HTTP client tests the AccurateRip download, the CTDB lookup, the CTDB repair data, the CTDB submission, the drive offset list and the cover download. The CTDB repair and offset tests are described in [discs.md](discs.md#tests). The FLAC test checks the front cover in the tags and the cover file. The CD+G and image tests use an emulated disc for raw reads (`libs/engine/tests/raw_disc.hpp`) with CD+G packs in each layout, sectors that read wrong once, sectors that always read differently, and sectors that fail. The demo disc has CD+G graphics, so the window tests rip `.cdg` files too. The CD+EG and CD+MIDI tests (`karaoke_test.cpp`) make discs with CD+G, CD+EG and MIDI packs, and with MIDI packs only. They check the kind, that a MIDI-only disc gets no `.cdg` files, and that each `.mid` file has the MIDI data of the sectors of its track file. The HDCD tests (`hdcd_scan_test.cpp` and `rip_session_test.cpp`) make HDCD audio with the HDCD encoder of core (`libs/engine/tests/hdcd_audio.hpp`). They rip a disc whose track 2 has HDCD, to WAV and to FLAC, and check the report, the tags, the log and the decoded files. `photo_cd_copy_test.cpp` opens the clean-room Photo CD disc image of core (through the CUE sheet and as a BIN file), and checks the thumbnails, the PNG and TIFF pixels against the SHA-256 values of the vectors, the size of each level, a single Image Pac, and the errors. `photo_cd_make_test.cpp` makes discs from PNG pictures (one portrait) and from an Image Pac, checks the EDC and the parity of each sector, opens each disc with `PhotoCdImage`, and compares the pictures with the sources. `photo_cd_cdi_test.cpp` checks the viewer module, the index, the fit of landscape and portrait pictures in the DYUV files, and that a new disc has the viewer, the index and the pictures in the `CDI` folder with the correct application identifier. `dsd_input_test.cpp` converts DSF and DSDIFF files from the PCM to DSD modulator of core back to PCM and compares them with the source, decodes a DSDIFF file with the DST frames of the core vectors to the same PCM as the plain DSD, checks the DSDIFF tags, the errors and a cancel, and masters a DSF track. `cue_burn_test.cpp` writes CUE sheets to the emulated CD writer of core (`external/core/libs/cd/tests/emulated_burner.hpp`) and compares the program area with the files, sample for sample. It checks one file with three tracks (indexes, flags, ISRC, catalogue number and CD-TEXT), one file for each track with the pregap at the end of the file before it and a file that does not end on a whole sector, BIN files (little-endian and big-endian) with `PREGAP` and `POSTGAP`, the test write, the write offset, another file extension, bad numbers, the refusals and copies. It also writes a disc with a WAV track and two CD+G tracks from a 2448-byte BIN file, and checks the audio and the R-W data of the sectors, and the refusals of `CDG` tracks. It writes a sheet of a rip with a `.cdg` file next to the WAV file of track 2, and checks the R-W data of the sectors of that file and the zero R-W data after the end of the `.cdg` file. `media_state_test.cpp` reads the state of a blank CD-RW and a closed CD-R of the emulated CD writer, checks the text of each state, and erases a CD-RW (quick and full) and refuses a CD-R. It also checks the order of the capacity table and the smallest disc for a size. `cd_copy_test.cpp` reads an emulated disc with pregaps, an index mark, an ISRC, a catalogue number and CD-TEXT to an image, and checks that the burn plan of its CUE sheet gives the same layout. It writes two copies with one drive (Dub asks for each disc) and compares them with the disc, stops the copies with two drives, checks the space check and a cancel, and verifies a copy. It copies a CD+G disc: `copy.cdg` has the packs of the disc (the packs of the last 2 sectors are zeros, because their delayed symbols are in the lead-out), each written sector has the R-W data of its packs, and a disc with no packs or `CopySettings::cdg` off gives no `copy.cdg`. `data_build_test.cpp` builds an ISO 9660, Joliet and UDF 2.01 image of a folder and reads it back with the ISO 9660 reader of core and `read_data_image`, builds a UDF 2.50 image of two sources, builds a bootable image with a BIOS and a UEFI boot image and checks the catalog, builds a hybrid image and checks the partition table, and checks the refusals and a cancel. `data_burn_test.cpp` makes an ISO 9660 image with the builder of core, reads its label and size, refuses a file that is not whole sectors, burns it to an emulated CD-R and DVD+R and compares the sectors with the file, writes two copies to BD-R (one appendable), stops the copies, sets the layer break of a DVD+R DL (and no break for a balanced break of small data or a disc with one layer), and checks the refusals and a cancel. It verifies a burned disc (the MD5 of the disc and of the image agree), then finds a sector that cannot be read and a sector with different data, and does not verify a test write. `drive_tools_test.cpp` runs each tool on the emulated writer of core: the facts of the drive (profiles, page 2Ah and the region), the tray lock, the close functions, the read speed, a region change, a BD-RE format, and the hexadecimal dump of a written sector. `data_session_test.cpp` writes a first session and leaves the disc open, then adds a second session with a new file and a changed file to the emulated CD-R and DVD+R, and reads the last volume back from the drive: it has the old file, the changed file and the new file. It also checks the refusals: a blank disc, UDF, a session that does not fit and a closed disc. `disc_verify_test.cpp` verifies an emulated disc that is the same as the image, a disc with a sector that always reads wrong, a disc with a shift of 30 samples, and the read offset correction of +30 and -30 samples (the two MD5 values agree). It checks the refusals and a cancel, and writes a CUE sheet with `--verify` to the emulated CD writer with READ CD (`libs/engine/tests/reading_burner.hpp`), then verifies it again with `verify_cue`. `cd_master_test.cpp` masters test audio to HDCD with a DDP fileset (the rip scan finds HDCD in the WAV files), and with dither, and checks the errors.

## Benchmarks

`dub_engine_bench` measures the time format, the gap plan of 99 tracks, the WAV writer (10 s of audio), and the rip of 10 s from the emulated disc, with WAV output and with the FLAC encode. It also measures the `.cdg` files of one minute, the `.mid` files of one minute of dense CD+MIDI data (`BM_RipMidiMinute`, about 146 ms in Debug, the same as the `.cdg` files), and a disc image of one minute, the HDCD scan and the decoded WAV file of 10 s of HDCD audio, the copy of a 10 s SACD image to DSF, DSDIFF and FLAC, a CD master of 10 s with dither and with HDCD (`BM_MasterCd10Seconds`), the PNG file of a 16Base Photo CD picture (`BM_PhotoCdPng16Base`), and a new Photo CD disc image from two pictures at Base (`BM_PhotoCdMakeTwoPictures`, about 0.5 s in Debug), the DYUV file of one 16Base picture for the CD-i viewer (`BM_PhotoCdCdiPicture`, about 0.28 s in Debug), the conversion of a 10 s stereo DSD64 file to 44.1 kHz PCM (`BM_DsdFileToPcm10Seconds`, about 1.9 s in Debug), the audio stream of a CUE sheet burn with a 30 s WAV file (`BM_CueBurnStream30Seconds`, about 67 ms in Debug), the audio stream and the R-W sub-channel of a 30 s CD+G BIN file (`BM_CueBurnCdg30Seconds`, about 3 ms in Debug), the copy image of 10 s of an emulated disc (`BM_CopyImage10Seconds`, about 185 ms in Debug), the verification of 10 s of an emulated disc with the two MD5 values (`BM_VerifyDisc10Seconds`, about 110 ms in Debug), the burn of a 16 MiB data image file to an emulated DVD+R (`BM_BurnDataImage16MiB`, about 10 ms in Debug), the write of a 16 MiB image to two USB drives in memory with the verify (`BM_UsbWrite16MiBTwoDrives`, about 0.9 s in Debug), and a UEFI USB drive from a 16 MiB ISO of 200 files with the verify (`BM_UsbUefi16MiB`, about 0.7 s in Debug). Core measures the FAT32 writer (`BM_Fat32Write`). Core measures the Photo CD decode, the Image Pac encode and the raw sectors. Core measures the CTDB checksums.
