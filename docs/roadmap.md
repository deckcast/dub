# Roadmap

DeckCast Dub rips, burns, images and masters floppies, CDs and DVDs, and makes HDCD, DSD, SACD and DVD-Audio masters, Video CDs and MiniDiscs. It also reads CD+EG, CD+MIDI and Photo CD discs, and makes new Photo CDs. Before, its name was DeckCast Ripper, and it was only an audio CD ripper. This document gives the milestones from the ripper to the full program.

## Reference designs

Each `deckcast/dub-re-*` repository is a clean-room study of an older program. Each one has a `MECHANICS.md` file with the rules and the values of the original program, and the source of each value. Use these files as the specification of the behaviour. Do not copy code from the reference repositories. The reference programs are Rust programs for Windows. Dub is a C++20 program on DeckCast core, for Windows, Linux and macOS.

| Repository | Content | Use in Dub |
| --- | --- | --- |
| `dub-re-eac` | Secure audio CD ripper: secure reads, read offset, AccurateRip, gaps, CRCs, audio CD writing, Copy CD | Rip (milestone 1), audio CD writing (milestone 2) |
| `dub-re-imgburn` | Write, Read, Build, Verify and Discovery modes for CD, DVD and BD: ISO 9660, Joliet, UDF 1.02 to 2.60, El Torito, multisession, CD-Text, layer break, drive tools | Data discs (milestone 3), Read and Verify (milestones 2 to 4) |
| `dub-re-buster` | Disc and disk images: about 20 file systems, about 30 image formats to read and write, file extraction and recovery | Disc images (milestone 4) |
| `dub-re-wimg` | **Reference design for floppy imaging and mastering:** floppy formats, FAT12, FAT16 and FAT32, IMA, IMG, VFD, IMZ, VHD, floppy drives and Greaseweazle, whole drives, batch jobs | Floppies (milestone 5) |
| `dub-re-cda` | **Reference design for CD mastering:** a disc timeline with track and index markers, pauses, fades, envelopes, ISRC, catalogue number, CD-Text, disc-at-once writing | CD mastering (milestone 6) |
| `dub-re-dvda` | **Reference design for DVD mastering:** menus, buttons, themes, titles, chapters, a preview that operates like a DVD player, `VIDEO_TS` authoring, an ISO 9660 and UDF image | DVD mastering (milestone 7) |
| `dub-re-psa` | SACD album projects, the SACD rule checker, the CD layer from DSD and the SA-CD audio DVD | High-resolution mastering (milestone 8) |
| `dub-re-kbpro` | CD+G karaoke authoring | DeckCast Vox. Dub writes CD+G discs only (milestone 2) |

## Interface plan

The design canvas (draft 2) gives this layout. Each milestone puts its work in this layout.

- **Start page.** Four choices: Create, Copy, Burn and Explore. Below them, the discs that Dub finds in the drives, each with a suggested task, and the recent projects. The setting "Show this page when Dub starts" is in Settings › General. When it is off, Dub opens the last tab.
- **File menu.** Open, Open folder, Open recent, Save, Save as, Import CUE sheet, Export, Close and Quit.
- **Create.** Audio CD (milestone 6), DVD-Video menus and DVD programming (milestone 7), Data disc (milestone 3), Floppy (milestone 5), Image file (milestone 4), SACD and DSD masters and DVD-Audio (milestone 8), Video CD and Super Video CD (milestone 9), MiniDisc (milestone 11), and Folder (see [Create from a folder](#create-from-a-folder)).
- **Copy.** A CD, DVD or floppy to files, to an image, to another disc, or to more than one of these in one job. Optional verification: AccurateRip and CTDB, test and copy, and a compare of each written disc with the original. Floppies through a drive, a Greaseweazle or a KryoFlux.
- **Burn.** An image or a Dub project to a CD, DVD, BD or floppy drive, or to one or more USB drives.
- **Explore.** Open a disc, a drive or an image, and read or change it. **Files** shows the live files, the deleted files and the files that only an earlier session has. Add, replace, rename and delete files and folders. **Sessions** shows a map of the sessions and tracks, the sessions that a later session hides or writes over, and the unreadable sectors. Add a session to an appendable disc, close a session, finalize the disc, and blank a rewritable disc (quick or full). **Lost files** searches free space for files by their headers. **Checksums** (done) writes checksum files for files, groups of files and folders, and checks files against checksum files; the file manager menus open it. Milestone 4 adds the other pages of this tab, with the forensics and the builders of core. See [Changes in Explore](#changes-in-explore).
- **Convert menu.** Change the format of files without a disc: disc images, floppy and disk images, audio files, pictures and video files. Each item of the menu opens its page, and the jobs go to the queue of the rail. See [Convert menu](#convert-menu).
- **Devices and Jobs rail.** All drives and adapters, and the jobs in the queue, on each tab.

### Dates and volume headers

These rules are for all of Dub: Create, Copy, Burn and Explore, and each disc, image and drive that Dub writes.

- **Dates.** Dub keeps the dates of files and folders in each format that has dates (ISO 9660, Joliet, Rock Ridge, UDF, FAT, exFAT, NTFS, HFS+, the tags of audio files and others). A copy, a move, a conversion and a new session keep the dates of the source. Only a change by the user gives a new modification date.
- **Volume headers.** The user can change each header field of the format: for ISO 9660, the label, the system, the volume set, the publisher, the data preparer, the application, the copyright, abstract and bibliographic files, and the creation, modification, expiration and effective dates. UDF, FAT and the other formats have the same control for their fields. The defaults: the application and the data preparer are "DeckCast Dub" with its version, and the creation and modification dates are the current date and time. A change to an existing volume keeps its header, except the modification date.

### Changes in Explore

- **Discs.** On an appendable CD, DVD or BD, a change writes a new session. The new session refers to the files of the earlier session that did not change, so only the new data uses space. Close the session or finalize the disc when the user asks. On a rewritable disc (CD-RW, DVD±RW, DVD-RAM, BD-RE), Dub can also blank the disc (quick or full) or write the volume again.
- **Images and drives.** On an image file or a USB drive, Dub changes the volume in place when the file system lets it, or writes the image again from the existing data and the changes.
- **Open files.** When the user opens a file that Dub knows, Dub changes that file: it extends the volume when there is space, or writes it again from the existing data.
- **Lost files.** A scan for lost files does not write to the drive that it examines, because a write can destroy the data that it looks for. Recovered files go to another drive.

### Create from a folder

Dub examines the folder and offers the tasks that agree with its contents.

| The folder has | Dub finds | Dub offers |
| --- | --- | --- |
| `VIDEO_TS` with IFO and VOB files | DVD-Video | Burn as it is, ISO. A DVD-Video project comes later (milestone 7, step 10) |
| `AUDIO_TS` with AOB files | DVD-Audio | Burn as it is, ISO |
| `BDMV` and `CERTIFICATE` | Blu-ray | Burn as it is to a BD, ISO |
| Audio files only (FLAC, WAV, MP3 and others) | Audio | Audio CD project. If the audio is longer than 80 minutes, a set of two or more CDs, or a DVD-Audio project (milestone 8) |
| A CUE sheet with its audio or BIN files | CD image | Open the image, burn as it is |
| Video files (MP4, MKV, MPG and others) | Video | DVD-Video project, data disc |
| Other files | Data | Data disc project, ISO, USB image |

Before Dub burns a `VIDEO_TS` folder as it is, it checks the structure: the IFO tables and the VOB sizes must agree. Dub writes these folders as UDF 1.02 with ISO 9660, as players need.

## Milestone 1: rip a CD to tagged FLAC, verified

| Step | Contents | State |
| --- | --- | --- |
| 1 | Project set-up: the core submodule, the presets, CI with caches and benchmarks | Done |
| 2 | Rip engine: drive, TOC, CD-TEXT, disc IDs, MusicBrainz, gap scan, secure rip with the three gap modes, WAV, CUE sheet, rip log, AccurateRip match, FLAC encode with tags | Done |
| 3 | Command-line program, for tests on real drives | Done |
| 4 | Main window: drive list, album fields, track table with grid lines, progress, Rip button | Done |
| 5 | Shared library: add the ripped files to the shared DeckCast database, record each rip, show the earlier rips of a disc | Done |
| 6 | Optional database: no database by default, the dialog "Connect to a database?" on open, Database... to change or disconnect | Done |
| 7 | CTDB check with the offset search, CD+G `.cdg` files, disc images (BIN, CUE, SUB) for CD-i and data discs | Done |
| 8 | Cover art: the front cover from the Cover Art Archive next to the track table, in the tags of each file and as `cover.jpg` | Done |
| 9 | CTDB repair and submission, the drive offset list and key disc offset detection (engine and command-line program) | Done |
| 10 | Rename from Ripper to Dub | Done |
| 11 | Test and copy: read each track two times and compare the CRCs | To do |
| 12 | CTDB repair, CTDB submission and offset detection in the window program | To do |
| 13 | Tests of the rip on real drives, also with CD+G and CD-i discs (needs hardware) | To do |

## Milestone 2: write audio CDs, copy CDs, verify

Core has most of the engine: `dc_cd` has disc-at-once and track-at-once writing, CD-TEXT, ISRC, the catalogue number, index marks, the write offset, CD-RW erasure and Copy CD.

| Step | Contents | Reference |
| --- | --- | --- |
| 1 | The window layout of the [interface plan](#interface-plan): the start page, the Create, Copy, Burn and Explore tabs, the File menu and the Devices and Jobs rail. The rip moves to Copy › CD or DVD | `dub-re-imgburn` (modes) |
| 2 | Write an audio CD from a CUE sheet with WAV or FLAC files, or from a rip in the library: write speed, number of copies, test mode, write offset | `dub-re-eac`, `dub-re-imgburn` (Write) |
| 3 | Erase CD-RW discs. Show the disc state (blank, appendable, rewritable) and the free space | `dub-re-cda` |
| 4 | Copy CD: read the original to a raw image (sectors and sub-channel) in the temp folder, then write each copy from that image, with one drive or with two drives. If the temp folder is too small, write each copy directly from the original. Do not write a copy from the encoded files | `dub-re-eac` |
| 5 | Verify: compare the disc with the image, sector by sector, and log the miscompares. MD5 of the image and of the disc | `dub-re-imgburn` (Verify) |
| 6 | CD+G discs: write the R to W sub-channel from 2448-byte BIN files | `dub-re-kbpro`, `dub-re-imgburn` |
| 7 | Log window, exit codes and actions when the job is done (eject, close) | `dub-re-imgburn` |

Status: step 2 is done in the engine and the command-line program (`burn`) for CUE sheets: one file or one file for each track (also the EAC layout with the pregap in the file before), WAV, FLAC and BIN files, copies, write speed, test write, write offset and CD-TEXT. The tests use the emulated CD writer of core. The window writes CUE sheets on **Burn › Disc or floppy**. The write from a rip in the library and a test on a real drive are still open. Step 3 is done in the engine, the command-line program (`media` and `erase`) and on **Burn › Disc or floppy** (**Check disc** and **Erase disc...**). Explore › Sessions (milestone 4) will show the same state. Step 4 is done in the engine, the command-line program (`copy`) and on **Burn › Disc or floppy** (**Copy a disc**, also from **Copy to a disc...** on **Copy › CD or DVD**): the read to `copy.bin` and `copy.cue` in the temporary folder, then each copy from the image, with one drive or with two drives. The write directly from the original when the folder is too small are still open. Step 5 is done in the engine and the command-line program: `verify CUE`, and `--verify` for `burn` and `copy`. It compares each sector after the shift, reads a sector that does not agree again, and gives the MD5 of the image and of the disc. The window has the **Verify** box and the **Verify disc** button on **Burn › Disc or floppy**. Step 6 is done for CUE sheets: a `BINARY` file with `CDG` tracks (2448-byte sectors) writes the R-W sub-channel, in the engine, the command-line program and on **Burn › Disc or floppy**. A CD+G rip writes back to a CD+G disc too: the `.cdg` file next to an audio file gives the R-W data of its sectors. Copy CD copies the R-W data too: a CD+G or CD+EG disc gives `copy.cdg` next to `copy.bin`. Step 7 is done on **Burn › Disc or floppy**: **Log...** shows the job log, and **When done** opens the tray or closes Dub after the last disc. The command-line program gives exit status 2 when a copy is stopped, a read has suspicious sectors, or a verified disc is not the same.

## Milestone 3: data discs (CD, DVD, BD)

Core builds ISO 9660 volumes with Joliet and UDF (`deckcast/fs/iso_builder.hpp`) and writes data discs (`deckcast/cd/data_burn.hpp`).

| Step | Contents | Reference |
| --- | --- | --- |
| 1 | Core: data disc writing with MMC: write parameters (page 05h), WRITE(10), SYNCHRONIZE CACHE, CLOSE TRACK and CLOSE SESSION. Write types DAO/SAO, TAO and incremental. DVD and BD profiles | `dub-re-imgburn` (Write) |
| 2 | Core: ISO 9660 and Joliet builder: name levels, file dates, volume labels and identifiers, files larger than 4 GiB in more than one extent | `dub-re-imgburn` (Build) |
| 3 | Core: UDF builder: revisions 1.02, 1.50, 2.00, 2.01, 2.50 and 2.60 (with the metadata partition) | `dub-re-imgburn` |
| 4 | Bootable discs: El Torito with BIOS and UEFI entries, the hybrid partition table for USB sticks | `dub-re-imgburn` |
| 5 | Build mode in the window: add files and folders, see the space on the disc, write to a disc or to an ISO file. See [Dates and volume headers](#dates-and-volume-headers) | `dub-re-imgburn` |
| 6 | Multisession discs: add a session and keep the files of the earlier sessions | `dub-re-imgburn` |
| 7 | Dual-layer DVDs: layer break, layer 0 size. Media capacity table for CD, DVD and BD | `dub-re-imgburn` |
| 8 | Drive tools: capabilities, tray lock, read speed, close the disc, region code | `dub-re-imgburn` |
| 9 | Burn › USB drive: write an image to one or more USB drives as it is, or make a bootable drive from an ISO (FAT32 or NTFS, BIOS and UEFI). Verify each drive after the write. Show only removable drives and ask before Dub writes | `dub-re-imgburn` (El Torito), `dub-re-wimg` (whole drives) |
| 10 | Create from a folder: Dub examines the folder and offers a project, a burn or an image. See [Create from a folder](#create-from-a-folder) | `dub-re-imgburn` (Build) |

Status: step 1 is done in core: `write_data_disc()` writes 2048-byte sectors to CD-R/RW (TAO), DVD-R/RW (DAO or incremental), DVD+R, DVD+R DL and BD-R (close or finalize), and DVD-RAM, DVD+RW and BD-RE (with the background format of a new DVD+RW). The command-line program writes `.iso` and `.udf` files with `burn` (`--keep-open`, `--write-mode`). The tests use the emulated writer of core; no real disc was written yet. The ISO 9660 and Joliet builder of step 2 is in core (levels 1 to 3, file dates, the volume header, files of 4 GiB and more in more than one extent). `--verify` reads each sector back with READ (10) and compares it with the image. The window writes `.iso` and `.udf` files on **Burn › Disc or floppy** (**Open CUE sheet or image...**), with the **Verify** box and the **Leave the disc open** box. Step 3 is done in core: UDF 1.02, 1.50, 2.00, 2.01, 2.50 and 2.60 (with the metadata partition and its mirror), alone or as a bridge with ISO 9660 and Joliet. The command-line program builds images from files and folders with `build` (`--fs`, `--udf`, `--iso-level`, `--label`). Step 5 is in the window: **Create › Data disc** adds files and folders, shows the space on the selected disc, builds an image file, and gives it to **Burn › Disc or floppy**. The page and `build` also set each field of the volume header (`--publisher`, `--expires` and the others) and the boot images. Step 4 is done in core and in `build` (`--boot`, `--boot-efi` and the other `--boot-...` options) for El Torito: BIOS and UEFI entries, floppy and hard disk emulation, the boot information table, and the hybrid partition table for USB sticks (`--hybrid`, `--hybrid-code`). Step 6 is done in the engine (`append_data_session()`), the command-line program (`build --append`) and the window (**Add session...** on **Create › Data disc**, written on **Burn › Disc or floppy**): Dub reads the start of the last session (READ TOC format 1), opens its ISO 9660 volume from the drive, builds a new volume whose directories also point to the old files, and writes it at the next writable sector. The tests write two sessions to the emulated CD-R and DVD+R of core. Step 7 is done in core (`DataBurnOptions::layer_break`, READ and SEND DISC STRUCTURE format 20h, and the physical format of format 00h), in the engine (`DataBurnSettings::layer_break` and the capacity table `kMediaCapacities`), the command-line program (`burn --layer-break N|half`) and the window (**Layer break** on **Burn › Disc or floppy**, and all discs of the table in the space list of **Create › Data disc**). The layer break of a DVD-Video at a cell boundary is in milestone 7. Step 8 is done in core (`drive_tools.hpp`), the engine (`run_drive_tool()`), the command-line program (`drive`) and the window (**Drive tools...** on **Burn › Disc or floppy**): ReZero, the tray lock, Synchronize Cache, the read speed, the close of a track, a session or the disc, the profile list and page 2Ah, the DVD region (REPORT KEY and SEND KEY, with a typed confirmation), the sector view, and the BD-RE format with or without spare areas. The formatting of a BD-RE before a write is no longer open. Step 9 is in progress: core lists the removable drives and opens them for raw sector access on Linux, Windows and macOS (`deckcast/fs/removable_drive.hpp`). The engine (`write_usb_image()`), the command-line program (`usb`) and the window (**Burn › USB drive**) write an image as it is to one or more drives at the same time and verify each drive. The UEFI mode copies the files of an ISO to a new FAT32 partition (core `write_fat32()` and `make_mbr()`). The UEFI mode reads the files from UDF when the ISO has UDF (core `open_udf()`), so Windows ISOs work. A Windows `install.wim` of 4 GiB or more is split into `.swm` parts on the FAT32 partition (core `split_wim()`), which Windows Setup reads. An ISO with another file of 4 GiB or more gets a FAT32 boot partition and an NTFS partition with all the files (core `write_ntfs()`). A Windows ISO (with `bootmgr`) also boots with BIOS: the MBR and the FAT32 partition get the clean-room BIOS boot code of core (`bios_mbr_code()` and `Fat32Options::bios_boot`), which starts `bootmgr`. Core CI boots this code in QEMU, with a test file and with the BOOTMGR of Windows. A BIOS boot from the NTFS partition and BIOS boot for ISOs without `bootmgr` (for example SYSLINUX or GRUB ISOs, which have their own hybrid MBR and are written as they are) are not planned. Step 10 is done in the engine (`scan_folder()`, `check_video_ts()` and `folder_build_settings()`), the command-line program (`scan`) and the window (**Create › Folder**): Dub finds DVD-Video, DVD-Audio, Blu-ray, a CD image, audio, video or other data, checks the IFO tables of a `VIDEO_TS` folder against its VOB files, and opens the task on **Create › Data disc**, **Burn › Disc or floppy** or **Burn › USB drive**.

## Milestone 4: disc images

| Step | Contents | Reference |
| --- | --- | --- |
| 1 | Core: image container readers and writers: ISO, BIN/CUE, CloneCD (CCD, IMG, SUB), Alcohol (MDS, MDF), Nero (NRG), DiscJuggler (CDI), Roxio Toast (`.toast`), and Apple disk images (`.cdr`, and DMG/UDIF: raw, zlib, bzip2, ADC, LZFSE and LZMA chunks to read; raw and zlib to write). All containers open as one disc model (sessions, tracks, modes, indexes, ISRC, the sub-channel), so the other steps work with each format | `dub-re-buster`, `dub-re-imgburn` |
| 1b | Core and Dub: other CD and DVD image containers that open as one disc model, for Explore, Convert and Burn: GDI, raw TAO/DAO and RAW 2352/2448 with the sub-channel, BlindWrite (B5T, B5I, B6T, B6I), Pinnacle (PDI), Global Image (GI), WinOnCD (C2D), Easy CD Creator (CIF), Virtual CD (VC4, FCD), Gear (P01), PlexTools (PXI), Prassi (GCD) and Rimage (RMG). BlindWrite and WinOnCD are read from their descriptors, after a clean-room format description. The descriptors of the PDI to Rimage containers have no known layout, so core finds their sectors from the sector headers (ECMA-130) and marks the track layout as estimated | `dub-re-buster` |
| 2 | Read mode: read a disc to ISO, BIN/CUE or CloneCD with the sub-channel. Software and hardware retries. Unreadable sectors in the log | `dub-re-imgburn` (Read), `dub-re-buster` |
| 3 | Write an image file to a disc, with all its sessions and tracks | `dub-re-imgburn` (Write) |
| 4 | Image browser and the Explore tab: show the files of ISO 9660, Joliet, Rock Ridge, UDF, HFS and the disk file systems of core, for an image, a disc or a drive, and extract files | `dub-re-buster` |
| 4b | Core: more file systems to read, for the image browser and Explore: HFS+, High Sierra, ext2, ext3 and ext4, Xbox XDVDFS and FATX, SquashFS and CramFS, UFS/FFS (BSD and Solaris), Minix, ReiserFS, XFS, and the 3DO Opera file system. Each one is written from its public specification or documentation, and each one gets tests with images that the tools of its system make (black-box) | `dub-re-buster` |
| 4a | Changes in Explore: add, replace, rename and delete files, write a new session, close a session, finalize a disc, blank a rewritable disc, and change an image in place or write it again. See [Changes in Explore](#changes-in-explore) and [Dates and volume headers](#dates-and-volume-headers) | `dub-re-imgburn` (Build, multisession), `dub-re-buster` |
| 5 | Convert images between formats (**Convert › Disc image**). Checksum files (CRC-16 to BLAKE3). See [Convert menu](#convert-menu), step 1 | `dub-re-buster` |
| 6 | Compressed and virtual disk images: CSO, ZSO, GZ, ZIP, VHD, VHDX, VMDK, VDI, QCOW2 (DMG is in step 1) | `dub-re-buster` |
| 7 | Discovery: write test data and examine the surface of the disc. Speed graph | `dub-re-imgburn` (Discovery) |
| 8 | Forensics, in core so that other programs can use it: deleted files in FAT, exFAT, NTFS, HFS, HFS+, ext and APFS, sessions and tracks that a later session hides or writes over, lost files found by their headers in free space, and forensic images (E01, Ex01, L01). The scans do not write to the drive that they examine. The Explore tab shows the results (Files, Sessions, Lost files). See `external/core/docs/specs/disc-storage.md` | `dub-re-buster` |
| 8a | Preview in Explore: before a copy or an extract, play an audio file (WAV, AIFF, FLAC, MP3 and the other formats of core, and the samples of sampler disks) through the audio output of core, show a picture (JPEG, PNG, GIF, BMP and Photo CD), and show a text file or the bytes of any file. It works for live, deleted, lost and earlier-session files | |

Status: step 1 is done in core for ISO, BIN/CUE, CloneCD, Alcohol 120%, Nero, DiscJuggler (CDI), Toast, CDR and DMG (raw, zlib, bzip2, LZFSE and LZMA chunks). libmirage checks the CloneCD, Alcohol 120%, Nero and DiscJuggler writers in core CI. Core also reads the other Apple images (sparse images, sparse bundles, segmented images, tables in the resource fork, Disk Copy 4.2) and encrypted DMG images (AES-128 and AES-256, versions 1 and 2), and writes encrypted DMG images; hdiutil checks both directions in core CI. `convert`, `files`, `extract` and `check-image` take `--password` (or ask for it), and `convert` encrypts a DMG output with `--new-password`. **Convert › Disc image** and **Explore › Files** ask for the password of an encrypted DMG, and **Convert › Disc image** encrypts a DMG output. Step 5 is done for disc images in the engine (`convert_image()`), the command-line program (`convert`) and the window (**Convert › Disc image**), with checksum files from CRC-16 to BLAKE3. Each container of step 1 is also an output. Core also reads and writes IsoBuster images (IBP and IBQ, with split IBQ parts; a missing sector reads as zeros) and IsoBuster debug dumps (IBDAT and IBADR), from the format description of the IsoBuster reference. `convert` and **Convert › Disc image** write IBP images, and each page that opens disc images opens both kinds. No file that IsoBuster made was tested yet. Step 1b is done for reading: core `open_disc_image()` opens GDI files, raw sector files (from the Q sub-channel when the file has it), BlindWrite and WinOnCD images from their descriptors, and the PDI, GI, CIF, VC4, FCD, P01, PXI, GCD and RMG containers. The BlindWrite and WinOnCD layouts come from a clean-room format description (`dub/clean-room/disc-containers-format.md`), whose BlindWrite model was not checked against real files. The PDI to RMG group is read from the sector headers only: an audio track before the first data track, an audio-only disc and compressed data do not open, and Explore and Convert show "track layout estimated from the sectors". Readers of their descriptors need sample files for a black-box study, or a published description. Step 2 is done in the engine (`read_cd_image()` and `read_data_image()`) and the command-line program (`read`): a CD to each container, a DVD or a BD to an ISO file, software and hardware retries, and a log of the unreadable sectors. The window reads a CD to each container on **Copy › CD or DVD** (**Disc image** and its container list). The window reads a DVD or a BD to an ISO file on the same page, with the software retries and the log. Step 3 is done for CDs in the engine (`burn_image()`), the command-line program (`burn IMAGE`) and the window (**Burn › Disc or floppy**): each container that core opens, and CUE sheets with data tracks or sessions, go to a CD-R or CD-RW with all their sessions and tracks, session at once (core `write_image_disc()`). The verify compares the data tracks. CD-TEXT and R-W sub-channel data of an image, a DVD or BD image with more than one track, and a test on a real drive are still open. Step 4 is in progress: the engine (`open_image_browser()`) and the command-line program (`files` and `extract`) list and extract the files of UDF, ISO 9660, Joliet and Rock Ridge volumes of each disc image, from the last data session. The window does the same on **Explore › Files**. The engine (`open_drive_browser()`), the command-line program (`files --disc` and `extract --disc`) and the page (**Open disc**) also read the disc in a drive: all sessions with the full TOC, else the last session. The tests use the emulated writer of core; no real disc was read yet. HFS volumes (core `open_hfs()`) open in the engine, `files` and `extract` (`--hfs` for the HFS side of a hybrid disc) and **Explore › Files**. Hard disk images (E01, Ex01, VHD, VHDX, VMDK, VDI, QCOW2 and DMG of a disk) open in the engine, `files` and `extract` (`--partition N`) and **Explore › Files** (the **Partition** row): core reads the MBR, GPT and Apple partition map (`read_partitions()`), the FAT12, FAT16 and FAT32 volumes (`open_fat()`), the NTFS volumes with compressed and sparse files (`open_ntfs()`) and the exFAT volumes (`open_exfat()`). A FAT, NTFS or exFAT volume without a partition table opens too. HFS+ and HFSX volumes (core `open_hfsplus()`, from Apple TN1150) open too: alone, inside an HFS wrapper, in a partition, and on the Mac side of a hybrid disc. The engine and **Explore › Files** also open archives (core `open_archive()`: ZIP, 7z, RAR, TAR, CAB, LHA, XAR, CPIO, AR, RPM and compressed files through libarchive, and MacBinary, BinHex, AppleSingle, AppleDouble, StuffIt, compound files such as MSI, SquashFS, CHM and ARJ), and an archive or image inside the open one. Of the formats of 7-Zip that libarchive does not read, only NSIS installers are still open: NSIS has no public format description. Step 6 is done in core (`deckcast/fs/packed_image.hpp` and `deckcast/fs/virtual_disk.hpp`) and in Dub: CSO, ZSO, DAX, GZ, BZ2 and ZIP to read and write, JSO and ISZ to read, and VHD, VHDX, VMDK, VDI and QCOW2 (with differencing chains) to read and write. Each container that core opens works in `convert`, `files`, `extract`, `check-image`, **Convert › Disc image** and **Explore › Files**. `convert` and **Convert › Disc image** also write the first data track as each of these containers. qemu-img, 7-Zip, gzip, bzip2 and unzip check the core files in core CI.

Step 8 is in progress: forensic images are done. Core reads and writes EnCase images of sectors (E01, Ex01) and logical evidence (L01; Lx01 read only), with the stored MD5 and SHA-1 digests. libewf checks them as a black box in core CI. The engine (`make_forensic_image()` and `verify_forensic_image()`) and the command-line program (`forensic` and `forensic-verify`) write a disc image as E01 or Ex01 and a folder as L01, and check an image against its stored digests. The image browser opens the files of an E01 or Ex01 of a disc and of an L01 (`files`, `extract` and **Explore › Files**). The window writes and verifies them on **Explore › Forensic image**. An E01 or Ex01 of a hard disk opens its FAT, NTFS, exFAT, HFS and HFS+ partitions in the image browser. Core finds the deleted files of FAT, exFAT and NTFS, the lost files in free space by their headers, and the files that a later session of a disc deleted or replaced. **Explore › Files** shows them with **Find deleted files** and extracts them (`ImageBrowser::find_recoverable()`). Step 8a is done for audio files, JPEG and PNG pictures, text and bytes on **Explore › Files** (**Preview**, `file_preview.hpp`). The samples of sampler disks come with milestone 5, step 9.

## Milestone 5: floppies (reference design: `dub-re-wimg`)

| Step | Contents |
| --- | --- |
| 1 | Core: FAT12 and FAT16 file systems: make, read and change images. The floppy format table (160 KB to 2.88 MB, DMF and the extra formats). FAT32 read |
| 2 | Floppy images: IMA, IMG, VFD, FLP, and IMZ (zip) files. Inject, extract, delete and rename files. Make folders. Boot sector |
| 3 | Floppy drives: read and write one track at a time, with retries, the track and the head in each error, and "Stop on disk reading error". Format and write |
| 4 | Greaseweazle USB adapters, driven by core without the `gw` host tools, on Windows, Linux and macOS |
| 4a | KryoFlux adapters and raw flux files: read a disk to SCP (the default) or to KryoFlux stream files, decode flux files to sector images, and write sector images through the adapter |
| 5 | Whole drives, USB sticks and memory cards: make an image and restore it. VHD files (fixed, dynamic and differencing) |
| 6 | Batch jobs: read many floppies, one after the other, with names from a pattern |
| 7 | Lists of the files as text, HTML or XML |
| 8 | Core: the floppy file systems of other computers, to read and write in their images: Amiga OFS and FFS (ADF), Atari ST, Apple ProDOS and DOS 3.3, Commodore 1541 (D64), CP/M, Acorn ADFS, and the PC-98 floppy formats |
| 9 | Core: the floppy and disk formats of sampling keyboards, to read their images, preview the samples (step 8a of milestone 4) and extract them as WAV files: Ensoniq EPS, EPS-16 Plus and ASR (also the Giebler EDE, EDA and EDT images), Akai S900, S1000, S2000 and S3000, E-mu Emax, Emax II and Emulator III, and Roland S-series. The Kurzweil and Yamaha samplers use FAT, which core reads already. Read the disks with a floppy drive when it reads their sector layout, else through Greaseweazle or KryoFlux (steps 4 and 4a) |

Step 9 comes from public format descriptions only: the Akai S-series format notes, the Ensoniq disk notes of the user community, and the Giebler image header. E-mu has no public description of its floppy format; its formats need a black-box study of disks that the user owns. The source of other sampler disk tools is not read.

Status: steps 1 and 2 are done. Core makes FAT12 floppy images of 21 formats (the standard formats from 160 KB to 2.88 MB, the two DMF formats and the extra formats of `dub-re-wimg`) and adds, deletes and renames files and folders of FAT12 and FAT16 images, with long names, the label and the boot sector (`make_floppy_image()` and `FatImage`). Core CI checks the images with `fsck.fat` and mtools. Core reads FAT32 (`open_fat()`). The engine (`FloppyImage`), the command-line program (`floppy`) and the window (**Create › Floppy**) make, open and save IMA, IMG, VFD, FLP, DSK and IMZ files, inject, extract, delete and rename files, make folders, set the label, and load and save the boot sector. FAT32 images are read only. Step 7 is done in the engine (`save_file_list()`), the command-line program (`files --list`) and the window (**Save list...** on **Explore › Files**): a list of the files of each image that Dub opens, as text, HTML or XML. Step 8 is in progress: core reads and writes Atari ST MSA files and reads plain `.st` images, and its FAT reader takes the Atari ST boot sector (`deckcast/fs/msa.hpp`). **Explore › Files**, `files`, `extract`, `floppy` and **Create › Floppy** open both, and `floppy` and **Create › Floppy** save both. Step 4 is done in core (`deckcast/fs/greaseweazle.hpp`: the serial ports, the USB protocol of the board, the flux decoder and the MFM track encoder), the engine (`read_floppy_drive()` and `write_floppy_drive()`), the command-line program (`floppy read`, `floppy write` and `floppy adapters`) and the window (the **Floppy drive** row of **Create › Floppy**): read a PC disk into an image with retries and a report of the bad sectors, and write an image to a disk with a verify pass. The format of a read comes from the boot sector. The tests use an emulated board; no real board was used yet. Step 4a is done for KryoFlux stream files (core `deckcast/fs/kryoflux.hpp`, from the public stream file documentation): `floppy`, **Create › Floppy** and **Explore › Files** open a dump (`trackCC.H.raw`), and `floppy` and **Create › Floppy** save an image as a dump. Dub does not drive a live KryoFlux board, because no public description of its USB commands was found and the board needs the firmware of its owner. SCP flux images are done too (core `deckcast/fs/scp.hpp`, from the public SuperCard Pro image specification): `floppy`, **Create › Floppy** and **Explore › Files** open them, and `floppy` and **Create › Floppy** save them. Step 8 also has PC-98 images (core `deckcast/fs/pc98.hpp`: D88, FDI and HDM) and CP/M disks (core `deckcast/fs/cpm.hpp`: IBM 8-inch, Amstrad CPC and PCW). **Explore › Files** reads both. `floppy` and **Create › Floppy** open and save D88 and FDI files of FAT volumes with 512-byte sectors. Step 8 also has Amiga disks: core reads OFS and FFS volumes (`open_amiga()`, from public prose descriptions of AmigaDOS) and makes new ADF images (`make_adf_image()`). Core also decodes Amiga MFM tracks (`decode_amiga_mfm_track()`), so a KryoFlux dump, an SCP file or an HFE file of an Amiga floppy gives an ADF image. **Explore › Files**, `files` and `extract` open ADF files and these flux images. A real Amiga disk was not read yet, and Greaseweazle does not read Amiga tracks from a drive yet. Step 5 is done for USB drives and memory cards: the engine (`read_drive_image()`), `usb IMAGE --from DEV` and **Read to image...** on **Burn › USB drive** read a whole drive into an IMG file or a virtual disk (VHD fixed or dynamic, VHDX, VMDK, VDI or QCOW2) with a verify, and `usb IMAGE --to DEV` and **Burn › USB drive** restore all of them, also differencing disks. Internal hard disks are not offered, because Dub opens only the drives of `list_removable_drives()`. Step 3 is done for USB floppy drives and built-in drives that the system shows as removable drives: `read_floppy_block()` and `write_floppy_block()`, `floppy read|write --device DEV` with `--stop-on-error`, and the drive list and **Stop on disk reading error** on **Create › Floppy**. Step 6 is done in the engine (`run_floppy_batch()`) and the command-line program (`floppy batch PATTERN`, with `--first` and `--count`): Dub asks for each disk, reads it with a Greaseweazle adapter or a drive of the system, and saves it with a name from the pattern (`#` for the number, `{label}` for the label). A disk that fails is asked for again. The window control for batch reads is still open. They read one track at a time, then each sector of a track that fails, with retries, and name each bad sector by cylinder, head and sector. A disk is formatted by writing a new image. A low-level format (FORMAT UNIT) is not done.

Step 9 is in progress. Core reads the disks of the Ensoniq EPS, EPS-16 Plus, ASR and VFX-SD (`open_ensoniq()`), and opens a floppy image file (IMG, IMA, VFD, FLP or DSK) as a file of sectors. Core also decodes HFE floppy images (`decode_hfe()`, HFEv1 to HFEv3) and reads Commodore 1541 disk images (`open_d64()`), the disks of the E-mu SP-12. **Explore › Files** and the command-line program list and extract the files of an Ensoniq floppy image, of an HFE file and of a D64 image. Core reads E-mu E4 volumes (`open_emu_e4()`), as on the E-mu sound library CD-ROMs, and E4 banks (`read_emu_bank()`). It also reads the preset dumps of E-mu SysEx files (`read_emu_presets()`), as in the Proteus preset libraries. **Explore › Files** opens E4 volumes, and its preview lists the presets of a SysEx file, and the presets and samples of an E4 bank, and plays the first sample of the bank. Core also reads the banks (.exb) and sample files (.ebl) of E-mu Emulator X, from a black-box study of the requester's sample sets. The preview lists an Emulator X bank and plays an Emulator X sample file, and the command-line program (`samples`) writes the samples of E4 banks and Emulator X banks and sample files as WAV files with their loops. The window writes the samples of an E-mu bank or sample file as WAV files (**Save samples as WAV** in the preview pane of **Explore › Files**). The SP-12 sounds, the Giebler images, the Akai formats and the E-mu floppy formats (Emulator II, Emulator III and ESi) are still open.

## Milestone 6: CD mastering (reference design: `dub-re-cda`)

Core has the DDP 2.00 fileset, the PQ sheet and the export of a mastered album (`dc_mastering`). This milestone adds the editor.

| Step | Contents |
| --- | --- |
| 1 | Master mode: a disc timeline with events on CD frames (1/75 s), track markers, index markers and pauses. Ripple edits, snap, undo history with names |
| 2 | Fades (five shapes), volume and pan envelopes, two layers with crossfades. The effects of core (`dc_fx`, `dc_mastering`) in place of VST 2 plug-ins |
| 3 | Disc data: ISRC for each track, the catalogue number, CD-Text, pre-emphasis. "Project Time Remaining" against 74 or 80 minutes |
| 4 | Playback with the shuttle, clip check before the export |
| 5 | Export: write the disc (milestone 2), WAV and CUE, a DDP fileset with the PQ sheet. Import CUE sheets |
| 6 | Time formats: CD time, SMPTE, samples, seconds |

Status: core has the disc timeline (`dc_mastering`: `timeline.hpp`, `timeline_render.hpp`, `timeline_disc.hpp` and `timeline_project.hpp`). It has steps 1 to 6 in the engine: the events on two layers, ripple edits, snap and the named undo history, the five fade shapes, the envelopes, the crossfades and the effects, the shuttle and the clip check, the Red Book check, ISRC, the catalogue number and CD-Text, the DDP and WAV and CUE exports, the CUE import and the time formats. Dub has the project (`cd_project.hpp`, `.dubcd` files) and the command-line program (`cd-project`). The window page **Create › Audio CD** has the timeline editor, the transport with the shuttle, the clip check, and the exports to DDP, to WAV and CUE, and to the Burn page. See [window.md](window.md#master-an-audio-cd).

## Milestone 7: DVD mastering (reference design: `dub-re-dvda`)

| Step | Contents |
| --- | --- |
| 1 | Project model: menus with pages, buttons, text, pictures and links. Titles from video clips and slideshows, with chapters. Playlists |
| 2 | Menu editor: safe areas, colour sets for the button states, the rules for the number of buttons and for chapter distance |
| 3 | Themes: built-in themes. Use only art and photos with a free licence (the 80 themes of `dub-re-dvda` use original art and CC0 photos) |
| 4 | Preview that operates like a DVD player: remote navigation, highlights, end actions, timeouts |
| 5 | Encode with FFmpeg (`dc_media`) to NTSC or PAL DVD video |
| 6 | Authoring: `VIDEO_TS` with IFO, VOB and BUP files, menus, highlighted buttons and chapters |
| 7 | Make DVD: an ISO 9660 and UDF image (milestone 3), then write it, with the layer break for DVD-9 |
| 8 | DVD programming: GPRM and SPRM registers, pre- and post-commands, button commands, and the navigation of the DVD-Video virtual machine. Command blocks by default, and a text view of the commands. The preview runs the commands |
| 9 | Dub draws the menus itself: backgrounds, button highlights (sub-pictures) and motion menus. Dub does not need another program to make the menus |
| 10 | Open an existing `VIDEO_TS` folder as a DVD-Video project: read the menus, titles, chapters and commands back into the project. Until this step is done, Dub burns these folders as they are |
| 11 | DVD-Audio authoring moves to milestone 8 |

## Milestone 8: high-resolution mastering (HDCD, DSD and SACD, DVD-Audio)

Core plan: `docs/specs/dsd.md` and `docs/specs/hi-res-mastering.md` in DeckCast core. Core has the DSF and DSDIFF files, DSD to PCM and DoP (core PR 108).

| Step | Contents |
| --- | --- |
| 1 | DSD files in Dub: Create and Copy accept DSF and DSDIFF. An audio CD from DSD files goes through DSD to PCM, with exact track cuts. Preview on a DAC through DoP |
| 2 | HDCD on rips: Copy finds HDCD, keeps the rip bit-exact, shows "HDCD" in the log and the tags, and can make a decoded 24-bit FLAC in addition. Explore and the library show HDCD |
| 3 | SACD images: Copy an SACD ISO to DSF, DSDIFF (DST frames without a change) or FLAC. Explore shows the areas, the tracks and the text |
| 4 | HDCD mastering: in CD mastering (milestone 6), an HDCD output in place of the 16-bit dither. The check decodes the result and gives the difference from the master |
| 5 | DSD mastering: a DSD project with tracks and index markers on SACD frames (1/75 s), cuts without a change of the DSD bits, fades and effects in DXD regions, and PCM masters through PCM to DSD. The SACD rule checker of `dub-re-psa` |
| 6 | SACD outputs: the plant-ready SACD master (the HD layer image, the DSDIFF Edited Master and the CD layer as DDP, see below), DST for multi-channel areas, the SA-CD audio DVD, and an SACD image without encryption for archives |
| 7 | DVD-Audio: `AUDIO_TS` with AMG, ATS, AOB and SAMG files, LPCM or MLP, text and still pictures, and an optional DVD-Video part (milestone 7) for players without DVD-Audio |

Status: step 1 is done for CD masters: the CD master (`master` in the command-line program) takes DSF and DSDIFF files (plain DSD or DST, mono or stereo) through the DSD to PCM converter of core, with exact track cuts. The audio CD burn waits for milestone 2, and the DoP preview needs the audio output of the window. Step 2 is done in the engine, the command-line program (`--hdcd-decode`), the window (**Decode HDCD** and the track status) and the rip catalog of the library (schema version 2). The Explore tab (milestone 4) does not exist yet. When it opens an audio CD, it will show HDCD with the same scan. Step 3 is done in the engine and the command-line program (`sacd`): plain areas to DSF, DSDIFF or FLAC, and DST areas to DSDIFF (frames without a change) or, through the DST decoder of core, to DSF or FLAC. The window has the page **Copy › SACD image** (`--sacd-image` opens an image on it). Explore (milestone 4) does not show SACD images yet. Step 4 is done in core (the mastering chain makes HDCD and checks it with the decoder) and in the command-line program (`master --hdcd`, with WAV, CUE and DDP output). The window gets it with the CD mastering page of milestone 6.

Plant-ready SACD master (step 6): Dub gives the plant everything except two parts that only the plant can add. The package is the complete Scarlet Book HD layer as an image (the master TOC, the area TOCs, the text, and the DST or plain audio sectors), checked by the SACD rule checker of `dub-re-psa`, the DSDIFF Edited Master, and the CD layer as a DDP fileset. The plant adds:

- the disc mark (PSP): a physical change of the pit width that the laser beam recorder writes when it cuts the glass master. It is not in a file, so no program can make it. SACD players look for it.
- the SACD encryption: its keys are licensed to the plant's formatter. Dub does not make SACD encryption or CPPM.

## Milestone 9: Video CD and Super Video CD authoring

Dub makes Video CD 2.0 (VCD) and Super Video CD (SVCD) discs that play in DVD players, VCD players and software players. VCD has MPEG-1 tracks, and SVCD has MPEG-2 tracks. Both have simple menus through playback control (PBC). The scope is the standard VCD 2.0 and SVCD disc only. Step 9 adds an original CD-i player program for VCD. Dub does not ship the CD-i programs of Philips, and it does not make CD-i titles.

Clean room: a format note `dub/clean-room/vcd-format.md` in the project files, from the public descriptions (IEC 62107 for SVCD, and the published descriptions of the VCD 2.0 White Book), with test vectors in `dub/clean-room/vcd-vectors/`. Do not read the source code of other VCD authoring programs.

| Step | Contents |
| --- | --- |
| 1 | Core: CD-ROM XA Mode 2 sectors: Form 1 (2048 bytes, EDC and ECC) and Form 2 (2324 bytes, EDC), the sub-header, and the XA attributes in ISO 9660 directory records. A BIN/CUE writer for a data track and MPEG tracks. Benchmarks for EDC, ECC and the image writer |
| 2 | Encode with FFmpeg (`dc_media`): MPEG-1 for VCD (352×240 or 352×288, 1150 kbit/s video, MPEG-1 Layer II audio at 224 kbit/s, 44.1 kHz) and MPEG-2 for SVCD (480×480 or 480×576, at most 2600 kbit/s together). NTSC or PAL. Stills for menus: 352 and 704 wide for VCD, 480 and 704 wide for SVCD. A check of files that are already MPEG, so that Dub does not encode them again when they agree with the standard |
| 3 | Disc model: the tracks (sequences) with entry points (chapters), the segment items (stills and short clips) and the PBC lists: play lists, selection lists with number keys, next, previous, return and default, timeouts and loops, and end lists |
| 4 | Authoring: the data track with `VCD/` (`INFO.VCD`, `ENTRIES.VCD`, `PSD.VCD`, `LOT.VCD`) or `SVCD/` (`INFO.SVD`, `ENTRIES.SVD`, `PSD.SVD`, `LOT.SVD`, `TRACKS.SVD`, `SEARCH.DAT`), the `SEGMENT` folder, and one Mode 2 Form 2 track for each sequence (`MPEGAV/AVSEQnn.DAT` or `MPEG2/AVSEQnn.MPG`) |
| 5 | Editor and preview: the workspace **Create › Video CD**. The preview operates like a VCD player: number keys, next, previous, return, the timeouts and the end of each list. The menu stills use the menu drawing of milestone 7 |
| 6 | Make the disc: a BIN/CUE image, then write it with the CD writer of milestone 2 (disc-at-once). An optional data area with extra files |
| 7 | Copy and Explore: read the MPEG tracks of a VCD or SVCD (Form 2 sectors) to `.mpg` files, and show the tracks, entries and PBC lists. Open an existing VCD or SVCD image as a project |
| 8 | Tests: the test discs from the vectors play in software players. Tests on real DVD and VCD players (needs hardware) |
| 9 | CD-i: an original VCD player program in the `CDI` folder, for CD-i players with the Digital Video Cartridge. It plays the sequences and the PBC lists with the remote control. Build it with cdi-sdk (clang-retro), whose libcdi plays MPEG streams on the cartridge. Test it in MAME (`cdimono1` with the cartridge) with player firmware from the user. SVCD has no CD-i program, because the cartridge does not decode MPEG-2. **Status:** the player (`player/vcd`) and `vcd_cdi_folder` are done and pass the emulated 68000 test; step 4 puts the folder on each VCD. See [vcd-cdi-player.md](vcd-cdi-player.md) |

The Mode 2 sector code of step 1 is shared with CD-i. If the shelved CD-i work adds it to core first, step 1 uses that code.

## Milestone 10: CD+EG, CD+MIDI and Photo CD

Clean room: `dub/clean-room/cd-subcode-modes.md` (CD+EG and CD+MIDI) and `dub/clean-room/photo-cd-format.md` (Photo CD) in the project files, with test vectors. Do not read the source code of other readers.

| Step | Contents |
| --- | --- |
| 1 | Core: CD+EG and CD+MIDI in the R to W sub-channel, next to CD+G: find the mode of each pack, the CD+EG instructions (the extended colour table and the second plane), and the CD+MIDI packs with their timing. Benchmarks for the pack decode |
| 2 | Copy: the rip finds CD+EG and CD+MIDI as it finds CD+G. CD+EG goes to a `.cdg` file next to the audio file. CD+MIDI goes to a Standard MIDI File (`.mid`) next to the audio file. The status bar and the log give the kind of the disc |
| 3 | Burn: write CD+EG and CD+MIDI discs from 2448-byte BIN files, as for CD+G (milestone 2, step 6) |
| 4 | Core: Photo CD: the `PHOTO_CD` folder (`INFO.PCD`, `OVERVIEW.PCD`, `IMAGES`), the Image Pac files at each resolution (Base/16 to 16Base, and 64Base on Pro discs), and Photo YCC to RGB. Benchmarks for the decode |
| 5 | Copy and Explore: show the pictures of a Photo CD disc or image, and convert them to PNG or TIFF at a resolution that the user selects. Keep the disc as a BIN/CUE image (Mode 2), as for CD-i |
| 6 | Core: Photo CD writer: the Image Pac encoder (Base/16 to 16Base, with the residual Huffman coding), PhotoYCC from RGB, `INFO.PCD` and `OVERVIEW.PCD`, and the Mode 2 Form 1 disc image (ISO 9660 with the XA marker, the `PHOTO_CD` and `CDI` folders). A new disc reads back through step 4. Benchmarks for the encode |
| 7 | Burn: make a Photo CD from a folder of pictures. Dub writes a BIN/CUE image or burns the disc. It can add a new session to a multisession Photo CD |
| 8 | Tests on real discs and on Photo CD players (needs hardware). The clean-room note lists the fields that players can need and that no sample shows (`INFO.PCD` session records, Base-only pacs) |
| 9 | CD-i viewer: an original 68000 program in the `CDI` folder of each new Photo CD, and each picture again in DYUV, so that a CD-i player shows the disc. See [photo-cd-viewer.md](photo-cd-viewer.md) |

Dub writes discs that work with existing Photo CD readers and players. The `CDI` folder has only the Dub viewer, not the programs of Philips or Kodak.

Status: steps 1, 2, 4 to 6 and 9 are done, and step 7 makes the disc image. The viewer of step 9 runs on an emulated 68000 in CI; a test on a CD-i player (MAME with player firmware, or a real player) is still open. Core decodes CD+EG and CD+MIDI packs (`deckcast/cd/subcode_modes.hpp`), and the rip writes `.cdg` files for CD+EG and `.mid` files for CD+MIDI. Core reads Photo CDs (`deckcast/fs/photo_cd.hpp`): Base/16 to 16Base, without 64Base. The command-line program (`photocd`) and the page **Copy › Photo CD** copy the pictures to PNG or TIFF, and the disc image rip keeps the disc as BIN/CUE. Core writes Photo CDs (`deckcast/fs/photo_cd_writer.hpp` and `cd_sector.hpp`), and a new disc image is the same, byte for byte, as the clean-room sample disc. The `photocd-make` command and the page **Create › Photo CD** make a BIN/CUE image from pictures. The burn of step 7 waits for milestone 2, and a new session on a multisession Photo CD waits for a sample disc (the clean-room note does not know the `INFO.PCD` session records). Explore (milestone 4) does not show Photo CDs yet. Step 3 waits for the CD+G burn of milestone 2. No real CD+EG, CD+MIDI or Photo CD disc was tested.

Karaoke authoring (CD+G and CD+EG) belongs to DeckCast Vox. Dub writes these discs only.

## Milestone 11: MiniDisc mastering and ripping

Clean room: `dub/clean-room/minidisc-format.md` in the project files. It describes the NetMD USB protocol, the UTOC, the titles and groups, the track sizes and AEA files. Its sources are the public NetMD and MiniDisc TOC notes, the public AV/C specification and a study of the NetMD files of SonicStage 4.3 (from the SonicStage archive on archive.org). Do not read the source code of other MiniDisc programs.

A NetMD recorder connects through USB. Dub uses NetMD to read and change the disc (titles, groups, track order), to control the deck, and to send or get audio. Recording on a MiniDisc is always in real time, or through the encrypted NetMD download. Getting audio back is in real time, except on the MZ-RH1.

| Step | Contents |
| --- | --- |
| 1 | **Done (core PR 198).** Core `dc_minidisc`: the disc title with groups, half-width titles and the title cells, UTOC sectors 0 to 2, the track layout of a disc (SP, SP mono, LP2, LP4, clusters), AEA files, the NetMD device list, the USB control transport, the command frames and the device class for titles, track data, editing and playback. Tests on an emulated device. Benchmarks |
| 2 | Core: the USB transport of each platform (libusb on Linux and macOS, WinUSB on Windows). On Windows the device needs the WinUSB driver; the Sony driver does not let other programs open it. NetMD devices in the Devices rail. The reply layouts that only a device can confirm (capacity, track length, LP4 codes, full-width titles) |
| 3 | **Explore › MiniDisc**: the disc title, the groups and the tracks with their titles, lengths and modes. Rename, group, move, erase, join and divide tracks. Full-width titles when step 2 confirms the descriptor |
| 4 | **Create › MiniDisc**: a project of tracks from audio files or from the CD mastering timeline (milestone 6). The mode, the titles and the groups, a capacity meter (`plan_disc`), and a warning when a title is changed to half-width |
| 5 | **Burn › MiniDisc, real time**: Dub plays the project to an optical or analogue output of the sound card, and drives the deck with NetMD (record, pause, a track mark at each track). Then it writes the titles and the groups. No encryption is needed |
| 6 | **Burn › MiniDisc, digital download**: the NetMD secure commands send the audio to the device faster than real time, in SP, LP2 or LP4. Core part **in review (core PR 198)**: `download_track` in `dc_minidisc`. The keys come from a build-time secret (see below). The Dub page needs step 2 and an ATRAC3 encoder for LP2 and LP4. For SP, the device encodes the PCM |
| 7 | **Copy › MiniDisc, real time**: Dub plays each track with NetMD, records the optical or analogue input, cuts the tracks at the lengths that the device gives, and writes tagged FLAC files with the disc and track titles |
| 8 | **Copy › MiniDisc, digital**: the MZ-RH1 gives the recorded data over USB. Study the `NetMDImport2Object` commands of SonicStage. Dub keeps SP tracks as AEA files and LP tracks as ATRAC3 WAV files, and decodes them to FLAC with the FFmpeg ATRAC decoders |
| 9 | Hi-MD: discs in Hi-MD mode are USB mass storage with a FAT file system. Study `HiMD.dll` of SonicStage for the track index and the audio files. Read and write Hi-MD discs |
| 10 | Tests on real devices: an older NetMD model (MZ-N707 or similar), a Hi-MD model (MZ-NH700 or MZ-RH10) and the MZ-RH1 (needs hardware) |

Decision for step 6: the download uses the published key exchange that open-source NetMD programs use. A separate clean-room pass wrote its description (`dub/clean-room/netmd-download.md` in the project files). The keys are not in the source tree: the build reads them from a key file, and CI gets the file from the `NETMD_KEYS` secret of `deckcast/core`. A build without the keys records MiniDiscs in real time only (step 5).

Status: step 1 and the core part of step 6 are in review. The real-time paths (steps 5 and 7) need no encryption.

## Convert menu

The **Convert** menu is in the menu bar, between **View** and **Tools**. Each item opens a page with a list of input files, the output format and its settings, and an output folder with a name pattern. A job converts all files of the list, one after the other, in the queue of the rail. The command-line program has the same functions (`deckcast-dub-cli convert`). A conversion never changes the input files.

| Step | Contents | When |
| --- | --- | --- |
| 1 | **Done.** The menu and the page frame. **Disc image**: each container that core reads (ISO, BIN/CUE, CloneCD, Alcohol, Nero, DiscJuggler, Toast, CDR, DMG) to each container that core writes. The page shows the sessions and the tracks of the input, and tells what the output format cannot keep (for example, an ISO file keeps only the first data track, and an MDS file does not keep CD-TEXT). Checksum files of the output: CRC-16, CRC-32 (SFV), CRC-32C, CRC-64, Adler-32, XXH3-64, XXH3-128, MD5, ED2K, SHA-1, SHA-224, SHA-256, SHA-384, SHA-512, SHA-512/256, SHA3-256, SHA3-512, BLAKE2s, BLAKE2b and BLAKE3. **Check tracks**: the checksums of each track, and the check against DAT files of Redump, TOSEC and No-Intro | After milestone 4, step 1 (this is milestone 4, step 5) |
| 2 | **Done.** **Audio files**: each file that core decodes (FFmpeg) to FLAC, ALAC, WAV, AIFF, and the lossy codecs that the FFmpeg build has (MP3, AAC, Opus, Vorbis). DSF and DSDIFF (plain DSD or DST) to PCM through the DSD to PCM converter of core, and PCM to DSF or DSDIFF through the modulator of core. Sample rate, bit depth and dither. The tags and the front cover stay | Now: core has the decoders, the encoders and the encode queue |
| 3 | **Floppy or disk image**: IMA, IMG, VFD, FLP and IMZ, VHD (fixed and dynamic) and raw drive images, and flux files (SCP, KryoFlux stream files) to sector images | With milestone 5 |
| 4 | **Pictures**: Photo CD Image Pacs (`.pcd`) to PNG or TIFF at a selected resolution, and PNG or TIFF to Image Pacs. The engine has this in Copy › Photo CD | With milestone 10 |
| 5 | **Video files**: input is each video file that the FFmpeg build of core decodes, also older formats: MPEG-1 and MPEG-2 (`.mpg`, `.mpeg`, `.dat` of a Video CD, `.vob`), AVI (Cinepak, Indeo, Microsoft Video 1, MJPEG, DivX and Xvid), Bink and Smacker, QuickTime (`.mov`), RealMedia, ASF and WMV, FLV, DV and MPEG-4 Part 2. The output is MPEG-1 for Video CD, MPEG-2 for Super Video CD and DVD-Video, and the other encoders that the FFmpeg build has. Core needs a video decoder and encoder in `dc_media` for this: today `dc_media` has audio only | With milestones 7 and 9 |

## Not planned now

- The SACD disc mark (PSP) and the SACD encryption: the plant adds them when it cuts (milestone 8, step 6 gives the plant-ready master).
- CD+G authoring (`dub-re-kbpro`): this belongs to DeckCast Vox. Dub writes CD+G discs only.
- Vendor commands to change the DVD book type and disc changers from `dub-re-imgburn`.
- Self-extracting floppy images from `dub-re-wimg`: they are Windows programs.

## Open items

- macOS drive access is not in core at this time.
