# The command-line program

`deckcast-dub-cli` rips and writes audio CDs without a window. It uses the same rip engine as the window program. Use it in scripts, on computers with no window system, and to test a drive.

## Commands

| Command | Effect |
| --- | --- |
| `rip` | Rips the disc. This is the command when you give only options |
| `info` | Shows the disc: the kind (audio, CD+G, CD+EG, CD+MIDI, CD-i, data), the TOC, the pregaps, the ISRCs, the disc IDs, the album data and the MusicBrainz releases |
| `drives` | Lists the CD drives |
| `offset` | Finds the read offset of the drive: from the AccurateRip drive offset list, and with the disc in the drive. See [discs.md](discs.md#read-offsets) |
| `version` | Shows the version, the source code URL, the licence and the third-party components. `--version` does the same |
| `licenses` | Shows the full licence text and the notice of each third-party component. `--licenses` does the same |
| `sacd IMAGE` | Copies the tracks of an SACD image (ISO) to DSF, DSDIFF or FLAC files. See [discs.md](discs.md#sacd-images) |
| `capture ACTION CAPTURE [FILE]` | Decodes the raw capture of a LaserDisc or a VHS tape. Shows a decoded LaserDisc or tape capture, and exports its video, sound, frames and digital track. See [LaserDisc and tape captures](#laserdisc-and-tape-captures) |
| `photocd-make PICTURE...` | Makes a Photo CD disc image (BIN and CUE) from pictures and folders of pictures. See [Photo CDs](#photo-cds) |
| `photocd IMAGE` | Copies the pictures of a Photo CD image (CUE, BIN or ISO), or one Image Pac file (`IMGnnnn.PCD`), to PNG or TIFF files. See [Photo CDs](#photo-cds) |
| `master FILE...` | Masters audio files to an audio CD master: 16-bit WAV files and a CUE sheet, with dither or HDCD, and a DDP fileset if asked. See [CD masters](#cd-masters) |
| `cd-project INPUT...` | Opens a CD mastering project, a CUE sheet or audio files. Shows the track list and the disc check, then exports a DDP fileset or WAV and CUE, and saves the project. See [CD projects](#cd-projects) |
| `dsd ACTION PROJECT` | Makes or changes an SACD album project (DSD mastering) and writes the DSDIFF Edited Master of an area, the SACD disc image, the CD layer and the SA-CD audio DVD. See [SACD projects](#sacd-projects) |
| `dvda FOLDER FILE...` | Makes a DVD-Audio disc: the `AUDIO_TS` folder of LPCM groups and a disc image. See [DVD-Audio](#dvd-audio) |
| `vcd ACTION PROJECT` | Makes or changes a Video CD or Super Video CD project, and writes the disc image. `vcd make BIN VIDEO...` makes the image from video files. See [Video CD projects](#video-cd-projects) |
| `burn CUE` | Writes an audio CD from a CUE sheet with WAV, FLAC or BIN files. See [Audio CDs from a CUE sheet](#audio-cds-from-a-cue-sheet) |
| `build PATH...` | Makes a data image (`.iso` or `.udf`) from files and folders, with ISO 9660, Joliet and UDF. See [Data images](#data-images) |
| `burn ISO` | Writes a data image (`.iso` or `.udf`) to a CD, DVD or BD. See [Data discs](#data-discs) |
| `burn IMAGE` | Writes a disc image (CloneCD, Alcohol 120%, Nero, DiscJuggler, DMG, Toast, CDR, or a CUE sheet with data tracks) to a CD, with all its sessions and tracks. See [Disc images to a CD](#disc-images-to-a-cd) |
| `copy` | Copies an audio CD: reads it to an image in the temporary folder, then writes the copies. See [Copy an audio CD](#copy-an-audio-cd) |
| `verify CUE` | Compares the disc in the drive with a CUE sheet, sector by sector, and gives the MD5 of the image and of the disc. See [Verify a disc](#verify-a-disc) |
| `media` | Shows the writable disc in the drive: blank, appendable or closed, CD-R or CD-RW, the sessions, the tracks, and the used or free space. See [Erase a CD-RW](#erase-a-cd-rw) |
| `erase` | Erases the CD-RW in the drive. See [Erase a CD-RW](#erase-a-cd-rw) |
| `drive` | Runs a drive tool: shows the drive, locks the tray, closes a track, a session or the disc, sets the read speed or the DVD region, formats a BD-RE, or shows a sector. See [Drive tools](#drive-tools) |
| `usb` | Lists the USB drives and memory cards, or writes an image to one or more of them and verifies each drive. See [USB drives](#usb-drives) |
| `convert IMAGE OUTPUT` | Converts a disc image to another container, with checksum files if asked. See [Convert a disc image](#convert-a-disc-image) |
| `read OUTPUT` | Reads the disc in the drive to an image file, with retries and a log. See [Read a disc to an image](#read-a-disc-to-an-image) |
| `convert-audio FILE...` | Converts audio files to another format. See [Convert audio files](#convert-audio-files) |
| `check-image IMAGE` | Gives the checksums of each track of a disc image, and checks them against DAT files of Redump, TOSEC or No-Intro. See [Check a disc image](#check-a-disc-image) |
| `checksum PATH...` | Writes checksum files for files, groups of files and folders, or checks the files of checksum files with `--check`. See [Checksum files](#checksum-files) |
| `forensic-mode [ACTION]` | Stops the system from mounting the USB drives and memory cards that you connect (`on`), permits it again (`off`), or shows the state (`status`, the default). See [forensic-mode-details.md](forensic-mode-details.md#on-the-command-line) |
| `file-types [ACTION]` | Shows (`status`, the default), adds (`install`) or removes (`remove`) the connection of the Dub projects and the disc images to the window program. See [file-types.md](file-types.md) |
| `menus [ACTION]` | Shows (`status`, the default), adds (`install`) or removes (`remove`) the right-click menu items of the file managers. See [file-manager.md](file-manager.md) |
| `scan` | Examines a folder and tells the tasks that agree with it. See [Examine a folder](#examine-a-folder) |
| `samples FILE...` | Saves the samples of E-mu sampler files (E4 banks, Emulator X banks and sample files) as WAV files. See [E-mu samples](#e-mu-samples) |
| `floppy ACTION IMAGE` | Makes or changes a FAT floppy image (IMA, IMG, VFD, FLP, DSK, ST, MSA, IMZ, SCP, D88, FDI or a KryoFlux dump), or reads or writes a disk with a Greaseweazle adapter. See [Floppy images](#floppy-images) |
| `partition ACTION TARGET` | Reports, views the MBR of, changes, grows, shrinks, formats, checks or repairs the partitions of a USB drive, a memory card or a disk image file. See [partitions.md](partitions-details.md#on-the-command-line) |
| `volume ACTION TARGET [ARG...]` | Adds files and folders of the computer (`add`), makes folders (`mkdir`), renames (`rename`) and deletes (`delete`) on a FAT, exFAT or NTFS volume of a USB drive, a memory card or a disk image file. See [usb-file-changes-details.md](usb-file-changes-details.md#on-the-command-line) |
| `wipe TARGET [PATH...]` | Writes over files and folders, deleted files (`--deleted`) or the free space (`--free-space`) of a FAT, exFAT or NTFS volume of a USB drive, a memory card or a disk image file. See [secure-file-erase-details.md](secure-file-erase-details.md#on-the-command-line) |
| `help` | Shows the options |

## Options

Run `deckcast-dub-cli help` for the full list. The most important options are:

| Option | Effect |
| --- | --- |
| `--drive DEV` | The drive: `/dev/sr0` on Linux, `D:` on Windows. The default is the first drive |
| `--out DIR` | The output folder. The default is the current folder |
| `--format F` | `flac` (default), `wav`, `alac`, `mp3`, `aac`, `opus` or `vorbis` |
| `--gaps M` | `previous` (default), `leave-out` or `next`. See [engine.md](engine.md#gap-modes) |
| `--offset N` | The read offset correction of the drive, in samples. Without it, the program uses the AccurateRip drive offset list, or 0 when the drive is not in the list |
| `--no-offset-list` | Do not use the drive offset list |
| `--tracks LIST` | The tracks to rip, for example `1,3-5` |
| `--release N` | The MusicBrainz release to use, as `info` numbers them |
| `--library` | Add the files to the shared DeckCast library and record the rip. Without this option or `--database`, the program uses no database. See [library.md](library.md) |
| `--database FILE` | Add the files to the library in a SQLite database file that exists, and record the rip |
| `--test-and-copy` | Read each track two times and compare the CRCs. The exit status is 2 when a track differs. See [engine.md](engine.md#test-and-copy) |
| `--no-ctdb` | Do not check the rip against the CUETools database (CTDB) |
| `--no-ctdb-repair` | Do not repair the rip with the CTDB repair data |
| `--ctdb-submit` | Send a good rip to CTDB: the checksums and the repair data, with no audio and no personal data. See [discs.md](discs.md#ctdb-submission) |
| `--no-cdg` | Do not write `.cdg` and `.mid` files for a CD+G, CD+EG or CD+MIDI disc |
| `--hdcd-decode` | Also write a decoded 24-bit file of each HDCD track, in the folder `HDCD 24-bit`. See [engine.md](engine.md#hdcd) |
| `--image` | Rip a disc image (BIN, CUE, SUB and CDT) of all sessions and no track files. A CD-i disc or a disc with no audio always gets an image. See [discs.md](discs.md) |
| `--no-sub` | Do not write the SUB file of a disc image |

Ctrl+C stops the rip at the next block. The files of the track that was ripping are removed.

### SACD images

`deckcast-dub-cli sacd IMAGE` uses `--out`, `--pattern`, `--tracks`, `--level` and `--overwrite` as a rip does, and these options:

| Option | Effect |
| --- | --- |
| `--format F` | `dsf` (default), `dsdiff` or `flac`. For an area with DST frames, `dsdiff` keeps the frames, and `dsf` and `flac` decode them |
| `--multichannel` | Copy the multi-channel area. The default is the stereo area |
| `--rate N` | The FLAC sample rate: `88200` (default) or `176400` |

For example: `deckcast-dub-cli sacd album.iso --format flac --out ~/Music`. Ctrl+C stops the copy, and the file of the track that was copying is removed.

### Photo CDs

`deckcast-dub-cli photocd IMAGE` uses `--out`, `--tracks` (the picture numbers), `--overwrite` and `--quiet` as a rip does, and these options:

| Option | Effect |
| --- | --- |
| `--format F` | `png` (default) or `tiff` |
| `--size S` | `base16` (192 x 128), `base4` (384 x 256), `base` (768 x 512, default), `4base` (1536 x 1024) or `16base` (3072 x 2048). A picture that does not have the size gives its largest size |
| `--color C` | `kodak` (default): the display colours of Kodak. `srgb`: the scene colours in sRGB |
| `--stored` | Keep the stored orientation. The default turns each picture upright with its rotation code |

IMAGE is a CUE sheet, a raw BIN file (2352-byte sectors) or an ISO file. A file that ends with `.pcd` is one Image Pac: Dub writes one picture file with the same name. Each picture file gets the name of its Image Pac, for example `IMG0001.png`. For example: `deckcast-dub-cli photocd disc.cue --size 16base --format tiff --out ~/Pictures`. The exit status is 2 when a coded row of a picture did not decode (the lower resolution is in its place).

`deckcast-dub-cli photocd-make PICTURE...` makes a new Photo CD disc image. Each PICTURE is a JPEG, PNG, BMP, GIF or TGA file, an Image Pac (`.pcd`), or a folder: Dub takes the pictures of a folder in the order of their names. It uses `--out` (the folder of the disc image), `--overwrite` and `--quiet`, and these options:

| Option | Effect |
| --- | --- |
| `--size S` | The largest size on the disc: `base` (768 x 512), `4base` (1536 x 1024) or `16base` (3072 x 2048, default) |
| `--color C` | `kodak` (default) or `srgb`, as for `photocd` |
| `--name FILE` | The name of the BIN file (default: `PHOTO_CD.BIN`). The CUE sheet gets the same name |
| `--serial S` | The disc serial in `INFO.PCD`, 1 to 12 characters (default: `DUB` and the time) |
| `--cdi-hold N` | The time of each picture in the CD-i slideshow, 0 to 3600 seconds. 0 shows the next picture only after a click (default: 8) |
| `--no-cdi` | Leave out the CD-i viewer. A CD-i player then cannot show the disc |

For example: `deckcast-dub-cli photocd-make ~/Pictures/Trip --out ~/Discs --name TRIP.BIN`. The program writes the paths of the BIN and CUE files.

### LaserDisc and tape captures

`deckcast-dub-cli capture` opens decoded captures of Dub, ld-decode and vhs-decode, and decodes the raw capture of a LaserDisc, a VHS tape or an S-VHS tape. CAPTURE is a `.tbc` or `.cvbs` file. RAW is an `.ldf`, `.lds`, `.flac`, `.s16`, `.u16`, `.s8` or `.u8` file. See [captures.md](captures.md).

| Action | Function |
| --- | --- |
| `info CAPTURE`, `info RAW` | Shows the system, the length, the sounds and the digital track |
| `chapters CAPTURE` | Shows the first frame of each chapter of a LaserDisc |
| `export CAPTURE FILE` | Writes FILE. Its extension selects the export |
| `decode RAW FILE.tbc` | Decodes a raw capture to a set of files that the other actions open |

| Extension of FILE | Export |
| --- | --- |
| `.mkv` | The video in FFV1 (lossless) with all the sounds |
| `.mov` | The video in ProRes 422 HQ with all the sounds |
| `.png`, `.tiff` | One frame |
| `.wav`, `.flac` | One sound |
| `.cue` | The digital track of a LaserDisc as a CUE sheet with a BIN file |

| Option of `export` | Function |
| --- | --- |
| `--first N`, `--count N` | The first frame (from 1) and the number of frames. The default is the full capture |
| `--picture N` | Starts at a picture number of a CAV disc |
| `--sound N` | The analogue sound to write, from 1 |
| `--digital` | Writes the digital sound in place of an analogue sound |
| `--no-colour` | Writes a grey picture |
| `--no-sound` | Leaves the sounds out of a video |
| `--overwrite`, `--quiet` | As for a rip |

For example: `deckcast-dub-cli capture export disc.tbc disc.mkv`. The exit status is 2 when the export is complete but has a warning, for example for damaged sectors.

| Option of `decode` | Function |
| --- | --- |
| `--start S`, `--length S` | The seconds of the capture to go over, and the seconds to decode. The default is the full capture |
| `--medium laserdisc`, `--medium vhs`, `--medium svhs` | The medium. The default is to find it |
| `--system ntsc`, `--system pal`, `--system pal-m` | The television system. The default is to find it |
| `--long-play` | For an NTSC tape with the speed LP: gives the colours their correct strength |
| `--rate N` | The sample rate in MHz, from 16 to 200. The default is the rate of the file, or 40 |
| `--no-sound` | Does not write the analogue sound |
| `--no-digital` | Does not write the digital track |
| `--threads N` | The number of threads. The default is the number of the processor |
| `--overwrite`, `--quiet` | As for a rip |

For example: `deckcast-dub-cli capture decode disc.ldf disc.tbc --length 10`.

### CD masters

`deckcast-dub-cli master FILE...` decodes the files (one track each, in order). A DSD file (`.dsf`, `.dff`, `.dsdiff`, plain DSD or DST, mono or stereo) goes through the DSD to PCM converter of core, so each track keeps its exact start and end. Then the program masters them as one album with the mastering chain of core, and writes `01 Title.wav`, `02 Title.wav` and `album.cue` into `--out`. It uses `--out`, `--overwrite` and `--quiet`, and these options:

| Option | Effect |
| --- | --- |
| `--hdcd` | Make HDCD in place of the 16-bit dither. The program decodes the result with the HDCD decoder and compares it with the master |
| `--lufs N` | The album loudness in LUFS, -30 to -5. The default is -14. For HDCD, the loudness is for the decoder output |
| `--keep-level` | Do not change the loudness. Only the limiter operates |
| `--pause S` | The silence between two tracks, in seconds (0 to 60). The default is 2 |
| `--ddp DIR` | Also write a DDP 2.00 fileset with the PQ sheet, for replication |
| `--album T`, `--artist A` | The album title and artist. The default is the tags of the first file |

The program writes the loudness, the true peak and the gain. With `--hdcd` it also writes the check, for example:

```
HDCD: 56 codes, gain down to -6.0 dB, decoder difference -107.4 dBFS RMS, -93.8 dBFS peak, -3.4 LUFS without a decoder
```

The decoder difference is small but not 0: the 20-bit noise floor, the first 47 samples before the first code, the gain ramps and the top of peak extension. "Without a decoder" is the loudness on a normal CD player, which is higher for a quiet master. Each track must be 4 s or longer. The exit status is 2 when the limiter could not reach the loudness, when the DDP conversion clipped samples, or when the HDCD check found a problem.

For example: `deckcast-dub-cli master 01.flac 02.flac --hdcd --out master --ddp master/ddp`.

### CD projects

`deckcast-dub-cli cd-project INPUT...` opens a CD mastering project (milestone 6). The input is one of these:

- one project file (`.dubcd`). The program decodes its media files. Relative paths are relative to the folder of the project file.
- one CUE sheet. The program decodes each FILE and makes the timeline from the sheet: the tracks, the pauses (INDEX 00 and PREGAP), INDEX 02 and up, the text, the ISRCs, the catalogue number and the flags.
- audio files (also DSF and DSDIFF). Each file goes after the last file, with the pause between them, and gets a track marker. The title and the performer come from the tags.

The program writes the track list (number, start, length, pause, indexes, ISRC, title and performer) and "Project Time Remaining". Then it writes each error and warning of the Red Book check. It uses `--quiet`, and these options:

| Option | Meaning |
| --- | --- |
| `--ddp DIR` | Write a DDP 2.00 fileset with the PQ sheet |
| `--wav DIR` | Write one 16-bit WAV file and a CUE sheet. `--name` gives their name (default `disc`) |
| `--save FILE` | Save the project. Media files in the folder of the project, or below it, get relative paths |
| `--time-format F` | The time format of the track list: `cd-time` (default), `smpte-24`, `smpte-25`, `smpte-2997-nd`, `smpte-2997-df`, `smpte-30`, `samples`, `seconds` or `time` |
| `--cd-minutes N` | The target disc length, 1 to 99 minutes (default: 74) |
| `--pause S` | The pause between audio files, in seconds (default: 2) |
| `--master-lufs N` | Run the mastering chain of core over the whole program before the export, to this loudness (-30 to -5 LUFS) |
| `--hdcd` | With `--master-lufs`: HDCD in place of the 16-bit dither |
| `--no-clip-check` | Export also when the clip check finds clips |

Before an export, the program checks the program for clips: 3 full-scale samples in a row. A clip stops the export, unless `--no-clip-check` is set or the mastering chain runs. A disc with errors is not exported. The exit status is 2 when the disc has errors.

For example: `deckcast-dub-cli cd-project 01.flac 02.flac --pause 1 --save album.dubcd --ddp ddp`.

### Audio CDs from a CUE sheet

`deckcast-dub-cli burn album.cue` writes an audio CD at once (DAO) in the drive of `--drive`. The CUE sheet can have one file for the disc or one file for each track. A file can be WAV, FLAC or another audio format that FFmpeg reads (FILE type `WAVE`), or raw 16-bit samples (`BINARY` little-endian, `MOTOROLA` big-endian). A CD+G disc comes from a `BINARY` file with `TRACK nn CDG`: each sector has 2448 bytes, 2352 bytes of audio and 96 bytes of R-W sub-channel data (four packs, as in a `.cdg` file). All tracks of that file must be `CDG` tracks. The other tracks of the disc get no R-W data. A rip of a CD+G disc also writes CD+G graphics: when an audio file has a `.cdg` file with the same name next to it, the R-W data of its sectors comes from that file. So `burn` writes a CD+G rip back to a CD+G disc.

Before the write, the program decodes each file one time. This finds the exact length of each file, and it finds a bad file before the disc is used. The disc gets:

- The tracks, the pregaps (`INDEX 00` and `PREGAP`), `POSTGAP` and the index marks (`INDEX 02` and up).
- The ISRCs, the catalogue number (`CATALOG`), and the flags `PRE` (pre-emphasis) and `DCP` (copy permitted).
- CD-TEXT from the `CDTEXTFILE` file (CD-TEXT packs of 18 bytes, with or without a header of 4 bytes), or from the `TITLE`, `PERFORMER` and `SONGWRITER` lines when the sheet has no `CDTEXTFILE`, or the file is bad.
- The CD+G graphics of `CDG` tracks in the R-W sub-channel. The drive must write raw sub-channel data in disc-at-once mode.

The program tells you when it changes the sheet. For example, it uses `album.flac` when the sheet gives `album.wav` and only the FLAC file is there. It also adds silence to a file that does not end on a whole sector, and converts a file that is not 44.1 kHz stereo. It does not write data tracks, a hidden track before index 1 of track 1, or a track shorter than 4 s.

It uses `--drive` and `--quiet`, and these options:

| Option | Effect |
| --- | --- |
| `--copies N` | The number of discs to write, 1 to 99. The default is 1. Before each next disc, the program opens the tray and waits for Enter. Ctrl+D stops the copies |
| `--write-speed X` | The write speed, 1 to 99 times 1x. The default is the fastest speed of the drive |
| `--test` | Simulate the write. The drive does all steps with the laser at read power, and the disc stays blank |
| `--write-offset N` | The write offset of the drive in samples, -5880 to 5880. The default is 0 |
| `--no-cd-text` | Do not write CD-TEXT |
| `--no-cdg` | Do not write the CD+G graphics of a `.cdg` file next to an audio file |
| `--eject` | Open the tray after the last disc |
| `--verify` | Read each disc again after its write and compare it with the image. See [Verify a disc](#verify-a-disc) |
| `--verify-offset N` | The read offset of the drive for the verification, in samples. The default is `--offset`, or 0 |

For example: `deckcast-dub-cli burn album.cue --copies 2 --write-speed 16`.

A write that stops (Ctrl+C, a failure of the drive or of a file) gives a CD-R that you cannot use. The exit status is 2 when you stop the copies before the last disc, or when a verified disc is not the same as the image.

### Data images

`deckcast-dub-cli build PATH...` makes a data image from files and folders. When you give one folder, its contents go into the root folder of the image. Else each file and folder goes into the root folder with its name. The image keeps the date of each file and folder. It uses `--out` (the folder of the image), `--overwrite` and `--quiet`, and these options:

| Option | Effect |
| --- | --- |
| `--preset mp3` | A disc for MP3 players: `--fs iso+joliet`, `--iso-level 1`, a play number in front of each file name (`01 - `), and warnings for folders deeper than 8 levels, too many folders or files, and VBR files. The ID3 tags stay. Options after `--preset` change it. See [mp3-discs.md](mp3-discs.md) |
| `--label L` | The volume label. The default is the name of the one folder, else `DATA` |
| `--name FILE` | The name of the image file. The default is the label with `.iso`, or with `.udf` for UDF alone |
| `--fs F` | The file systems: `iso`, `iso+joliet`, `iso+joliet+udf`, `iso+udf` (the default) or `udf` |
| `--udf R` | The UDF revision: `1.02` (the default), `1.50`, `2.00`, `2.01`, `2.50` or `2.60`. From 2.50, the folders are in a metadata partition |
| `--iso-level N` | The ISO 9660 level: `1` (8.3 names, the default), `2` (31 characters) or `3`. Only level 3 takes files of 4 GiB and more |
| `--system T`, `--volume-set T`, `--publisher T`, `--preparer T`, `--application T` | The text fields of the volume header. The default preparer and application are "DeckCast Dub" |
| `--copyright-file F`, `--abstract-file F`, `--bibliographic-file F` | The files of the volume header. Give the name of a file in the root folder of the image |
| `--created D`, `--modified D`, `--expires D`, `--effective D` | The dates of the volume header, as `YYYY-MM-DD`, `YYYY-MM-DD HH:MM` or `YYYY-MM-DD HH:MM:SS` in local time. The default is now, and no expiry |
| `--boot FILE` | Make the disc bootable on a BIOS computer with this boot image (El Torito). The image is on the disc but not in the folders |
| `--boot-efi FILE` | Make the disc bootable on a UEFI computer with this image, usually a FAT image with `EFI/BOOT/BOOTX64.EFI`. The firmware loads the whole image |
| `--boot-emulation E` | The emulation of the BIOS image: `none` (the default), `1.2`, `1.44` or `2.88` (a floppy image of that size), or `hd` (a hard disk image) |
| `--boot-segment HEX` | The load segment of the BIOS image. The default is `07C0` |
| `--boot-sectors N` | The 512-byte sectors that the BIOS loads, with no emulation. The default is 4 |
| `--boot-id TEXT` | The developer ID in the boot catalog, up to 24 characters |
| `--boot-info-table` | Write the boot information table into the BIOS image, as ISOLINUX needs |
| `--hybrid` | Also make the image bootable from a USB drive: write a partition table into the first 512 bytes. The UEFI image becomes the EFI system partition. Needs `--boot-efi` or `--hybrid-code` |
| `--hybrid-code FILE` | The BIOS boot code of a USB drive, such as `isohdpfx.bin` of SYSLINUX (432 to 512 bytes). Sets `--hybrid`. Needs `--boot` |

For example: `deckcast-dub-cli build ~/Holiday --out ~/Discs --fs iso+joliet+udf --udf 2.01`, or for a bootable disc `deckcast-dub-cli build ~/rescue --boot ~/rescue-boot/isolinux.bin --boot-info-table --boot-efi ~/rescue-boot/efi.img --hybrid-code ~/rescue-boot/isohdpfx.bin`. The program writes the path of the image. Write the image to a disc with `burn`.

For a disc for MP3 players: `deckcast-dub-cli build ~/Music/Car --preset mp3`. The program writes each warning on a line that starts with `Warning:`. Burn the image without `--keep-open`, so that the disc has one closed session.

### Convert a disc image

`deckcast-dub-cli convert IMAGE OUTPUT` reads a disc image and writes it as another container. The input can be each image that core reads: ISO, BIN/CUE, CloneCD (CCD), Alcohol 120% (MDS), Nero (NRG), DiscJuggler (CDI), Toast, CDR, DMG (with raw, zlib, bzip2, LZFSE or LZMA chunks), the compressed ISOs (CSO, ZSO, JSO, DAX, ISZ, GZ, BZ2, ZIP), the virtual disks (VHD, VHDX, VMDK, VDI, QCOW and QCOW2), the scrambled CD dumps of redumper (SCRAM and SCRAP) and DiscImageCreator (SCM), and the IsoBuster images (IBP and IBQ) and debug dumps (IBDAT and IBADR). Keep the companion files of a scrambled dump next to it (`.fulltoc`, `.toc` and `.subcode`, or `.ccd` and `.sub`): they give the tracks. A sector that is missing from an IsoBuster image reads as zeros. The extension of OUTPUT selects the container. The conversion does not change the input files. It uses `--overwrite` and `--quiet`, and these options:

| Option | Effect |
| --- | --- |
| `--format F` | The output container, when the extension does not tell it: `bin-cue`, `ccd`, `mds`, `nrg`, `cdi` (DiscJuggler 3.5), `ibp` (IsoBuster), `iso`, `toast`, `cdr`, `dmg` (zlib chunks), `dmg-raw` (no compression), `dmg-bzip2`, `dmg-lzfse` (macOS 10.11 and later) `dmg-lzma` (macOS 10.15 and later), `cso`, `zso`, `dax`, `gz`, `bz2`, `zip`, `vhd`, `vhdx`, `vmdk`, `vdi` or `qcow2`. A `.dmg` OUTPUT without `--format` gets zlib chunks |
| `--checksum LIST` | Also write checksum files of the output files. LIST has names with commas, or `all`: `crc16` (CRC-16/ARC), `crc32` (an SFV file), `crc32c` (CRC-32C), `crc64` (CRC-64/XZ), `adler32`, `xxh3` (XXH3-64, as `xxhsum -H3`), `xxh128` (XXH3-128, as `xxhsum -H2`), `md5`, `ed2k` (eDonkey and eMule), `sha1`, `sha224`, `sha256`, `sha384`, `sha512`, `sha512-256`, `sha3-256`, `sha3-512`, `blake2s`, `blake2b` (as `b2sum`) and `blake3` (as `b3sum`). Each file is OUTPUT with the extension of its kind: `.crc16`, `.sfv`, `.crc32c`, `.crc64`, `.adler32`, `.xxh3`, `.xxh128`, `.md5`, `.ed2k`, `.sha1`, `.sha224`, `.sha256`, `.sha384`, `.sha512`, `.sha512-256`, `.sha3-256`, `.sha3-512`, `.b2s`, `.b2` and `.b3` |
| `--md5`, `--sha1`, `--sha256` | The same as `--checksum md5`, `sha1` or `sha256` |
| `--checksums` | Write all twenty checksum files |
| `--password PW` | The password of an encrypted input DMG (also a sparse image or a sparse bundle). Without it, the program asks for the password and does not show the typed characters |
| `--new-password PW` | Encrypt a DMG output with this password: AES-256, or AES-128 with `--aes 128`. hdiutil opens these images |
| `--aes N` | The AES key of an encrypted DMG output: `128` or `256` (default) |

BIN/CUE, CloneCD, Alcohol 120%, Nero, DiscJuggler and IsoBuster keep all sessions and tracks. DiscJuggler does not keep the sub-channel, the ISRC codes, the catalogue number, index 2 and higher, or CD-TEXT. IsoBuster (an IBP file and an IBQ file next to it) does not keep the sub-channel, the ISRC codes, the catalogue number, or index 2 and higher. ISO, Toast, CDR, DMG, the compressed ISOs and the virtual disks keep only the user data of the first data track. The virtual disks are dynamic: the blocks of zeros are not stored. Before the conversion, the program tells what the output does not keep, for example the sub-channel, CD-TEXT or the other tracks. For example: `deckcast-dub-cli convert game.nrg game.cue --checksum crc32,sha256,blake3`. One read of each output file gives all the selected digests.

### Files of a disc image

`deckcast-dub-cli files IMAGE [PATH]` lists a folder of a disc image (default: the root folder). `deckcast-dub-cli extract IMAGE [PATH...]` writes files and folders of the image into the folder of `--out` (default: the current folder). Without a PATH, `extract` writes all files. The image can be each container that `convert` reads. The program does not change the image.

Put `--disc` in the place of IMAGE to read the disc in the drive (CD, DVD or BD). `--drive` selects the drive. For example: `deckcast-dub-cli files --disc /DOCS --drive /dev/sr1`. The program reads the full TOC to find the sessions. When the drive does not give the full TOC, the program reads the session information and opens only the last session.

The program opens the last session that has a data track, because that session also holds the files of the earlier sessions. On a UDF bridge volume it reads UDF. On an ISO 9660 volume it reads the Rock Ridge names, then the Joliet names, then the ISO 9660 names. When a disc has more than one file system, `files` names each one with its number: ISO 9660, Rock Ridge, each Joliet descriptor, ISO 9660:1999, UDF, and HFS or HFS+. `--file-system` opens one of them. For example: `deckcast-dub-cli files disc.cue --file-system 1`. A Mac disc with only HFS (Mac OS Standard) opens as HFS. A hybrid Mac and PC disc (ISO 9660 and HFS in an Apple partition map) opens as ISO 9660, or as HFS with `--hfs`. An HFS name that has `/` shows `:` in its place, as the Finder shows it. `extract` writes the data fork of each HFS file; it does not write the resource fork or the Finder type and creator. HFS+ is not read yet.

A hard disk image (for example an E01, Ex01, VHD or VMDK of a disk) has a partition table (MBR, GPT or Apple partition map). The program opens the first partition with FAT12, FAT16, FAT32, NTFS, exFAT or HFS, or the partition of `--partition`. `files` names each partition with its type, its file system and its size. A disk with one FAT, NTFS or exFAT volume and no partition table (for example a floppy disk or the image of a USB drive) opens as that volume. A floppy image file (IMG, IMA, VFD, FLP or DSK) of an Ensoniq EPS, EPS-16 Plus, ASR or VFX-SD opens too. A GKH image of an Ensoniq disk opens too. On an EPS, EPS-16 Plus or ASR disk, each instrument file also shows as a folder "<name> (WAV)" with one WAV file for each wavesample: 16-bit PCM with the rate of the wavesample and its loop, exactly as stored (core `open_ensoniq_instrument()`). An instrument that spans more than one disk opens from the disk image of its first part: the program gets the next parts from the disk images in the same folder with the same extension (for example `ED005.img` and `ED006.img`). Each part has the same name and type. When a part is not found, the folder gives the wavesamples that the parts found hold fully. An EFE file of an instrument opens as a folder of these WAV files. A floppy image of an Akai S900, S950, S1000, S1100, S2000, S2800, S3000 or S3200 (800 or 1600 blocks of 1024 bytes) opens with its files, and each sample file also shows as a file "<name>.wav" next to it: 16-bit PCM with the rate and loop of the sample, exactly as stored (12-bit values for the S900; core `open_akai_sample()`). An HFE file (a floppy image of the HxC Floppy Emulator or Greaseweazle) opens through its decoded sectors, as FAT or as an Ensoniq disk. An Atari ST image opens too: a plain `.st` file, or an MSA file (Magic Shadow Archiver) through its decoded tracks. A Commodore 1541 disk image (D64, also with the extension IMG) opens with its files. An E-mu SP-12 disk (a D64 or IMG dump, also a few sectors longer than a D64 image) opens as a folder of WAV files: one file "<number> Sound N.wav" for each user sound, 12-bit values in 16-bit PCM at 26040 Hz, exactly as stored (core `open_sp12_disk()`). A KryoFlux dump and an SCP flux image open through their decoded MFM sectors. A PC-98 image (D88, FDI or HDM) opens through its sectors, also with sectors of 1024 bytes. A CP/M disk image of a known layout (IBM 8-inch, Amstrad CPC or Amstrad PCW; a plain file of sectors of that size) opens with the files of user 0 in the root folder and the files of each other user in a folder `USER n`. An Amiga disk (OFS or FFS) opens with its folders and files: an ADF file (`.adf`, or a file of 901120 or 1802240 bytes that starts with `DOS`), and a KryoFlux dump, an SCP file or an HFE file of an Amiga floppy through its decoded Amiga tracks. An Apple II disk (DOS 3.3 or ProDOS) opens with its files: a DSK, DO or PO file of 140 KB or 800 KB, or a 2MG file. An Acorn ADFS disk (BBC Micro, Master or RISC OS; old map S, M, L and D, new map E and F) opens with its folders and files: an ADF, ADL, ADS, ADM or ADX file, or a file of the size of an ADFS floppy. A "/" in a RISC OS name is given as ".". The volume of an E-mu E4 sampler (EOS), for example in the ISO or BIN file of an E-mu sound library CD-ROM, opens with its folders and banks (.E4B). On NTFS, the program reads compressed and sparse files, and it does not show the short (DOS) names, the alternate data streams or the system files (`$MFT` and the others). On exFAT, the bytes after the valid data length of a file read as zeros. HFS+ partitions are not read yet.

| Option | Effect |
| --- | --- |
| `--session N` | Open the file system of session N |
| `--iso` | Read ISO 9660 (with Joliet or Rock Ridge) when the volume also has UDF |
| `--hfs` | Read HFS when the volume also has ISO 9660 or UDF (a hybrid Mac and PC disc) |
| `--file-system N` | Open file system N of a disc that has more than one. It goes before `--iso` and `--hfs` |
| `--partition N` | Open partition N of a hard disk image |
| `--password PW` | The password of an encrypted DMG. Without it, the program asks for the password |
| `--recursive`, `-r` | `files`: also list the folders below |
| `--list FILE` | `files`: write the list of all files and folders below PATH to FILE. The extension selects the kind: `.txt` (text), `.htm` or `.html` (HTML) or `.xml` (XML). `--overwrite` replaces the file |

Each line of a text list gives the date, the size (or `<folder>`) and the path. An HTML list is a table with the same columns. An XML list has a `filelist` element with a `folder` or `file` element for each entry. All three end with the number of files and folders and the bytes of all files. For example: `deckcast-dub-cli files disk.ima --list disk.html`.

`extract` writes a symbolic link (Rock Ridge) as a small text file that holds the target. A name that is not safe on the computer (for example `..` or a name with `/`, `\` or `:`) gets `_` in place of the bad characters. When a file cannot be read, the program names it and goes on; the exit status is then 2. For example: `deckcast-dub-cli extract game.cue /DATA --out ~/game`.

### Floppy images

`deckcast-dub-cli floppy ACTION IMAGE [ARG...]` makes or changes a FAT12 or FAT16 floppy image. IMAGE is a file of sectors (IMA, IMG, VFD, FLP, DSK, or ST of an Atari ST), an Atari ST MSA file (Magic Shadow Archiver), or an IMZ file (a ZIP file with one image), an SCP flux image (`.scp`), a PC-98 image (D88: `.d88`, `.d77`, `.88d`, `.d98` or `.98d`; FDI: `.fdi`), or a track file of a KryoFlux dump (`trackCC.H.raw`: the folder holds one file for each track side). An MSA, D88 or FDI file gets the geometry from the boot sector of the image. An action that changes the image writes it back in the same format. A KryoFlux dump and an SCP file are written as MFM tracks of the format of the image size. Only FAT volumes with 512-byte sectors can be changed: a 1.2 MB PC-98 disk (1024-byte sectors, also in an HDM file) opens in `files` and `extract` only.

| Action | Effect |
| --- | --- |
| `formats` | Lists the floppy formats: 160 KB to 2.88 MB, the two DMF formats of 1.68 MB, and the extra formats with more tracks or more sectors. It takes no IMAGE |
| `new IMAGE` | Makes an empty image of the format of `--format` (default: `"1.44 MB"`) with the label of `--label`. With `--overwrite`, it replaces a file that is there |
| `info IMAGE` | Shows the format, FAT12 or FAT16, the size, the free bytes and the label |
| `list IMAGE [FOLDER]` | Lists a folder (default: the root folder) |
| `add IMAGE SOURCE...` | Copies files and folders of the computer into the folder of `--to` (default: the root folder). `--replace` overwrites files with the same name |
| `extract IMAGE [PATH...]` | Copies files and folders of the image into the folder of `--out` (default: the current folder). Without a PATH, it copies all files. `--overwrite` replaces files that are there |
| `delete IMAGE PATH...` | Deletes files, and folders with their contents |
| `rename IMAGE PATH NAME` | Gives a new name to a file or a folder in its folder |
| `mkdir IMAGE PATH...` | Makes folders, and the missing folders of each path |
| `label IMAGE [TEXT]` | Sets the label (up to 11 characters). Without TEXT, it shows the label |
| `boot-load IMAGE FILE` | Puts the boot code of a 512-byte file in the boot sector. The BIOS parameter block of the image stays |
| `boot-save IMAGE FILE` | Writes the boot sector to a file |
| `save IMAGE OUTPUT` | Writes the image to another file, for example an IMA file as an IMZ file |
| `read IMAGE` | Reads the disk in a floppy drive (on a Greaseweazle USB adapter, or a drive of the system with `--device`) and writes it to IMAGE (any of the kinds above). Without `--format`, the format comes from the boot sector. On a Greaseweazle, a disk with no PC sectors on track 0 is read as an Amiga disk (880 KB or 1.76 MB): use an IMAGE that ends in `.adf`. `--format "Amiga 880 KB"` or `--format "Amiga 1.76 MB"` skips the search. With `--overwrite`, it replaces a file that is there. A disk without a FAT volume is written as its sectors |
| `write IMAGE` | Writes IMAGE to the disk in the drive and reads each track back to verify it (`--no-verify` skips the verify). The format comes from the size of the image. On a Greaseweazle, an ADF image (901120 or 1802240 bytes) is written as an Amiga disk |
| `batch PATTERN` | Reads many disks, one after the other, into image files. Before each disk, Dub asks you to put it in the drive and press Enter (`q` stops). In PATTERN, each run of `#` becomes the disk number with that many digits, and `{label}` becomes the label of the disk (`NO_NAME` when it has none). A PATTERN without `#` gets `-N` before its extension. `--first N` sets the first number (default 1), and `--count N` stops after N saved disks (default: until you stop). A disk that fails is asked for again. The exit status is 2 when a disk has bad sectors or was not saved |
| `make IMAGE SOURCE...` | Makes an image of another computer with the files and folders of the computer: `--system` is `amiga`, `acorn`, `c64`, `apple2` or `cpm`, or the sampler `akai`, `ensoniq` or `fairlight` (see [Sampler disks](#sampler-disks)). `--format` selects a format of the system (default: its first format), and `--label` gives the disk name. With `--overwrite`, it replaces a file that is there. On a system without folders (`c64` and `cpm`), a SOURCE folder gives its files, and a folder in it is an error |
| `systems` | Lists the systems of `make`, their formats with the usual extension, and the rules of the names and file types. It takes no IMAGE |
| `adapters` | Lists the serial ports with a Greaseweazle adapter, and the floppy drives of the system that have a disk (for `--device`). It takes no IMAGE |

The drive options of `read`, `write` and `batch` are: `--port PORT` (the serial port of the adapter, for example `COM5` or `/dev/ttyACM0`; default: the first adapter), `--unit N` (the drive: 0 is A, 1 is B; 0 to 3 on a Shugart bus), `--bus ibm|shugart` (default: `ibm`), `--double-step` (a 40-track disk in an 80-track drive), `--retries N` (the tries of a track again; default 3 for `read`, 2 for `write`) and `--revs N` (the revolutions of each read; default 2). Dub drives the adapter directly; it does not need the Greaseweazle host tools. The exit status is 2 when sectors stay bad; the bad sectors are listed.

`--device DEV` uses a floppy drive of the system instead of an adapter: a USB floppy drive or a built-in drive with a disk (`/dev/sdc` or `/dev/fd0` on Linux, `\\.\PhysicalDrive3` on Windows, `disk5` on macOS; `floppy adapters` lists them). Such a drive reads only PC disks of its own format, which the system knows. Dub reads and writes one track at a time. A track that fails is tried again (`--retries`), then each of its sectors alone, so that each bad sector is named by its cylinder, head and sector and the other sectors are kept. `write` reads each track back and writes it again when it differs. `--stop-on-error` stops the job at the first sector that stays bad. To format a disk, write a new image to it (`floppy new` then `floppy write`).

Long names are written as VFAT entries. The file dates come with the files in both directions. For example: `deckcast-dub-cli floppy new kit.imz --format "720 KB" --label DRUMS`, then `deckcast-dub-cli floppy add kit.imz Samples/Kick.raw --to /`.

The file types of `make` come from the names. Acorn: a name that ends with `,xxx` (for example `Game,ff8`) gets the RISC OS file type xxx. C64: the extension `.prg`, `.seq` or `.usr` gives the type and is removed, and a label `NAME,ID` gives the disk name and the ID. Apple II: `.txt` is text, `.bas` is Applesoft BASIC, `.sys` is a ProDOS system file, and other files are binary (DOS 3.3 gets the load address 2000h). For example: `deckcast-dub-cli floppy make work.adf Workbench S --system amiga --label Work`.

### Sampler disks

`deckcast-dub-cli floppy make IMAGE SOURCE... --system SAMPLER` puts sounds on a disk image for a sampler. A SOURCE is:

- an audio file (WAV, AIFF, FLAC, MP3, Ogg, M4A, AU or WMA)
- an E-mu bank or sample file (.e4b, .exb or .ebl)
- the disk image of a sampler, or another image or archive with audio files. All its sounds go on the disk.
- a folder. The audio files and E-mu files in it, and in its folders, go on the disk. Other files are left out.

One disk can have the sounds of many sources.

| `--system` | `--format` | Result |
| --- | --- | --- |
| `akai` | `s1000-hd` (default), `s1000-dd`, `s3000-hd`, `s3000-dd`, `s950-hd`, `s900-dd` | One sample file for each sound. The disk has no programs, so make a program on the sampler. The S900 and S950 use 12 bits |
| `ensoniq` | `eps` (default), `asr` | One instrument for each sound, at most 38 |
| `ensoniq` | `eps-kit`, `asr-kit` | One instrument with a sound on each key from C2, at most 73 |
| `fairlight` | `cmi-ds` (default), `cmi-ss` | One voice (.VC) for each sound: 8 bits, 14080 Hz, at most 1.16 seconds |

- `-hd` and `asr` are high density floppies of 1.6 MB. `-dd` and `eps` are double density floppies of 800 KB. The Fairlight disks are 8-inch floppies with two sides or one side.
- The channels are mixed to mono. A sound with a higher rate than the sampler has is resampled.
- The loop and the root key come from the `smpl` chunk of a WAV file. The WAV files that Dub makes from sampler disks have this chunk. A sound without it gets the root key C3 (60).
- A Fairlight voice plays at its own pitch on the key A (110 Hz). A loop moves to steps of 128 samples. A sound that is too long is cut, and the program tells you.
- The names get capitals and only the characters of the sampler. Two sounds with the same name get a number.
- The disk has no operating system. Start the sampler from its own disk. On a Fairlight, use the new disk in the second drive.
- When the sounds do not fit, the program makes no image.

For example: `deckcast-dub-cli floppy make kit.img Kick.wav old-akai.img Drums --system ensoniq --format eps-kit --label DRUMS`.

The images follow the layouts of real disks, but no image was tested on a real sampler yet.

### DVD-Video projects

`dvd ACTION PROJECT [ARG...]` makes and changes a DVD-Video project file (`.dubdvd`, the JSON project file of core `dc_dvd`). Each action reads the project, changes it, and writes it again.

| Action | Result |
| --- | --- |
| `new` | A new project with a main menu. `--name` (default: the file name), `--standard ntsc` or `pal`, `--aspect 4:3` or `16:9`, `--disc dvd5` or `dvd9`. The file must not exist |
| `info` | The menus (with their start scripts), titles with their chapters, playlists and scripts, with their ids |
| `check` | The rules check: errors and warnings. Exit status 2 when there is an error |
| `add-title VIDEO` | A title from a video file (`--name`, default: the file name), with a button on the main menu |
| `add-slideshow PICTURE...` | A slideshow title (5 s for each picture, a chapter on each picture), with a button on the main menu |
| `add-chapter TITLE TIME` | A chapter (`--name`). TITLE is the id or the name of the title. TIME is `SS`, `MM:SS` or `HH:MM:SS`, with a fraction of up to 3 digits |
| `scenes TITLE` | A scene selection menu (6 chapters on each page, Previous, Next and Back) and a Scenes button on the main menu |
| `encode FOLDER` | An MPEG-2 program stream for each title (`TITLE_01.mpg`, `TITLE_02.mpg`, ...) in FOLDER: MPEG-2 video and stereo AC-3 audio at 48 kHz in 2048-byte packs. `--video-kbps N` (1000 to 9000) sets the video rate. The default is the highest rate (8000 at most) that puts all titles on the disc size of the project, with 5 % free. `--audio-kbps N` (96 to 448, default 192) sets the audio rate. A relative file path in the project is read from the folder of the project file |
| `author FOLDER` | The `VIDEO_TS` and `AUDIO_TS` folders of the disc in FOLDER. Dub encodes each title (as `encode` does) and each menu page (a still picture with silence for the length of the menu, 0.5 s by default), then writes the IFO, VOB and BUP files with the button highlights and the chapters. The same rate options apply. `--keep-streams` keeps the encoded streams in `FOLDER/DUB_STREAMS`. The rules check must find no error |
| `image FOLDER ISO` | The disc image of FOLDER (the folder that `author` wrote) in the file ISO: an ISO 9660 and UDF 1.02 bridge, with the files of `VIDEO_TS` one after the other in DVD order from an ECC block (16 sectors), and the project name as the volume label. A DVD-9 project whose files do not fit on one layer gets a layer break at the start of a video unit (VOBU) of a title, on an ECC block, preferably at the start of a cell. The program prints the size and the layer break. The image must fit on the disc size of the project |
| `script NAME [FILE]` | Prints the script NAME (an id or a name) in the text view. With FILE, sets the commands of the script from the text in FILE (`-` reads the standard input) and adds the script when it is not there. A line that is not valid stops the action, and the project does not change |
| `start-script MENU SCRIPT` | Runs the script SCRIPT (an id or a name) before each page of the menu MENU shows. `none` removes it |
| `add-button MENU LINK...` | A button (`--name`, default: `Button`) on the menu MENU. LINK is a link of the text view, for example `script 7` or `title 3` |
| `menu MENU` | Prints the background, the music and the length of the menu MENU (an id or a name). `--background FILE` sets the background: a picture, or a video (MP4, MKV, MPG, VOB, AVI, MOV, WebM and others) that loops under the page. `--music FILE` sets the music; it plays once from the start of the menu. `none` removes either. `--length auto` makes the menu as long as the longer of the video and the music (0.5 s when it has neither); `--length TIME` sets the length |
| `import FOLDER` | A new project file from an existing `VIDEO_TS` folder (FOLDER is `VIDEO_TS` or the folder that holds it). The project file must not exist. Dub reads the titles with their chapters, a menu for each menu of the disc with its buttons, neighbours and links, the end actions, the first play and the button colours. It copies the video of each title (`TITLE_01.mpg`, ...) and each menu (`MENU_01_02.mpg`, ...) out of the VOB files next to the project file. A still menu gets a picture of its first frame (`.bmp`) as its background, and the sound of a menu is its music. Commands that are not plain links (registers, conditions) are not kept: each one prints a `note:` line, and the exit status is then 2 |

The buttons of a menu go in two columns of four under the title box of the default theme. When a page is full, a new page starts with a Previous button, and the page before gets a Next button. For example: `deckcast-dub-cli dvd add-chapter trip.dubdvd Beach 1:30 --name Waves`.

The encode scales each picture and each video frame into the frame of the standard (720 × 480 or 720 × 576) with black bars, so that the picture keeps its shape. It changes the frame rate of a video, shows each picture for its time with a crossfade into the next picture, and uses the sound of the clips or the music of the title. For example: `deckcast-dub-cli dvd encode trip.dubdvd trip-video`.

The command-line program needs no window system, so `author` draws the menu pages without text: the background picture, the picture items and a frame for each button. The window draws the text and the labels too. For example: `deckcast-dub-cli dvd author trip.dubdvd trip-disc`.

A script is a list of commands that the DVD player runs. A button, the end of a title or a playlist, the first play and the start of a menu page can run a script. The text view has one command on each line, and `#` starts a comment:

| Command | Result |
| --- | --- |
| `r0 = 3`, `r1 += r0`, `r2 = s8` | Sets a register. r0 to r13 are the script registers; they keep their values while the disc plays. The operations are `=`, `+=`, `-=`, `*=`, `/=`, `%=`, `&=`, `\|=` and `^=`. The value is a number from 0 to 65535, a register, or a system register (`s0` to `s23`, for example `s8`: the highlighted button × 1024) |
| `r2 = random 6` | Sets the register to a random number from 1 to 6 |
| `go LINK` | Goes to a link: `menu ID [page N]`, `title ID`, `chapter TITLE CHAPTER`, `playlist ID`, `script ID`, `parent`, `calling-menu`, `previous-page`, `next-page`, `loop` or `stop` |
| `if r0 == 2 go LINK` | Goes to the link when the condition is true. The compare is `==`, `!=`, `>=`, `>`, `<=`, `<` or `&` (a bit is set). The left side is a register |

A script that ends without a jump shows the menu that was shown before. For example: `echo "r0 = random 2" | deckcast-dub-cli dvd script trip.dubdvd Pick -`, then `deckcast-dub-cli dvd add-button trip.dubdvd 1 script 7 --name Surprise`.

A menu with a background video, music or a moving button (a picture or a button picture that is a video; a scene button plays its chapter) is a moving menu: `author` lays the page over each frame of the video and adds the music, and the disc plays the menu again from its start when it ends. For example: `deckcast-dub-cli dvd menu trip.dubdvd 1 --background sea.mp4 --music song.wav --length auto`.

To burn the disc, write the image with `burn`. `--layer-break half` uses the layer break of the DVD-Video in the image, not the half of the data. For example: `deckcast-dub-cli dvd image trip.dubdvd trip-disc trip.iso`, then `deckcast-dub-cli burn trip.iso --layer-break half`.

### Video CD projects

`vcd ACTION PROJECT [ARG...]` makes and changes a Video CD or Super Video CD project file (`.dubvcd`). The file is a DVD-Video project file with the settings of the disc, so a `.dubdvd` file also opens. The actions `check`, `add-title`, `add-slideshow`, `add-chapter`, `scenes`, `add-button` and `menu` are the same as for `dvd` (see [DVD-Video projects](#dvd-video-projects)).

| Action | Result |
| --- | --- |
| `new` | A new project with a main menu. `--svcd` makes a Super Video CD project. `--name` (default: the file name), `--standard ntsc` or `pal`. The file must not exist |
| `info` | The settings of the disc and the parts of the project, with their ids |
| `set` | Changes the settings. `--album ID` sets the album ID (at most 16 characters: A to Z, 0 to 9 and `_`). `--cdi-player on` or `off` puts the [CD-i player](vcd-cdi-player.md) on a Video CD (default: on) or leaves it out. `--files FOLDER` puts the files of a folder on the data track, and `--files none` removes them. `--video-kbps N` (500 to 2600, default 2200) sets the video rate of a Super Video CD |
| `image BIN` | The disc image: the file BIN and a CUE sheet with the same name. Dub encodes each title and each menu page. It does not encode a title that is one MPEG file and that already agrees with the disc format. `--overwrite` replaces an image that exists. `--keep-streams` keeps the encoded streams. The check must find no error |
| `make BIN VIDEO...` | The image from video files, without a project file. It takes the options of `new`, `set` and `image`. `--no-menu` makes a disc without a menu: the player plays the tracks in order |

The viewer selects a button with the number keys of the remote control. Thus Dub puts a number before the label of each button. The keys Previous and Next change the page, and Return goes to the menu before. The command-line program draws the menu pages without the text, but with the numbers. The window draws the text also. A Video CD does not run scripts.

To write the disc, use `burn` with the CUE sheet. For example: `deckcast-dub-cli vcd make trip.bin beach.mp4 party.mp4 --name "My trip"`, then `deckcast-dub-cli burn trip.cue`.

### DVD-Audio

`dvda FOLDER FILE... [--group FILE...]` makes a DVD-Audio disc in `FOLDER`: an `AUDIO_TS` folder and an empty `VIDEO_TS` folder. Each group is one title whose tracks play without gaps: 1 to 9 groups, 1 to 99 tracks in a group, and 99 tracks in all. FFmpeg decodes the files, so any audio file that it reads is permitted.

| Option | Result |
| --- | --- |
| `--group` | Starts the next group. The files after it are its tracks |
| `--rate N` | The sample rate of the group before the option: 44100, 48000, 88200, 96000, 176400 or 192000. Default: the rate of the first file of the group, or 48000 (44100 for a rate of the 44.1 kHz family) when DVD-Audio does not have it |
| `--bits 16\|24` | The sample size of the group. Default 24 |
| `--channels 1\|2` | Mono or stereo. Default: 1 for a mono file, 2 for a stereo file |
| `--layout CODE` | Surround: a channel assignment code from 0 to 20, or `mono`, `stereo`, `2.1`, `3.0`, `quad`, `4.1`, `5.0` or `5.1`. Default: the speakers of the first file when it has more than two channels (for example 5.1 is L R C in group 1 and LFE Ls Rs in group 2) |
| `--rate2 N` | The rate of channel group 2: the rate of group 1, or half of 88200 or 96000. Default: the rate of group 1, or half when the first file needs it to fit in 9.6 Mbit/s |
| `--bits2 16\|24` | The sample size of channel group 2: at most the size of group 1 |
| `--order dvda-author\|groups` | The order of the surround samples in the packs. `dvda-author` (default) is the order that dvda-author writes; `groups` is group 1, then group 2, as in a patent figure. Half-rate and mixed-size groups always use `groups` |
| `--iso FILE` | Also a disc image (ISO 9660 and UDF 1.02) for a single-layer DVD |
| `--label TEXT` | The volume label of the image (default `DVD_AUDIO`) |
| `--overwrite` | Replace an `AUDIO_TS` folder or an image that exists |

The audio is LPCM. Dub maps the speakers of each file to the channels of the layout (FFmpeg mixes a file with other speakers), filters a half-rate group 2 with a low-pass filter, and dithers each group to its size. The LPCM limit is 9.6 Mbit/s, so 5.1 at 96 kHz needs group 2 at 48 kHz and 16 bits. No written source gives the order of the surround samples in the packs, and no DVD-Audio player has checked either order yet. The disc has no menu, no still pictures, no text, no MLP and no CPPM. `AUDIO_PP.IFO` holds absolute sectors, so burn the image that `--iso` makes and not the folder alone. Example:

```
deckcast-dub-cli dvda out album/*.flac --iso album.iso --label "My Album"
deckcast-dub-cli dvda out51 mix51.wav --layout 5.1 --rate 96000 --rate2 48000 --bits2 16
```

### SACD projects

`dsd ACTION PROJECT [ARG...]` makes and changes an SACD album project file (`.dubsacd`, the JSON project file of core `dc_sacd`). Each action reads the project, changes it, and writes it again. Times are `MMM:SS:FF`, with 75 frames in one second. `--disc N` selects the disc (default 1), and `--multichannel` selects the multi-channel area in place of the stereo area.

| Action | Result |
| --- | --- |
| `new` | A new project with one hybrid disc and a stereo area. `--title` (default: the file name), `--artist`, `--multichannel 5` or `6` (adds a multi-channel area), `--no-stereo` (no stereo area). The file must not exist |
| `info` | The album, the discs, the areas with their clips and tracks |
| `check` | The rules check of the `dub-re-psa` verifier, with the audio files: errors and warnings. Exit status 2 when there is an error |
| `add FILE...` | Adds DSF, DSDIFF or PCM files (WAV, FLAC and so on) at the end of the area: a clip and a track for each file, with the file name as the title |
| `track N` | Changes track N: `--title`, `--performer`, `--isrc`, `--start`, `--length`, `--index TIME` (one or more; times in the area) or `--index none` |
| `clip N` | Changes clip N: `--start` (the first frame of the file), `--length`, `--gain DB` (-60 to 20), `--fade-in`, `--fade-out` and `--curve linear`, `equal-power`, `logarithmic` or `s-curve`. When the area has one track for each clip, the tracks follow the clips |
| `album` | Changes the album and the disc: `--title`, `--artist`, `--catalog`, `--image-name` (1 to 32 characters of 0-9, A-Z and _), `--genre N` (the general genre table, 1 to 29, or 0), `--date YYYY-MM-DD` |
| `master FILE` | Writes the DSDIFF Edited Master of the area: the DSD64 audio, a track marker and the title for each track, the index markers, the album title and artist and a master ID. `--dst` codes the audio with DST (one DST frame for each SACD frame), as a plant takes a multi-channel master. The project must pass the check. The file must not exist |
| `image FILE` | Writes the SACD disc image of the disc (an ISO file of 2048-byte sectors, with no encryption): the master TOC, the text and the audio of each area. The multi-channel area is coded with DST, and the stereo area is plain DSD. The format needs DST in the multi-channel area. `--dst-stereo` also codes the stereo area with DST. A DST frame that does not get smaller is stored plain. The image holds the index points. The project must pass the check. `--overwrite` replaces a file that exists |
| `cd-layer FOLDER` | Writes the CD layer of the stereo area into FOLDER: a 16-bit, 44.1 kHz WAV file for each track (cut at the track starts, with no gaps, and with TPDF dither) and `album.cue` with the catalog number, the text and the ISRCs. `--ddp FOLDER` also writes a DDP 2.00 fileset with CD-TEXT. The CD layer has at most 99 tracks and 79:59:74, and each track has at least 4 s. `--overwrite` replaces files that exist |
| `audio-dvd FOLDER` | Writes the SA-CD audio DVD into FOLDER: `<Album>/Stereo/NN - Title.dsf` and `<Album>/Multichannel/NN - Title.dsf`, one DSF file (DSD64) for each track, with an ID3v2.3 tag (title, artist, album, album artist, composer, ISRC, year, track and disc). The tracks are cut at their starts, with no gaps. DST clips are decoded, so all files are plain DSD. `--iso FILE` also builds an ISO 9660, Joliet and UDF image of the album folder for a DVD±R; the image must fit a dual-layer DVD (8,547,991,552 bytes). `--overwrite` replaces files that exist. A burned DVD is not an SACD: it plays in players and computers that play DSF files |

A DSD file of DSD64 keeps its bits when its clip has no gain and no fades. A DSDIFF file with DST is decoded. A PCM file goes through the PCM to DSD modulator of core: FFmpeg resamples it to 88.2 kHz or 176.4 kHz first, when its rate is not 1, 2, 4 or 8 times 44.1 kHz. The gain and the fades change only the frames of their clip, through DXD. For example: `deckcast-dub-cli dsd new album.dubsacd --title "Album" --artist "Band"`, `deckcast-dub-cli dsd add album.dubsacd one.dsf two.wav`, `deckcast-dub-cli dsd album album.dubsacd --image-name ALBUM`, then `deckcast-dub-cli dsd master album.dubsacd album.dff`, `deckcast-dub-cli dsd image album.dubsacd ALBUM.iso` `deckcast-dub-cli dsd cd-layer album.dubsacd cd --ddp cd/DDP` and `deckcast-dub-cli dsd audio-dvd album.dubsacd dvd --iso ALBUM_DVD.iso`.

### E-mu samples

`deckcast-dub-cli samples FILE...` writes each sample of E-mu sampler files as a 16-bit WAV file in the folder of `--out` (default: the current folder). A FILE is an E4 bank (.E4B), an Emulator X bank (.exb) or an Emulator X sample file (.ebl). For an Emulator X bank, the program reads the samples from the `SamplePool` folder next to the bank (`BANKSL001.ebl` and on). Each WAV file has the name "NNN NAME.wav", with the sample number of the bank. A sample with a loop, or with a root key that is not C3 (60), gets a `smpl` chunk with the loop and the root key. `--overwrite` replaces WAV files that are there. A missing sample file gives a line and exit status 2. Give each bank its own `--out` folder, because two banks can use the same numbers.

### Read a disc to an image

`deckcast-dub-cli read OUTPUT` reads the disc in the drive to an image file (Read mode). The extension of OUTPUT selects the format, or use `--format`.

- A CD goes through the disc image rip: raw sectors, the sub-channel and re-reads (`--min-reads` and `--max-reads`). BIN/CUE is the rip itself. For CloneCD, Alcohol 120%, Nero, ISO, Toast, CDR and DMG, the program converts a rip in a temporary folder next to OUTPUT, and then removes the folder. ISO, Toast, CDR and DMG need a data track.
- A DVD or a BD gives an ISO file of its 2048-byte sectors. The size comes from READ CAPACITY.

The program uses `--drive`, `--speed`, `--offset`, `--min-reads`, `--max-reads`, `--no-sub`, `--checksum`, `--no-log`, `--overwrite` and `--quiet`, and these options:

| Option | Function |
| --- | --- |
| `--retries N` | DVD, BD and data CD: the reads of a sector that fails, after the first read (default: 3) |
| `--hw-retries N` | The read retry count of the drive during the read, 0 to 255 (mode page 01h). The drive gets its old count back at the end |

A sector that no read gives does not stop the read. It is zeros in the image. The log file (OUTPUT with `.log`) gives the facts of the read and names each unreadable and suspicious sector with its LBA and its time. The exit status is 2 when a sector was unreadable or suspicious. For example: `deckcast-dub-cli read game.ccd --sha256`.

### Check a disc image

`deckcast-dub-cli check-image IMAGE` gives the CRC-32, MD5, SHA-1 and SHA-256 of each track of a disc image. A track is hashed as one file of a split BIN/CUE dump holds it: its raw 2352-byte sectors from its index 0 to its end. A pregap that the image does not store (a CUE `PREGAP` command) is hashed as silence, as a dump has it. An ISO, Toast or CDR image is hashed as the file itself. The program reads each container that `convert` reads.

| Option | Effect |
| --- | --- |
| `--dat PATH` | A DAT file, or a folder with DAT files (`.dat` and `.xml`, also in subfolders). Give it more than once for more DATs. The program reads the Logiqx XML form (Redump, No-Intro and most TOSEC DATs) and the older clrmamepro text form |
| `--checksum LIST` | Also give these checksums of each track. LIST has the names of `convert --checksum` |
| `--password PW` | The password of an encrypted DMG. Without it, the program asks for the password when the image needs one |

With DAT files, the program finds each track by its SHA-1, or by its size and CRC-32 when the DAT has no SHA-1. Each checksum that the DAT and the track both have must agree. Then it takes the game with the most matching tracks, and writes one of these results:

| Result | Meaning |
| --- | --- |
| Verified | Each track matches a file of the game, and the game has no other data file (the CUE sheet does not count). The dump is a good dump |
| Partial match | Some tracks match, but not all, or the game has more data files. A track differs from the DAT, or the dump is not complete |
| Not in the DAT files | No track matches. The dump can be good if the DATs do not have this disc |

For example: `deckcast-dub-cli check-image "Game (Europe).cue" --dat ~/dats/redump`. The exit status is 0 when the disc is verified or no DAT is given, 2 when DATs are given and the disc is not verified, and 1 on an error.

### Checksum files

`deckcast-dub-cli checksum PATH...` writes checksum files for files and folders. The checksum files go here:

| Items | Checksum files |
| --- | --- |
| One file `F` | `F.sha256` and so on, next to the file |
| One folder `D` | `D/D.sha256` and so on, in the folder. They have all the files of the folder and of its subfolders |
| More than one item | `checksums.sha256` and so on, in the deepest folder that has all the items |

A folder does not add the checksum files that it has, or links. Each line has the name of the file relative to the folder of the checksum file, with `/` between folders. The files use the layouts of md5sum, sha256sum, b2sum, b3sum and xxhsum, and SFV for CRC-32, so these tools can check them.

| Option | Effect |
| --- | --- |
| `--checksum LIST` | The checksum files to write. LIST has the names of `convert --checksum`. The default is `sha256` |
| `--output PATH` | Write `PATH.sha256` and so on. The names in the files are then relative to the folder of PATH |
| `--check` | The PATHs are checksum files. The program checks each file that they name |

With `--check`, the program reads the layouts of md5sum and sha*sum (`digest  name` and `digest *name`), the BSD tag layout (`SHA256 (name) = digest`) and SFV. The name of the checksum file gives its kind: an extension such as `.md5`, `.sfv` or `.b3`, or a name such as `SHA256SUMS`. With no known name, the length of the digest gives the kind. For each line, the program writes `name: OK`, `FAILED`, `MISSING` or `UNREADABLE`. For example: `deckcast-dub-cli checksum ~/Music/Album --checksum sha256,crc32`, then `deckcast-dub-cli checksum --check ~/Music/Album/Album.sha256`. The exit status is 0 when all files match, 2 when a file does not match or is missing, and 1 on an error.

### Convert audio files

`deckcast-dub-cli convert-audio FILE...` converts audio files, one after the other. The input can be each file that the FFmpeg build of core decodes, and DSF and DSDIFF files (plain DSD or DST). Each output file gets the name of its input with the extension of the format. It goes into `--out`, or next to its input without `--out`. The tags and the pictures stay. The conversion does not change the input files. It uses `--out`, `--overwrite` and `--quiet`, and these options:

| Option | Effect |
| --- | --- |
| `--format F` | `flac` (the default), `alac`, `wav`, `aiff`, `mp3`, `aac`, `opus`, `vorbis`, `dsf` or `dsdiff`. The lossy codecs need their encoder in the FFmpeg build |
| `--rate N` | The PCM rate in Hz. The default is the rate of the input, and 88200 for a DSD input |
| `--bits N` | `16`, `24` or `32` (32-bit float, WAV only) for FLAC, ALAC, WAV and AIFF. The default is 16 for a 16-bit input, else 24 |
| `--dither D` | `none`, `tpdf` (the default) or `shaped`. The dither is used when the samples lose bits or the rate changes |
| `--bitrate N` | The bit rate of a lossy codec, in kbit/s |
| `--dsd-rate N` | The DSD rate of a DSF or DSDIFF output: `64` (the default), `128`, `256` or `512`. PCM goes to DSD through the modulator of core. A DSD input at the same rate is copied without a change |
| `--no-tags` | Do not copy the tags and the pictures |

A file that fails gets a message, and the next file converts. The exit status is 1 when a file failed. For example: `deckcast-dub-cli convert-audio ~/Music/Album/*.flac --out ~/Music/Album-AIFF --format aiff --bits 16 --dither shaped`.

### Examine a folder

`deckcast-dub-cli scan FOLDER` examines a folder as **Create › Folder** does. It writes the kind (DVD-Video, DVD-Audio, Blu-ray, CD image, audio, video or data), the files and their size, the CUE sheets, the check of each IFO file of a `VIDEO_TS` folder, the notes, the tasks, and a `build` command line with the file systems and the label of the kind. For example:

```
Folder: /home/me/My Movie
Kind: DVD-Video
Files: 7, 30.2 MB (0 audio, 3 video)
VIDEO_TS.IFO: good
VTS_01_0.IFO: good
Note: The IFO tables and the VOB files agree (2 IFO files)
Task: Burn as it is
Task: Make an image
Task: Open as a data disc
Image: deckcast-dub-cli build "/home/me/My Movie" --fs iso+udf --udf 1.02 --label "MY_MOVIE"
```

The check compares the sector values of each IFO table (the IFO, the menu VOB, the title VOBs and the BUP file) with the sizes of the files. The exit status is 2 when a check found a problem.

### Data discs

`deckcast-dub-cli burn backup.iso` writes a data image to the disc in the drive of `--drive`. The file name must end in `.iso` or `.udf`, and the file must be a whole number of 2048-byte sectors. The program shows the volume label of an ISO 9660 image. The media in the drive gives the steps of the write:

| Media | Write |
| --- | --- |
| CD-R, CD-RW | Track at once (TAO), Mode 1. A short image gets zeros to 300 sectors |
| DVD-R, DVD-RW (sequential), DVD-R DL | Disc at once (DAO), or incremental with `--keep-open` |
| DVD+R, DVD+R DL, BD-R | One track, then the session is closed and the disc is finalized, or only the session is closed with `--keep-open` |
| DVD-RAM, DVD+RW, DVD-RW (restricted overwrite), BD-RE | A write from the start of the disc. A new DVD+RW gets a background format first. Format a new BD-RE before the write |

It uses `--drive`, `--copies`, `--write-speed`, `--test` (CD and DVD-R only), `--eject`, `--verify` and `--quiet`, and these options:

| Option | Effect |
| --- | --- |
| `--keep-open` | Close the session but not the disc, so that a later session can follow. Not for rewritable DVD and BD media |
| `--write-mode M` | `auto` (the default), `dao` or `incremental` for DVD-R, `tao` for CD |
| `--layer-break N` | DVD-R DL and DVD+R DL: the number of sectors on layer 0, a multiple of 16. `half` puts half of the data on each layer when the data does not fit on layer 0. For a DVD-Video image, `half` uses the layer break of the DVD-Video: the start of a video unit of a title on an ECC block. The default keeps the value of the drive, which usually fills layer 0 first. Only a blank disc takes a layer break |

For example: `deckcast-dub-cli burn backup.iso --drive /dev/sr0 --keep-open`.

Dual-layer DVDs: the layer break must not be after the end of layer 0 of the disc (2,086,912 sectors on most DVD+R DL discs), and layer 1 must not have more data than layer 0. The program reads the end of layer 0 from the drive (READ DISC STRUCTURE format 20h) and sends the break before the first write (SEND DISC STRUCTURE format 20h).

After each disc, the program shows the media, the size, the first sector, the state of the disc (closed, appendable or written) and the layer break that it set. `--write-speed` sets the speed of CDs. Most DVD and BD drives write at their own speed. With `--verify`, the program reads each sector of the image back from the disc (READ (10)) and compares it with the file. It shows the MD5 of the disc, or the number of sectors that are not the same and the first of them. A sector that the drive cannot read counts as not the same. The exit status is 2 when you stop the copies before the last disc, or when a verified disc is not the same as the image.

#### Add a session

`deckcast-dub-cli build PATH... --append` adds a session to a disc that was left open (`--keep-open`). The program:

1. Reads the state of the disc and the start of its last session (READ TOC, session information).
2. Opens the ISO 9660 volume of the last session (the Joliet names when it has them).
3. Builds the image of the new session in `--out`: the new files and folders, then the files and folders of the last session. A new file with the same path replaces the old file. The old files keep their sectors on the disc, so only the new files take space.
4. Writes the image at the next writable sector of the disc, with the write options of `burn`.

The new session needs `--fs iso` or `--fs iso+joliet`: UDF and `--hybrid` are refused. An empty `--label` keeps the label of the last session. A blank disc, a closed disc, and a disc whose last session has no ISO 9660 volume are refused. It uses `--drive`, `--write-speed`, `--test`, `--verify`, `--keep-open` (to add another session later) and `--write-mode`.

For example: `deckcast-dub-cli build Photos --append --fs iso+joliet --drive /dev/sr0 --keep-open`.

### Disc images to a CD

`deckcast-dub-cli burn disc.ccd` writes a disc image to the blank CD-R or CD-RW in the drive of `--drive`, with all its sessions and tracks: audio, Mode 1 and Mode 2 (CD-ROM XA and CD-i). The image can be a CloneCD (`.ccd`), Alcohol 120% (`.mds`), Nero (`.nrg`), DiscJuggler (`.cdi`), Apple (`.dmg`, `.cdr`) or Toast (`.toast`) image, or a CUE sheet with a data track or with more than one session (`REM SESSION`). A CUE sheet with audio tracks only goes to [Audio CDs from a CUE sheet](#audio-cds-from-a-cue-sheet), which also writes CD-TEXT, CD+G and the write offset. An `.iso` or `.udf` file goes to [Data discs](#data-discs).

Dub writes each session at once (SAO), in order:

1. The drive gets the layout of the session (the cue sheet) and the session type: CD-DA or CD-ROM, CD-i, or CD-ROM XA.
2. Dub sends each sector of the image as 2352 bytes. The drive makes the sync, the header and the error correction of each data sector, and the P and Q sub-channel.
3. Each session except the last one stays open for the next one. `--keep-open` also leaves the last session open.
4. Before each next session, Dub asks the drive where it starts. It must start where the image has it, because the data of the image points to its own sectors. Another address stops the write with an error.

The write does not keep the CD-TEXT and the R-W sub-channel of an image: Dub tells you when the image has them. `--verify` reads the data tracks of each disc again (Mode 1 and Mode 2 Form 1 sectors, with READ (10)) and compares the user data with the image. Audio tracks are not compared. `burn` uses `--drive`, `--copies`, `--write-speed`, `--test`, `--eject`, `--verify`, `--keep-open` and `--quiet` for an image.

For example: `deckcast-dub-cli burn game.cdi --drive /dev/sr0 --verify`.

### Copy an audio CD

`deckcast-dub-cli copy` reads the audio CD in the drive of `--drive` to an image in the temporary folder, then writes each copy from the image. Dub never writes a copy from encoded files.

1. The program scans the layout of the disc from the TOC and the Q sub-channel: the pregaps, the index marks, the ISRCs, the catalogue number and the flags. It also reads the CD-TEXT.
2. It checks that the folder has space for the whole disc, then reads the audio securely to `copy.bin`, with the read offset of the drive (`--offset`, or the drive offset list, as for a rip) and the reads of `--min-reads` and `--max-reads`. It also writes `copy.cue`, which `burn` can write later. When the disc has CD+G or CD+EG graphics, it reads the R-W sub-channel of the whole disc to `copy.cdg`, and each copy gets the graphics. `burn copy.cue` writes `copy.cdg` too. `--no-cdg` copies the audio only.
3. It writes the copies at once (DAO). With one drive, it opens the tray and waits for Enter before each disc, also the first one. With `--target DEV`, the second drive writes, and the program waits only before the second and later copies.
4. It removes the image, unless you give `--keep-image`.

It uses `--drive`, `--offset`, `--no-offset-list`, `--min-reads`, `--max-reads`, `--no-c2`, `--quiet`, the burn options `--copies`, `--write-speed`, `--test`, `--write-offset`, `--no-cd-text`, `--no-cdg`, `--verify` and `--verify-offset`, and these options:

| Option | Effect |
| --- | --- |
| `--target DEV` | The drive that writes the copies. The default is the drive that reads |
| `--temp DIR` | The folder of the image. The default is the temporary folder of the system |
| `--keep-image` | Keep `copy.bin`, `copy.cue` and `copy.cdg` after the last copy |

For example: `deckcast-dub-cli copy --drive /dev/sr0 --target /dev/sr1 --copies 3`.

When the folder is too small, the program stops before it reads, and tells the free space and the size of the image. The exit status is 2 when the read has suspicious sectors (the copies can have clicks where the original is damaged) when you stop the copies before the last disc, or when a verified copy is not the same as the image. With one drive, `--verify` uses the read offset of the drive. With `--target`, give the read offset of the target drive with `--verify-offset`.

### Verify a disc

`deckcast-dub-cli verify album.cue` reads the audio CD in the drive of `--drive` and compares it with the CUE sheet, sector by sector. `--verify` on `burn` and `copy` does the same after each write. A test write is not verified.

1. The program finds the shift between the disc and the image: it looks for the first second of the image on the disc, up to 5880 samples before or after. A shift that is not 0 tells you that the write offset and the read offset do not agree.
2. It compares each sector after the shift. A sector that does not agree is read again (3 reads in total), with the cache of the drive defeated.
3. It calculates the MD5 of the image and the MD5 of the disc, with the read offset correction (`--offset` or `--verify-offset`). The two values are the same when the disc is a correct copy.

The log has the result, the shift, the repeated reads, the two MD5 values, and for each track the CRC-32 of the image and of the disc. It gives the time (m:ss.ff) of each sector that is not the same. For example:

```
Verify: 1 sector is not the same as the image
Shift: 0 samples
Repeated reads: 2
Image MD5: 6a3c2e0f3d9e1b7a2c4f8e5d1a0b9c7e
Disc MD5:  0f5e9d8c7b6a5f4e3d2c1b0a9f8e7d6c
Track 1: image CRC 1F0A3B44, disc CRC 1F0A3B44, OK
Track 2: image CRC 82C51D09, disc CRC 5E2A7710, 25 different samples in 1 sector: 0:06.50
```

The exit status of `verify` is 0 when the disc is the same as the image, and 2 when it is not, or when the audio is shifted.

### Erase a CD-RW

`deckcast-dub-cli media` shows the disc in the drive of `--drive` in one line, for example:

```
Blank CD-RW: 79:57.74 free (737.0 MB of data)
Closed CD-RW: 1 session, 12 tracks, 52:10.33 used. Erase it to write again
```

`deckcast-dub-cli erase` shows the same line, then asks you to type `yes`, then erases the table of contents of the CD-RW. This takes about a minute. `--full` erases the whole disc, which takes as long as a write. `--yes` erases without the question, for scripts. A CD-R cannot be erased.

### Drive tools

`deckcast-dub-cli drive TOOL [VALUE]` runs one tool on the drive of `--drive` and writes the result. With no tool, it shows the drive (`info`).

| Tool | Effect |
| --- | --- |
| `info` | The vendor, the product and the firmware, the disc in the drive, the media that the drive knows (the profile list), the media that it reads and writes, the audio features (accurate stream, C2 pointers, R-W sub-channel, ISRC, catalogue number), the tray and its lock, the buffer, the write speeds and the DVD region |
| `lock`, `unlock` | Locks or unlocks the tray. A locked tray does not open with the button of the drive |
| `rezero` | The drive moves to the start of the disc |
| `sync` | The drive writes its cache to the disc |
| `speed KBPS` | Sets the read speed in kB/s (176 kB/s is 1x for CD, 1385 kB/s is 1x for DVD). 0 sets the maximum |
| `close-track N` | Closes track N |
| `close-session` | Closes the session. More sessions can follow |
| `close-disc` | Closes the session and finalizes the disc. No more data can be added. The program asks you to type `yes` |
| `region` | Shows the DVD region of the drive and the changes that are left |
| `set-region N` | Changes the DVD region to N (1 to 8). The drive allows only a few changes (usually 5). After the last change, the region cannot change again. The program asks you to type the region again |
| `format-bd` | Formats a BD-RE with spare areas: the drive replaces bad sectors. The program asks you to type `yes` |
| `format-bd-no-spare` | Formats a BD-RE without spare areas: more space, but no replacement of bad sectors. The program asks you to type `yes` |
| `sector LBA` | Shows a data sector (2048 bytes) as hexadecimal bytes and characters |
| `raw-sector LBA` | Shows a CD sector as on the disc (2352 bytes and 96 bytes of sub-channel) |

`--yes` skips the question of `close-disc` and the formats, for scripts. `set-region` always asks. For example: `deckcast-dub-cli drive sector 16 --drive /dev/sr0` shows the volume descriptor of an ISO 9660 disc.

### USB drives

`deckcast-dub-cli usb` lists the removable drives: USB drives and memory cards. The drive of the system is never in the list. Each line gives the device name, the model, the bus, the size and the mounted volumes.

`deckcast-dub-cli usb IMAGE --to DEV` writes the image file to the drive as it is, from the first sector. Use more than one `--to` to write more than one drive at the same time: Dub reads the image one time and writes each part to each drive. Dub unmounts the volumes of each drive before the write. After the write, Dub reads each drive again and compares it with the image (MD5 and the first different byte).

| Option | Effect |
| --- | --- |
| `--to DEV` | A drive to write: `/dev/sdb` on Linux, `\\.\PhysicalDrive2` on Windows, `disk4` on macOS. Only a drive of the list is accepted |
| `--mode M` | `auto` (the default), `as-is` or `uefi`. See below |
| `--ntfs` | `uefi` mode: make a FAT32 boot partition and an NTFS partition with all the files, also when no file is 4 GiB or more |
| `--split-wim` | `uefi` mode: split `sources/install.wim` into `.swm` parts, also when it is less than 4 GiB |
| `--no-verify` | Do not read each drive again after the write (or the image again after a read) |
| `--from DEV` | Read the whole drive into IMAGE, instead of a write. See below |
| `--format F` | The format of a read: `raw`, `vhd-fixed`, `vhd-dynamic`, `vhdx`, `vmdk`, `vdi` or `qcow2`. The default comes from the extension of IMAGE: `.vhd` is `vhd-dynamic`, `.vhdx`, `.vmdk`, `.vdi` and `.qcow2` are those formats, and other extensions are `raw` |
| `--yes` | Do not ask before the write. Without it, the program shows each drive and asks you to type `yes` |

`--mode` tells how the image goes on the drives:

| Mode | Effect |
| --- | --- |
| `as-is` | The image from the first sector. Use it for a hybrid ISO (an ISO with a partition table, as most Linux ISOs have) and for a drive image |
| `uefi` | A new MBR with one active FAT32 partition from 1 MiB to the end of the drive, with the files and folders of the ISO and its label. The files come from the UDF volume when the ISO has one (a Windows ISO keeps its files only in UDF), else from the ISO 9660 volume. A computer with UEFI starts the drive from `\EFI\BOOT`. The verify reads each file from the drive and compares it with the ISO; the MD5 is of the files. FAT32 cannot keep a file of 4 GiB or more. When the only such file is `sources/install.wim` of a Windows ISO (or with `--split-wim`), Dub splits it into `sources/install.swm`, `install2.swm`, ... (parts of at most 3800 MiB, as `DISM /Split-Image` makes them) on the one FAT32 partition, and Windows Setup reads the parts; the verify compares each part. When the ISO has another file of 4 GiB or more, an `install.wim` that cannot be split (an image with solid resources), or with `--ntfs`, the drive gets two partitions: an active FAT32 boot partition at 1 MiB with the files that boot, then an NTFS partition to the end with all the files. For a Windows ISO (with `sources/boot.wim`), the boot partition has all the files except those in `sources`, and `sources/boot.wim`; Windows Setup (Windows 10 1703 and later) then finds `install.wim` on the NTFS partition. UEFI with Secure Boot starts from the FAT32 partition. The verify reads the files of both partitions. When the ISO has `bootmgr` in its root folder (a Windows ISO), the drive also boots on a computer with BIOS (legacy boot, or CSM): the MBR and the FAT32 partition get the BIOS boot code of core, which starts `bootmgr`. The program then shows `Boot: UEFI and BIOS (bootmgr)`. The drive must be at least about 34 MB with one partition, and 72 MB with two |
| `auto` | `uefi` for an ISO with a UEFI boot file (`EFI/BOOT/BOOT*.EFI`) and no partition table, else `as-is` |

IMAGE can also be a virtual disk: VHD, VHDX, VMDK, VDI or QCOW2, also a differencing disk with its parent. The program writes its sectors in the `as-is` mode. A virtual disk that is a little larger than the drive (a VHD rounds up its size) is written when the extra bytes are zeros.

`deckcast-dub-cli usb IMAGE --from DEV` reads the whole drive into the image file: a file of sectors or a virtual disk (`--format`). A virtual disk keeps only the parts of the drive that are not zeros. Then the program opens the image again and compares its MD5 with the MD5 of the drive (not with `--no-verify`). The read does not change the drive. The exit status is 2 when the verify finds a difference. For example: `deckcast-dub-cli usb card.vhdx --from /dev/sdc`.

Before the write, the program shows the facts of the image (the volume, the files, the partition table, the UEFI boot file and the BIOS boot file) and the mode.

The write removes all data on each drive. A cancelled write gives a drive that you cannot use until you write it again. On Linux and macOS, the program needs write access to the device (for example the `disk` group, or `sudo`). On Windows, run it as an administrator. The exit status is 2 when a drive failed or the verify found a difference. For example: `deckcast-dub-cli usb debian.iso --to /dev/sdb --to /dev/sdc`, or `deckcast-dub-cli usb rescue.iso --to /dev/sdb --mode uefi`.

## Exit status

| Value | Meaning |
| --- | --- |
| 0 | All tracks are secure. Each track is accurate, or the disc is not in AccurateRip or CTDB. For a disc image: each sector is secure |
| 1 | An error stopped the program. The message tells why |
| 2 | The rip is complete, but a track has suspicious sectors, or differs from its test read, or an SACD track has frames that are not in the image (they become silence), a track is not accurate, or did not encode, or a `.cdg` or `.mid` file lost sub-channel packs. Or the library step failed. Read the log and the messages |

## Test a real drive

Until now, the rip engine is tested with an emulated disc only. Do these steps to test it with a real drive:

1. On Linux, make sure that your user can read the drive: `ls -l /dev/sr0`. Add your user to the `cdrom` or `optical` group if necessary.
2. Put in a popular commercial CD, because AccurateRip is more likely to have it.
3. Run `deckcast-dub-cli info`. Check the track times and the pregaps against the times on the case or in another program.
4. Run `deckcast-dub-cli offset` with this disc, then with a second disc that AccurateRip has. It shows the offset of the drive offset list and the offset that the discs give.
5. Run `deckcast-dub-cli rip --offset <offset> --out ~/dub-test`.
6. Each track must show "secure" and "accurate". Keep the log (`.log`) and the CUE sheet (`.cue`) for the report.
