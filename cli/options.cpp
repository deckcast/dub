// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/base/types.hpp>

#include "options.hpp"

#include <deckcast/dub/partition_plan.hpp>
#include <deckcast/dub/version.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <filesystem>
#include <string_view>
#include <system_error>

namespace dc::dub::cli {

namespace {

/// Gives the text field of the volume header that an option sets, or nullptr for another option.
std::string* header_text_field(HeaderFields& h, std::string_view option) {
    const std::pair<std::string_view, std::string*> fields[] = {
        {"--system", &h.system},
        {"--volume-set", &h.volume_set},
        {"--publisher", &h.publisher},
        {"--preparer", &h.preparer},
        {"--application", &h.application},
        {"--copyright-file", &h.copyright_file},
        {"--abstract-file", &h.abstract_file},
        {"--bibliographic-file", &h.bibliographic_file},
    };
    for (const auto& [name, field] : fields) {
        if (name == option) {
            return field;
        }
    }
    return nullptr;
}

/// Gives the date field of the volume header that an option sets, or nullptr for another option.
fs::DateTime* header_date_field(HeaderFields& h, std::string_view option) {
    const std::pair<std::string_view, fs::DateTime*> fields[] = {
        {"--created", &h.created},
        {"--modified", &h.modified},
        {"--expires", &h.expires},
        {"--effective", &h.effective},
    };
    for (const auto& [name, field] : fields) {
        if (name == option) {
            return field;
        }
    }
    return nullptr;
}

/// Reads a whole decimal integer in a range.
std::optional<int> to_int(std::string_view text, int low, int high) {
    int value = 0;
    const auto* end = text.data() + text.size();
    const auto [ptr, ec] = std::from_chars(text.data(), end, value);
    if (ec != std::errc{} || ptr != end || value < low || value > high) {
        return std::nullopt;
    }
    return value;
}

/// Reads a list of track numbers and ranges, for example "1,3-5".
std::optional<std::vector<int>> to_tracks(std::string_view text) {
    std::vector<int> tracks;
    while (!text.empty()) {
        const auto comma = text.find(',');
        const auto item = text.substr(0, comma);
        const auto dash = item.find('-');
        const auto first = to_int(item.substr(0, dash), 1, 99);
        const auto last = dash == std::string_view::npos ? first : to_int(item.substr(dash + 1), 1, 99);
        if (!first || !last || *last < *first) {
            return std::nullopt;
        }
        for (int n = *first; n <= *last; ++n) {
            tracks.push_back(n);
        }
        text = comma == std::string_view::npos ? std::string_view{} : text.substr(comma + 1);
    }
    return tracks;
}

/// Reads a format name: wav or a codec.
std::optional<std::optional<media::Codec>> to_format(std::string_view name) {
    if (name == "wav") {
        return std::optional<media::Codec>{};
    }
    if (name == "flac") {
        return media::Codec::flac;
    }
    if (name == "alac") {
        return media::Codec::alac;
    }
    if (name == "mp3") {
        return media::Codec::mp3;
    }
    if (name == "aac") {
        return media::Codec::aac;
    }
    if (name == "opus") {
        return media::Codec::opus;
    }
    if (name == "vorbis" || name == "ogg") {
        return media::Codec::vorbis;
    }
    return std::nullopt;
}

}  // namespace

/// Writes the commands and the options.
std::string usage() {
    return "Usage: deckcast-dub-cli <command> [options]\n"
           "\n"
           "Commands:\n"
           "  rip            Rip the disc (the default when options are given)\n"
           "  info           Show the disc: TOC, gaps, disc IDs, CD-TEXT and the album data\n"
           "  drives         List the CD drives\n"
           "  offset         Find the read offset of the drive: the drive offset list, and a check with\n"
           "                 the disc in the drive (a disc that AccurateRip has). Use two or more discs.\n"
           "  version        Show the version, the source code URL and the third-party components\n"
           "  licenses       Show the full licence text and the notices of the third-party components\n"
           "  sacd IMAGE     Copy the tracks of an SACD image (ISO) to DSF, DSDIFF or FLAC files\n"
           "  master FILE... Master audio files (also DSF and DSDIFF) to an audio CD: 16-bit WAV files and a\n"
           "                 CUE sheet\n"
           "  cd-project INPUT...  Open a CD mastering project (.dubcd), a CUE sheet or audio files: show the\n"
           "                 track list and the disc check, then export or save it\n"
           "  photocd IMAGE  Copy the pictures of a Photo CD image (CUE, BIN or ISO), or one Image Pac\n"
           "                 file (IMGnnnn.PCD), to PNG or TIFF files\n"
           "  photocd-make PICTURE...  Make a Photo CD disc image (BIN and CUE) from pictures (JPEG, PNG, BMP,\n"
           "                 GIF, TGA or PCD) and folders of pictures\n"
           "  build PATH...  Make a data image (.iso or .udf) from files and folders: ISO 9660, Joliet\n"
           "                 and UDF\n"
           "  burn CUE       Write an audio CD from a CUE sheet with WAV, FLAC or BIN files\n"
           "  burn ISO       Write a data image (.iso or .udf) to a CD, DVD or BD\n"
           "  burn IMAGE     Write a disc image (.ccd, .mds, .nrg, .cdi, .gdi, .dmg, .toast, .cdr, raw sectors,\n"
           "                 BlindWrite and other containers, or a CUE sheet with data tracks) to a CD, with\n"
           "                 all its sessions and tracks\n"
           "  copy           Copy the audio CD: read it to an image in the temporary folder, then write\n"
           "                 the copies with the same drive or with --target\n"
           "  verify CUE     Compare the disc in the drive with a CUE sheet, sector by sector, with MD5\n"
           "  media          Show the writable disc: blank, appendable or closed, CD-R or CD-RW, free space\n"
           "  erase          Erase the CD-RW in the drive\n"
           "  usb [IMAGE]    List the USB drives, write an image to the USB drives of --to, or read\n"
           "                 the drive of --from into an image\n"
           "  scan FOLDER    Examine a folder: DVD-Video, DVD-Audio, Blu-ray, a CD image, audio, video or data,\n"
           "                 and the tasks that agree with it\n"
           "  drive [TOOL [VALUE]]  Run a drive tool (default: info). TOOL is info, lock, unlock, rezero,\n"
           "                 sync, speed KBPS (0 for the maximum), close-track N, close-session,\n"
           "                 close-disc, region, set-region N, format-bd, format-bd-no-spare, sector LBA\n"
           "                 or raw-sector LBA\n"
           "  convert IMAGE OUTPUT  Convert a disc image (ISO, BIN/CUE, CloneCD, Alcohol, Nero, Toast, CDR,\n"
           "                 DMG, GDI, raw TAO/DAO/2352/2448, SCRAM, SCM, BlindWrite, PDI, GI, C2D, CIF, VC4,\n"
           "                 P01 or PXI)\n"
           "                 to another format. The extension of OUTPUT selects the format. IMAGE can also\n"
           "                 be a compressed ISO (CSO, ZSO, JSO, DAX, ISZ, GZ, BZ2, ZIP) or a virtual\n"
           "                 disk (VHD, VHDX, VMDK, VDI, QCOW2)\n"
           "  read OUTPUT    Read the disc in the drive to an image file (Read mode). A CD gives BIN/CUE,\n"
           "                 CloneCD, Alcohol, Nero, ISO, Toast, CDR or DMG; a DVD or a BD gives an ISO file.\n"
           "                 The extension of OUTPUT selects the format. A log file is written next to it\n"
           "  files IMAGE [PATH]  List a folder of a disc image (default: the root folder): UDF, ISO 9660,\n"
           "                 Joliet, Rock Ridge or HFS, from the last data session, or the files of an\n"
           "                 L01 or Lx01 forensic image. --disc in the place of\n"
           "                 IMAGE reads the disc in the drive (CD, DVD or BD)\n"
           "  extract IMAGE [PATH...]  Extract files and folders of a disc image or, with --disc, of the\n"
           "                 disc in the drive (default: all) into --out\n"
           "  convert-audio FILE...  Convert audio files (also DSF and DSDIFF) to FLAC, ALAC, WAV, AIFF, MP3,\n"
           "                 AAC, Opus, Vorbis, DSF or DSDIFF. The tags and the pictures stay\n"
           "  check-image IMAGE  Give the CRC-32, MD5, SHA-1 and SHA-256 of each track of a disc image (or of\n"
           "                 an ISO file), and check them against Redump, TOSEC or No-Intro DAT files\n"
           "  forensic SOURCE OUTPUT  Write a forensic image: a disc image as E01 or Ex01, or a folder or a file\n"
           "                 as L01. The extension of OUTPUT or --format selects the format\n"
           "  forensic-verify IMAGE  Check an E01, Ex01, L01 or Lx01 image: each chunk, the stored MD5 and\n"
           "                 SHA-1 digests and, for L01, the MD5 digest of each file\n"
           "  samples FILE...  Save the samples of E-mu sampler files as WAV files in --out (default: the\n"
           "                 current folder): E4 banks (.E4B), Emulator X banks (.exb, with the SamplePool\n"
           "                 folder next to them) and Emulator X sample files (.ebl). Loops go in a smpl chunk\n"
           "  floppy ACTION IMAGE [ARG...]  Make or change a FAT floppy image (IMA, IMG, VFD, FLP, DSK or\n"
           "                 IMZ). ACTION is one of: new (--format, --label), info, list [FOLDER],\n"
           "                 add SOURCE... (--to FOLDER, --replace), extract [PATH...] (--out, --overwrite),\n"
           "                 delete PATH..., rename PATH NAME, mkdir PATH..., label [TEXT],\n"
           "                 boot-load FILE, boot-save FILE and save OUTPUT (for example IMA to IMZ).\n"
           "                 \"floppy formats\" lists the formats of --format (default: \"1.44 MB\")\n"
           "                 read and write use a drive (--port, --device); \"floppy batch PATTERN\" reads\n"
           "                 many disks into files named by PATTERN (# is the number, {label} the label;\n"
           "                 --first N, --count N); \"floppy adapters\" lists the drives;\n"
           "                 \"floppy make IMAGE SOURCE... --system SYSTEM\" makes an image of another computer\n"
           "                 (--format, --label); \"floppy systems\" lists the systems and their formats\n"
           "  dvd ACTION PROJECT [ARG...]  Make or change a DVD-Video project (.dubdvd). ACTION is one of:\n"
           "                 new (--name, --standard ntsc|pal, --aspect 4:3|16:9, --disc dvd5|dvd9), info,\n"
           "                 check, add-title VIDEO (--name; adds a button to the main menu),\n"
           "                 add-slideshow PICTURE... (--name), add-chapter TITLE TIME (--name; TITLE is\n"
           "                 the id or the name, TIME is SS, MM:SS or HH:MM:SS with a fraction),\n"
           "                 scenes TITLE (a scene selection menu with a button on the main menu),\n"
           "                 encode FOLDER (an MPEG-2 file for each title; --video-kbps N, default: fits the\n"
           "                 disc, --audio-kbps N, default 192) and author FOLDER (VIDEO_TS and AUDIO_TS:\n"
           "                 encodes the titles and the menus, then writes the disc files; the same rate\n"
           "                 options, --keep-streams keeps the encoded streams in DUB_STREAMS) and image\n"
           "                 FOLDER ISO (the ISO 9660 and UDF image of the authored FOLDER, files in DVD\n"
           "                 order; a DVD-9 image gets its layer break, and \"burn ISO --layer-break half\"\n"
           "                 uses it), script NAME [FILE] (prints the script, or sets it from the text in\n"
           "                 FILE, - for standard input; see cli.md for the commands), start-script MENU\n"
           "                 SCRIPT|none (runs before each page of the menu), add-button MENU LINK...\n"
           "                 (--name; LINK is for example \"title 3\" or \"script 9\") and menu MENU\n"
           "                 (--background FILE|none: a picture, or a video that loops; --music FILE|none;\n"
           "                 --length auto|TIME), and import FOLDER (a new project from an existing VIDEO_TS\n"
           "                 folder: the titles, chapters, menus, buttons and links; the video is copied\n"
           "                 next to the project)\n"
           "  vcd ACTION PROJECT [ARG...]  Make or change a Video CD or Super Video CD project (.dubvcd). ACTION\n"
           "                 is one of: new (--name, --standard ntsc|pal, --svcd, and the options of set), info,\n"
           "                 check, add-title, add-slideshow, add-chapter, scenes, add-button and menu (as for\n"
           "                 dvd), set (--album ID, --cdi-player on|off, --files FOLDER|none adds the files\n"
           "                 of a folder, --video-kbps N for a Super Video CD) and image BIN (the disc image: a\n"
           "                 BIN file and a CUE sheet for \"burn\"; --overwrite, --keep-streams).\n"
           "                 \"vcd make BIN VIDEO...\" (with the options of new and image) makes the image\n"
           "                 from video files without a project, with a menu (--no-menu leaves it out)\n"
           "  dsd ACTION PROJECT [ARG...]  Make or change an SACD album project (.dubsacd). ACTION is one of:\n"
           "                 new (--title, --artist, --multichannel 5|6, --no-stereo), info, check, add FILE...\n"
           "                 (DSF, DSDIFF or PCM files: a clip and a track for each), track N (--title,\n"
           "                 --performer, --isrc, --start, --length, --index TIME, --index none), clip N\n"
           "                 (--start, --length, --gain DB, --fade-in, --fade-out, --curve), album (--title,\n"
           "                 --artist, --catalog, --image-name, --genre N, --date YYYY-MM-DD) and master FILE\n"
           "                 (the DSDIFF Edited Master of an area; --dst codes it with DST), image FILE (the SACD disc "
           "image: --dst-stereo,\n"
           "                 --overwrite) and cd-layer FOLDER (the CD layer of the stereo area: a WAV\n"
           "                 file for each track and a CUE sheet; --ddp FOLDER, --overwrite) and audio-dvd FOLDER "
           "(the\n"
           "                 SA-CD audio DVD: a DSF file for each track; --iso FILE, --overwrite). --multichannel\n"
           "                 and --disc N select the area and the disc; times are MMM:SS:FF (75 frames each second)\n"
           "  capture ACTION CAPTURE [FILE]  Open a LaserDisc or tape capture that Dub, ld-decode or vhs-decode\n"
           "                 decoded (.tbc or .cvbs). ACTION is one of: info, chapters, or export FILE. The extension\n"
           "                 of FILE selects the export: .mkv (FFV1) or .mov (ProRes) for the video with its\n"
           "                 sound, .png or .tiff for one frame, .wav or .flac for the sound, and .cue for a disc\n"
           "                 image of the digital track. Options: --first N and --count N (frames, from 1),\n"
           "                 --picture N (start at a picture number of the disc), --sound N (an analogue sound,\n"
           "                 from 1), --digital (the digital sound), --no-colour, --no-sound, --overwrite, --quiet\n"
           "  capture decode RAW FILE.tbc  Decode the raw capture of a LaserDisc, a VHS tape or an S-VHS tape (.ldf,\n"
           "                 .lds, .flac, .s16, .u16, .s8 or .u8) to a file set that the other actions open. capture "
           "info also shows a raw\n"
           "                 capture. Options: --start S and --length S (seconds), --medium laserdisc|vhs|svhs,\n"
           "                 --system ntsc|pal|pal-m, --long-play (an NTSC tape with the speed LP), --rate N\n"
           "                 (million samples in a second), --no-sound, --no-digital, --threads N, --overwrite, "
           "--quiet\n"
           "  dvda FOLDER FILE... [--group FILE...]  Make a DVD-Audio disc in FOLDER: an AUDIO_TS folder of LPCM\n"
           "                 audio and an empty VIDEO_TS. Each group is one title of gapless tracks (1 to 9 groups,\n"
           "                 99 tracks in all). --rate N, --bits 16|24 and --channels 1|2 set the format of the\n"
           "                 group before them (default: the rate and speakers of its first file, 24 bits);\n"
           "                 --layout CODE|mono|stereo|2.1|3.0|quad|4.1|5.0|5.1 sets surround, --rate2 N and\n"
           "                 --bits2 16|24 set channel group 2 (half rate of 88.2/96 kHz, or 16 bits);\n"
           "                 --order dvda-author|groups sets the order of the surround samples;\n"
           "                 --iso FILE (a disc image), --label TEXT, --overwrite\n"
           "  partition ACTION TARGET [ARG...]  Report, change or format the partitions of a USB drive, a\n"
           "                 memory card or a disk image file (TARGET). ACTION is one of: report (--deep,\n"
           "                 --json), mbr (the MBR viewer: the fields, the name of the boot code from\n"
           "                 known checksums, and a dump; --json), show, new TYPE (--create SIZE makes\n"
           "                 the image file), add KIND [SIZE]\n"
           "                 (--logical), delete N, resize N SIZE, grow N [SIZE] (no SIZE: the free space\n"
           "                 after it), shrink N [SIZE] (no SIZE: the smallest size of the file system),\n"
           "                 move N FIRST (copies the data), copy N\n"
           "                 [FIRST] (a new partition with the data), name N TEXT, boot N on|off, format N\n"
           "                 fat32|exfat|ntfs (--label) and erase N|all [quick|zeros|random|3pass] (zeros,\n"
           "                 random and 3pass are secure erases of all sectors), check N (a read-only\n"
           "                 check of the file system: NTFS, FAT, exFAT, ext, HFS, HFS+; --json; exit\n"
           "                 code 4 for problems) and repair N (repairs a FAT, exFAT, ext, HFS+ or NTFS\n"
           "                 file system as fsck does; this may cause data loss, so it asks first). TYPE is\n"
           "                 gpt, mbr (msdos), apple (mac), bsd, sun, sgi (dvh), amiga, atari or pc98.\n"
           "                 SIZE is 512M, 4G, 2048s and so on; no SIZE uses the rest of the free space.\n"
           "                 resize, grow and shrink also resize a FAT, exFAT, NTFS, ext2/3/4, HFS+ or\n"
           "                 Linux swap file system (XFS: grow only).\n"
           "                 \"partition kinds\" lists the KINDs. Changes ask first (--yes does not ask)\n"
           "  wipe TARGET [PATH...]  Securely erase files and folders of a FAT, exFAT or NTFS volume on a USB\n"
           "                 drive, a memory card or a disk image file (TARGET): their clusters (with the\n"
           "                 slack) are written over with --mode, then FAT and exFAT delete the entries\n"
           "                 and their names (NTFS keeps the files with the new data). --deleted writes\n"
           "                 over the deleted files that the scan finds, --free-space over all free\n"
           "                 clusters. --partition N, --mode zeros|random|3pass (default: zeros, with a\n"
           "                 check). It asks first (--yes does not ask)\n"
           "  volume ACTION TARGET [ARG...]  Change the files of a FAT, exFAT or NTFS volume on a USB drive,\n"
           "                 a memory card or a disk image file (TARGET). ACTION is one of: add SOURCE...\n"
           "                 (files and folders of the computer; --to FOLDER, --replace), mkdir PATH...,\n"
           "                 rename PATH NAME and delete PATH... (asks first; --yes does not ask).\n"
           "                 --partition N selects the partition. NTFS must be clean (no Fast startup);\n"
           "                 --chkdsk repairs it with chkdsk first (Windows, as an administrator)\n"
           "  checksum PATH...  Write checksum files of files, groups of files and folders. With --check, the\n"
           "                 PATHs are checksum files, and the program checks the files that they name\n"
           "  menus [ACTION]  Show (status, the default), add (install) or remove (remove) the item\n"
           "                 \"Checksums with DeckCast Dub\" of the file manager menus of this user\n"
           "  file-types [ACTION]  Show (status, the default), add (install) or remove (remove) the\n"
           "                 connection of the Dub projects and the disc images to the window program\n"
           "  forensic-mode [ACTION]  Stop the system from mounting USB drives and memory cards that you\n"
           "                 connect (on), permit it again (off), or show the state (status, the default).\n"
           "                 Windows: SAN policy, automount and USB write protection (as an administrator).\n"
           "                 Linux: a udev rule (pkexec asks for the password). macOS: until you press Enter\n"
           "  help           Show this text\n"
           "\n"
           "Options:\n"
           "  --drive DEV          The drive, for example /dev/sr0 or D: (default: the first drive)\n"
           "  --out DIR            The output folder (default: the current folder)\n"
           "  --format F           flac (default), wav, alac, mp3, aac, opus or vorbis\n"
           "  --level N            The compression level of the codec\n"
           "  --bitrate N          The bit rate of lossy codecs, in kbit/s\n"
           "  --pattern P          The file name pattern (default: {album_artist}/{album}/{track:2} {title})\n"
           "  --gaps M             previous (default), leave-out or next\n"
           "  --offset N           The read offset correction of the drive, in samples (default: the\n"
           "                       AccurateRip drive offset list, or 0 when the drive is not in it)\n"
           "  --no-offset-list     Do not use the drive offset list (the offset is 0 without --offset)\n"
           "  --tracks LIST        The tracks to rip, for example 1,3-5 (default: all)\n"
           "  --min-reads N        The equal reads that each sector needs (default: 2)\n"
           "  --max-reads N        The most reads of a sector (default: 16)\n"
           "  --no-c2              Do not use the C2 error pointers of the drive\n"
           "  --test-and-copy      Read each track two times (a test read, then the copy) and compare the CRCs\n"
           "  --speed N            The read speed in kB/s (176 is 1x)\n"
           "  --release N          Use the Nth MusicBrainz release, from 1 (default: the best match)\n"
           "  --no-musicbrainz     Do not look up the album at MusicBrainz\n"
           "  --no-accuraterip     Do not get the AccurateRip database\n"
           "  --no-ctdb            Do not check the rip against the CUETools database (CTDB)\n"
           "  --no-ctdb-repair     Do not repair the rip with the CTDB repair data\n"
           "  --ctdb-submit        Send a good rip to CTDB (the checksums, the repair data, the drive name,\n"
           "                       the artist and the title; no audio and no personal data)\n"
           "  --no-cdg             Do not write .cdg and .mid files for a CD+G, CD+EG or CD+MIDI disc\n"
           "  --hdcd-decode        Also write a decoded 24-bit file of each HDCD track, in \"HDCD 24-bit\"\n"
           "  --image              Rip a disc image (BIN, CUE and SUB) and no track files\n"
           "  --no-sub             Do not write the SUB file (the sub-channel) of a disc image\n"
           "  --library            Add the files to the shared DeckCast library and record the rip\n"
           "  --database FILE      Add the files to the library in a SQLite database file\n"
           "  --keep-wav           Keep the WAV files after the encode\n"
           "  --overwrite          Replace files that exist\n"
           "\n"
           "  --no-cue             Do not write a CUE sheet\n"
           "  --no-log             Do not write a rip log\n"
           "  --quiet              Do not show the progress\n"
           "\n"
           "Options of sacd (with --out, --pattern, --tracks, --level and --overwrite):\n"
           "  --format F           dsf (default), dsdiff or flac. dsdiff keeps DST frames; dsf and flac decode them\n"
           "  --multichannel       Copy the multi-channel area (default: the stereo area)\n"
           "  --rate N             The FLAC sample rate: 88200 (default) or 176400\n"
           "\n"
           "Options of master (with --out, --overwrite and --quiet):\n"
           "  --hdcd               Make HDCD in place of the 16-bit dither, and check it with the decoder\n"
           "  --lufs N             The album loudness in LUFS, -30 to -5 (default: -14)\n"
           "  --keep-level         Do not change the loudness (only the limiter)\n"
           "  --pause S            The silence between two tracks in seconds (default: 2)\n"
           "  --ddp DIR            Also write a DDP 2.00 fileset with the PQ sheet\n"
           "  --album T            The album title (default: the tag of the first file)\n"
           "  --artist A           The album artist (default: the tag of the first file)\n"
           "\n"
           "Options of cd-project (with --quiet):\n"
           "  --ddp DIR            Write a DDP 2.00 fileset with the PQ sheet\n"
           "  --wav DIR            Write one WAV file and a CUE sheet (name: --name, default \"disc\")\n"
           "  --save FILE          Save the project (.dubcd)\n"
           "  --time-format F      cd-time (default), smpte-24, smpte-25, smpte-2997-nd, smpte-2997-df,\n"
           "                       smpte-30, samples, seconds or time\n"
           "  --cd-minutes N       The target disc length, 1 to 99 (default: 74)\n"
           "  --pause S            The pause between audio files, in seconds (default: 2)\n"
           "  --master-lufs N      Run the mastering chain to this loudness before the export, -30 to -5\n"
           "  --hdcd               With --master-lufs: HDCD in place of the 16-bit dither\n"
           "  --no-clip-check      Export also when the clip check finds clips\n"
           "\n"
           "Options of burn (with --drive and --quiet):\n"
           "  --copies N           The number of discs to write, 1 to 99 (default: 1). Dub opens the tray\n"
           "                       and waits for Enter before each next disc\n"
           "  --write-speed X      The write speed, 1 to 99 times 1x (default: the fastest speed)\n"
           "  --test               Simulate the write: the laser stays at read power\n"
           "  --write-offset N     The write offset of the drive in samples, -5880 to 5880 (default: 0)\n"
           "  --no-cd-text         Do not write the text of the sheet as CD-TEXT\n"
           "  --no-cdg             Do not write the graphics of the .cdg file next to an audio file\n"
           "  --eject              Open the tray after the last disc\n"
           "  --verify             Read each disc again after the write and compare it with the image\n"
           "  --verify-offset N    The read offset of the drive for the verification (default: --offset, or\n"
           "                       for a copy with one drive the read offset of the drive, else 0)\n"
           "\n"
           "Options of burn for a data image (.iso or .udf, with --drive, --copies, --write-speed, --test,\n"
           "--eject, --verify and --quiet; a disc image takes --keep-open too):\n"
           "  --keep-open          Close the session but not the disc, so that a later session can follow\n"
           "  --write-mode M       auto (default), dao or incremental (DVD-R), tao (CD)\n"
           "  --layer-break N      DVD-R DL and DVD+R DL: the sectors on layer 0 (a multiple of 16), or half\n"
           "                       for half of the data on each layer (default: the value of the drive)\n"
           "\n"
           "Options of copy (with --drive, --offset, --min-reads, --max-reads, --no-c2, --quiet and the\n"
           "options of burn except --eject, and --no-cdg):\n"
           "  --target DEV         The drive that writes the copies (default: the drive that reads)\n"
           "  --temp DIR           The folder of the image (default: the temporary folder of the system)\n"
           "  --keep-image         Keep copy.bin, copy.cue and copy.cdg in the folder after the last copy\n"
           "\n"
           "Options of verify: --drive, --offset or --verify-offset, and --quiet\n"
           "\n"
           "Options of erase (with --drive):\n"
           "  --full               Erase the whole disc (as long as a write), not only the table of contents\n"
           "  --yes                Do not ask before the erasure\n"
           "\n"
           "Options of usb IMAGE:\n"
           "  --to DEV             A USB drive to write, for example /dev/sdb (more than one --to is possible)\n"
           "  --mode M             auto (default), as-is (the image from the first sector) or uefi (a FAT32\n"
           "                       partition with the files of the ISO, for UEFI)\n"
           "  --ntfs               uefi mode: also make an NTFS partition with all the files (always done\n"
           "                       when the ISO has a file of 4 GiB or more other than sources/install.wim)\n"
           "  --split-wim          uefi mode: split sources/install.wim into .swm parts even when it is\n"
           "                       smaller than 4 GiB (always done when it is 4 GiB or more)\n"
           "  --no-verify          Do not read each drive again after the write (or the image after a read)\n"
           "  --yes                Do not ask before the write\n"
           "  --from DEV           Read the whole drive into IMAGE instead of a write\n"
           "  --format F           The format of a read: raw, vhd-fixed, vhd-dynamic, vhdx, vmdk, vdi or\n"
           "                       qcow2 (default: from the extension of IMAGE; .vhd is vhd-dynamic)\n"
           "\n"
           "Options of files and extract (extract also takes --out and --quiet):\n"
           "  --session N          Open the file system of session N (default: the last data session)\n"
           "  --iso                Open ISO 9660 (Joliet or Rock Ridge) when the volume also has UDF\n"
           "  --hfs                Open HFS when the volume also has ISO 9660 or UDF (a hybrid Mac disc)\n"
           "  --file-system N      Open file system N of a disc that has more than one, for example ISO 9660 and\n"
           "                       Joliet. files names each file system with its number\n"
           "  --partition N        Open partition N of a hard disk image (default: the first partition with\n"
           "                       FAT, NTFS, exFAT or HFS)\n"
           "  --password PW        The password of an encrypted DMG image (also for convert and check-image).\n"
           "                       Without it, Dub asks for the password when the image needs one\n"
           "  --recursive, -r      files: also list the folders below\n"
           "  --list FILE          files: write the list of all files below PATH to FILE: text (.txt), HTML\n"
           "                       (.htm or .html) or XML (.xml). --overwrite replaces the file\n"
           "\n"
           "Options of convert (with --overwrite and --quiet):\n"
           "  --format F           bin-cue, ccd, mds, nrg, cdi, ibp, iso, toast, cdr, dmg, dmg-raw,\n"
           "                       dmg-bzip2, dmg-lzfse, dmg-lzma, cso, zso, dax, gz, bz2, zip, vhd, vhdx,\n"
           "                       vmdk, vdi or qcow2 (default: from the extension of OUTPUT). bin-cue, ccd,\n"
           "                       mds, nrg, cdi and ibp keep all tracks; the other formats keep the first\n"
           "                       data track only\n"
           "  --checksum LIST      Also write checksum files of the output files, for example crc32,sha256,blake3:\n"
           "                       crc16, crc32 (an SFV file), crc32c, crc64, adler32, xxh3, xxh128, md5,\n"
           "                       ed2k, sha1, sha224, sha256, sha384, sha512, sha512-256, sha3-256,\n"
           "                       sha3-512, blake2s, blake2b, blake3, or all. Each one is OUTPUT and its\n"
           "                       extension\n"
           "  --md5, --sha1, --sha256  The same as --checksum md5, sha1 or sha256\n"
           "  --checksums          Write all twenty checksum files\n"
           "  --new-password PW    Encrypt a DMG output with this password (AES-256; AES-128 with --aes 128)\n"
           "  --aes N              The AES key of an encrypted DMG output: 128 or 256 bits (default: 256)\n"
           "\n"
           "Options of read (with --drive, --format, --checksum, --min-reads, --max-reads, --no-sub, --speed,\n"
           "--offset, --no-log, --overwrite and --quiet):\n"
           "  --retries N          DVD, BD and data CD: the reads of a sector that fails, after the first\n"
           "                       (default: 3). An unreadable sector is zeros in the image and the log names it\n"
           "  --hw-retries N       The read retry count of the drive during the read, 0 to 255 (mode page 01h;\n"
           "                       default: the setting of the drive). The drive gets its old count back\n"
           "\n"
           "Options of check-image:\n"
           "  --dat PATH           A DAT file (Logiqx XML or clrmamepro), or a folder of DAT files. Give it\n"
           "                       more than once for more DATs\n"
           "  --checksum LIST      Also give these checksums of each track (the names of convert --checksum)\n"
           "\n"
           "Options of forensic (with --quiet):\n"
           "  --format F           e01 (default), ex01 or l01. Default: the extension of OUTPUT\n"
           "  --compression C      none, fast (default) or best\n"
           "  --segment MB         The largest segment file in MiB (default: 1500)\n"
           "  --case, --evidence, --examiner, --description, --notes TEXT  The case facts\n"
           "\n"
           "Options of checksum (with --quiet):\n"
           "  --checksum LIST      The checksums to write (the names of convert --checksum; default: sha256)\n"
           "  --check              Check the files of the checksum files (md5sum, sha256sum, b2sum, b3sum,\n"
           "                       xxhsum, BSD tags and SFV)\n"
           "  --output PATH        Write PATH.sha256 and so on. Default: FILE.sha256 for one file,\n"
           "                       FOLDER/FOLDER.sha256 for one folder, and checksums.sha256 in the common\n"
           "                       folder of more than one item\n"
           "\n"
           "Options of menus and file-types:\n"
           "  --program PATH       The window program that opens the files (default: deckcast-dub next to\n"
           "                       this program)\n"
           "\n"
           "Options of convert-audio (with --out, --overwrite and --quiet):\n"
           "  --format F           flac (default), alac, wav, aiff, mp3, aac, opus, vorbis, dsf or dsdiff\n"
           "  --rate N             The PCM rate in Hz, 8000 to 768000 (default: the rate of the input, and\n"
           "                       88200 for a DSD input)\n"
           "  --bits N             16, 24 or 32 (32-bit float, WAV only) for FLAC, ALAC, WAV and AIFF\n"
           "                       (default: 16 for 16-bit inputs, else 24)\n"
           "  --dither D           none, tpdf (default) or shaped, when the samples lose bits\n"
           "  --bitrate N          The bit rate of a lossy codec in kbit/s\n"
           "  --dsd-rate N         64 (default), 128, 256 or 512: the DSD rate of a DSF or DSDIFF output\n"
           "  --no-tags            Do not copy the tags and the pictures\n"
           "\n"
           "Options of drive (with --drive):\n"
           "  --yes                Do not ask before close-disc, format-bd and format-bd-no-spare. set-region\n"
           "                       always asks: type the region again\n"
           "\n"
           "Options of photocd (with --out, --tracks for the pictures, --overwrite and --quiet):\n"
           "  --format F           png (default) or tiff\n"
           "  --size S             base16 (192x128), base4 (384x256), base (768x512, default), 4base\n"
           "                       (1536x1024) or 16base (3072x2048). A picture without it gives its largest\n"
           "  --color C            kodak (default, Kodak's display colours) or srgb\n"
           "  --stored             Keep the stored orientation (default: turn each picture upright)\n"
           "\n"
           "Options of photocd-make (with --out, --overwrite and --quiet):\n"
           "  --size S             The largest size on the disc: base, 4base or 16base (default)\n"
           "  --color C            kodak (default) or srgb, as for photocd\n"
           "  --name FILE          The name of the BIN file (default: PHOTO_CD.BIN)\n"
           "  --serial S           The disc serial, 12 characters (default: DUB and the time)\n"
           "  --cdi-hold N         Seconds for each picture in the CD-i slideshow, 0 to 3600; 0 waits\n"
           "                       for a click (default: 8)\n"
           "  --no-cdi             Leave out the CD-i viewer, so that a CD-i player cannot show the disc\n"
           "\n"
           "Options of build (with --out, --overwrite and --quiet). One folder alone gives its contents to\n"
           "the root of the image; else each file and folder goes into the root with its name:\n"
           "  --preset mp3         A disc for MP3 players (CD players, car stereos): --fs iso+joliet,\n"
           "                       --iso-level 1, a play number in front of each file name (\"01 - \"), and\n"
           "                       warnings for folders deeper than 8 levels, too many folders or files and\n"
           "                       VBR files. The ID3 tags stay. Burn the image as it is: the disc is closed.\n"
           "                       Options after --preset change it\n"
           "  --label L            The volume label (default: the name of the one folder, else DATA)\n"
           "  --name FILE          The name of the image file (default: the label and .iso, or .udf for\n"
           "                       UDF alone)\n"
           "  --fs F               iso, iso+joliet, iso+joliet+udf, iso+udf (default) or udf\n"
           "  --udf R              The UDF revision: 1.02 (default), 1.50, 2.00, 2.01, 2.50 or 2.60\n"
           "  --iso-level N        The ISO 9660 level: 1 (8.3 names, default), 2 (31 characters) or 3\n"
           "                       (also files of 4 GiB and more)\n"
           "  --system T, --volume-set T, --publisher T, --preparer T, --application T\n"
           "                       The text fields of the volume header\n"
           "  --copyright-file F, --abstract-file F, --bibliographic-file F\n"
           "                       The files of the volume header, in the root folder of the image\n"
           "  --created D, --modified D, --expires D, --effective D\n"
           "                       The dates of the volume header: YYYY-MM-DD [HH:MM[:SS]], local time\n"
           "  --boot FILE          Make the disc bootable on a BIOS computer with this boot image\n"
           "  --boot-efi FILE      Make the disc bootable on a UEFI computer with this image (a FAT image)\n"
           "  --boot-emulation E   The emulation of the BIOS image: none (default), 1.2, 1.44, 2.88 or hd\n"
           "  --boot-segment HEX   The load segment of the BIOS image (default: 07C0)\n"
           "  --boot-sectors N     The 512-byte sectors that the BIOS loads, 1 to 65535 (default: 4)\n"
           "  --boot-id TEXT       The developer ID of the boot catalog, up to 24 characters\n"
           "  --boot-info-table    Write the boot information table into the BIOS image (ISOLINUX)\n"
           "  --hybrid             Also make the image bootable from a USB drive (needs --boot-efi or --hybrid-code)\n"
           "  --hybrid-code FILE   The BIOS boot code of a USB drive, such as isohdpfx.bin; needs --boot\n"
           "  --append             Add the image as a new session to the appendable disc in the drive. The\n"
           "                       new session keeps the files of the earlier sessions; a file with the same\n"
           "                       path replaces the old one. Needs --fs iso or iso+joliet. With --drive,\n"
           "                       --write-speed, --test, --verify, --keep-open and --write-mode\n"
           "\n"
           "Exit status: 0 when all tracks are secure and accurate (or the disc is not in AccurateRip),\n"
           "2 when the rip ended with problems or the library step failed, and 1 for an error.\n"
           "\n"
           "A disc with no audio track, or a CD-i disc, always gets a disc image.\n"
           "\n"
           "Without --library or --database, the program uses no database and writes the files only.\n"
           "--library uses the shared DeckCast database: DECKCAST_DATABASE, database.json or the\n"
           "default file.\n";
}

/// Reads the command, then each option and its value.
Result<Options> parse_options(const std::vector<std::string>& args) {
    Options o;
    o.settings.output_dir = ".";
    o.settings.program = std::string(program_name());
    usize i = 0;
    if (!args.empty() && !args[0].starts_with("-")) {
        const auto& c = args[0];
        if (c == "rip") {
            o.command = Command::rip;
        } else if (c == "info") {
            o.command = Command::info;
        } else if (c == "offset") {
            o.command = Command::offset;
        } else if (c == "drives") {
            o.command = Command::list_drives;
        } else if (c == "version") {
            o.command = Command::version;
        } else if (c == "licenses" || c == "licences") {
            o.command = Command::licenses;
        } else if (c == "help") {
            o.command = Command::help;
        } else if (c == "sacd") {
            o.command = Command::sacd;
            if (args.size() < 2 || args[1].starts_with("-")) {
                return fail(ErrorCode::invalid_argument, "sacd needs the image file");
            }
            o.sacd_image = args[1];
        } else if (c == "master") {
            o.command = Command::master;
        } else if (c == "cd-project") {
            o.command = Command::cd_project;
        } else if (c == "photocd") {
            o.command = Command::photocd;
            if (args.size() < 2 || args[1].starts_with("-")) {
                return fail(ErrorCode::invalid_argument, "photocd needs the disc image or the Image Pac file");
            }
            o.photo_cd_input = args[1];
        } else if (c == "copy") {
            o.command = Command::copy;
        } else if (c == "media") {
            o.command = Command::media;
        } else if (c == "erase") {
            o.command = Command::erase;
        } else if (c == "burn" || c == "verify") {
            o.command = c == "burn" ? Command::burn : Command::verify;
            if (args.size() < 2 || args[1].starts_with("-")) {
                return fail(ErrorCode::invalid_argument,
                            c + (c == "burn" ? " needs the CUE sheet or the image" : " needs the CUE sheet"));
            }
            o.burn_cue = args[1];
        } else if (c == "usb") {
            o.command = Command::usb;
            if (args.size() >= 2 && !args[1].starts_with("-")) {
                o.usb_image = args[1];
            }
        } else if (c == "scan") {
            o.command = Command::scan;
            if (args.size() < 2 || args[1].starts_with("-")) {
                return fail(ErrorCode::invalid_argument, "scan needs the folder");
            }
            o.scan_folder = args[1];
        } else if (c == "drive") {
            o.command = Command::drive;
            if (args.size() >= 2 && !args[1].starts_with("-")) {
                const auto tool = parse_drive_tool(args[1]);
                if (!tool) {
                    return fail(ErrorCode::invalid_argument, "Unknown drive tool: " + args[1]);
                }
                o.drive_tool.tool = *tool;
                if (drive_tool_has_value(*tool)) {
                    const auto n = args.size() >= 3 ? to_int(args[2], 0, 0x7FFFFFFF) : std::nullopt;
                    if (!n) {
                        return fail(ErrorCode::invalid_argument, "drive " + args[1] + " needs a number");
                    }
                    o.drive_tool.value = *n;
                }
                if (auto checked = check_drive_tool(o.drive_tool); !checked.ok()) {
                    return checked.error();
                }
            }
        } else if (c == "convert") {
            o.command = Command::convert;
            if (args.size() < 3 || args[1].starts_with("-") || args[2].starts_with("-")) {
                return fail(ErrorCode::invalid_argument, "convert needs the image and the output file");
            }
            o.convert.input = args[1];
            o.convert.output = args[2];
        } else if (c == "read") {
            o.command = Command::read;
            if (args.size() < 2 || args[1].starts_with("-")) {
                return fail(ErrorCode::invalid_argument, "read needs the output file");
            }
            o.convert.output = args[1];
        } else if (c == "check-image") {
            o.command = Command::check_image;
            if (args.size() < 2 || args[1].starts_with("-")) {
                return fail(ErrorCode::invalid_argument, "check-image needs the disc image");
            }
            o.check_image = args[1];
        } else if (c == "files" || c == "extract") {
            o.command = c == "files" ? Command::files : Command::extract;
            if (args.size() >= 2 && args[1] == "--disc") {
                o.browse_disc = true;
            } else if (args.size() < 2 || args[1].starts_with("-")) {
                return fail(ErrorCode::invalid_argument, c + " needs the disc image or --disc");
            } else {
                o.browse_image = args[1];
            }
        } else if (c == "forensic") {
            o.command = Command::forensic;
            if (args.size() < 3 || args[1].starts_with("-") || args[2].starts_with("-")) {
                return fail(ErrorCode::invalid_argument, "forensic needs the source and the output image");
            }
            o.forensic_source = args[1];
            o.forensic_output = args[2];
        } else if (c == "forensic-verify") {
            o.command = Command::forensic_verify;
            if (args.size() < 2 || args[1].starts_with("-")) {
                return fail(ErrorCode::invalid_argument, "forensic-verify needs the image (.E01, .Ex01 or .L01)");
            }
            o.forensic_output = args[1];
        } else if (c == "dvd") {
            o.command = Command::dvd;
            static constexpr std::array<std::string_view, 15> kActions{
                "new",    "info",  "check",  "add-title",    "add-slideshow", "add-chapter", "scenes", "encode",
                "author", "image", "script", "start-script", "add-button",    "menu",        "import"};
            if (args.size() < 2 || std::find(kActions.begin(), kActions.end(), args[1]) == kActions.end()) {
                return fail(
                    ErrorCode::invalid_argument,
                    "dvd takes new, info, check, add-title, add-slideshow, add-chapter, scenes, encode, author, "
                    "image, script, start-script, add-button, menu or import");
            }
            o.dvd_action = args[1];
            if (args.size() < 3 || args[2].starts_with("-")) {
                return fail(ErrorCode::invalid_argument, "dvd " + o.dvd_action + " needs the project file");
            }
            o.dvd_project = args[2];
        } else if (c == "vcd") {
            o.command = Command::vcd;
            static constexpr std::array<std::string_view, 12> kActions{
                "new",    "info",       "check", "add-title", "add-slideshow", "add-chapter",
                "scenes", "add-button", "menu",  "set",       "image",         "make"};
            if (args.size() < 2 || std::find(kActions.begin(), kActions.end(), args[1]) == kActions.end()) {
                return fail(ErrorCode::invalid_argument,
                            "vcd takes new, info, check, add-title, add-slideshow, add-chapter, scenes, add-button, "
                            "menu, set, image or make");
            }
            o.dvd_action = args[1];
            if (args.size() < 3 || args[2].starts_with("-")) {
                return fail(
                    ErrorCode::invalid_argument,
                    "vcd " + o.dvd_action + (args[1] == "make" ? " needs the BIN file" : " needs the project file"));
            }
            o.dvd_project = args[2];
        } else if (c == "dsd") {
            o.command = Command::dsd;
            o.dsd_args.assign(args.begin() + 1, args.end());
            return o;
        } else if (c == "capture") {
            o.command = Command::capture;
            o.capture_args.assign(args.begin() + 1, args.end());
            return o;
        } else if (c == "dvda") {
            o.command = Command::dvda;
            o.dvda_args.assign(args.begin() + 1, args.end());
            return o;
        } else if (c == "samples") {
            o.command = Command::samples;
        } else if (c == "floppy") {
            o.command = Command::floppy;
            static constexpr std::array<std::string_view, 19> kActions{
                "formats",   "new",  "list", "add",  "extract", "delete", "rename",   "mkdir", "label",  "boot-load",
                "boot-save", "save", "info", "read", "write",   "batch",  "adapters", "make",  "systems"};
            if (args.size() < 2 || std::find(kActions.begin(), kActions.end(), args[1]) == kActions.end()) {
                return fail(ErrorCode::invalid_argument,
                            "floppy takes formats, new, info, list, add, extract, delete, rename, mkdir, label, "
                            "boot-load, boot-save, save, read, write, batch, adapters, make or systems");
            }
            o.floppy_action = args[1];
            if (o.floppy_action != "formats" && o.floppy_action != "adapters" && o.floppy_action != "systems") {
                if (args.size() < 3 || args[2].starts_with("-")) {
                    return fail(ErrorCode::invalid_argument, "floppy " + o.floppy_action + " needs the image file");
                }
                o.floppy_image = args[2];
            }
        } else if (c == "partition") {
            o.command = Command::partition;
            static constexpr std::array<std::string_view, 18> kActions{
                "kinds",  "report", "mbr",  "show", "new",  "add",    "delete", "resize", "grow",
                "shrink", "move",   "copy", "name", "boot", "format", "erase",  "check",  "repair"};
            if (args.size() < 2 || std::find(kActions.begin(), kActions.end(), args[1]) == kActions.end()) {
                return fail(
                    ErrorCode::invalid_argument,
                    "partition takes kinds, report, mbr, show, new, add, delete, resize, grow, shrink, move, copy, "
                    "name, boot, format, erase, check or repair");
            }
            o.partition_action = args[1];
            if (o.partition_action != "kinds") {
                if (args.size() < 3 || args[2].starts_with("-")) {
                    return fail(ErrorCode::invalid_argument,
                                "partition " + o.partition_action + " needs the drive or the disk image file");
                }
                o.partition_target = args[2];
            }
        } else if (c == "wipe") {
            o.command = Command::wipe;
            if (args.size() < 2 || args[1].starts_with("-")) {
                return fail(ErrorCode::invalid_argument, "wipe needs the drive or the disk image file");
            }
            o.wipe_target = args[1];
        } else if (c == "volume") {
            o.command = Command::volume;
            if (args.size() < 2 ||
                (args[1] != "add" && args[1] != "mkdir" && args[1] != "rename" && args[1] != "delete")) {
                return fail(ErrorCode::invalid_argument, "volume takes add, mkdir, rename or delete");
            }
            o.volume_action = args[1];
            if (args.size() < 3 || args[2].starts_with("-")) {
                return fail(ErrorCode::invalid_argument,
                            "volume " + o.volume_action + " needs the drive or the disk image file");
            }
            o.volume_target = args[2];
        } else if (c == "checksum") {
            o.command = Command::checksum;
        } else if (c == "menus" || c == "file-types") {
            o.command = c == "menus" ? Command::menus : Command::file_types;
            if (args.size() >= 2 && !args[1].starts_with("-")) {
                if (args[1] != "status" && args[1] != "install" && args[1] != "remove") {
                    return fail(ErrorCode::invalid_argument, c + " takes status, install or remove");
                }
                o.system_action = args[1];
            }
        } else if (c == "forensic-mode") {
            o.command = Command::forensic_mode;
            if (args.size() >= 2 && !args[1].starts_with("-")) {
                if (args[1] != "status" && args[1] != "on" && args[1] != "off") {
                    return fail(ErrorCode::invalid_argument, "forensic-mode takes status, on or off");
                }
                o.forensic_action = args[1];
            }
        } else if (c == "convert-audio") {
            o.command = Command::convert_audio;
        } else if (c == "build") {
            o.command = Command::build;
        } else if (c == "photocd-make") {
            o.command = Command::photocd_make;
            o.photo_cd.level = fs::PcdLevel::sixteen_base;
        } else {
            return fail(ErrorCode::invalid_argument, "Unknown command: " + c);
        }
        i = o.command == Command::sacd || o.command == Command::photocd || o.command == Command::burn ||
                    o.command == Command::verify || o.command == Command::scan || o.command == Command::read
                ? 2
                : 1;
        if (o.command == Command::usb && !o.usb_image.empty()) {
            i = 2;
        }
        if (o.command == Command::convert) {
            i = 3;
        }
        if (o.command == Command::check_image || o.command == Command::forensic_verify) {
            i = 2;
        }
        if (o.command == Command::forensic) {
            i = 3;
        }
        if (o.command == Command::files || o.command == Command::extract) {
            for (i = 2; i < args.size() && !args[i].starts_with("-"); ++i) {
                o.browse_paths.push_back(args[i]);
            }
            if (o.command == Command::files && o.browse_paths.size() > 1) {
                return fail(ErrorCode::invalid_argument, "files takes one path in the image");
            }
        }
        if ((o.command == Command::menus || o.command == Command::file_types || o.command == Command::forensic_mode) &&
            args.size() >= 2 && !args[1].starts_with("-")) {
            i = 2;
        }
        if (o.command == Command::dvd || o.command == Command::vcd) {
            const bool vcd = o.command == Command::vcd;
            for (i = 3; i < args.size() && (!args[i].starts_with("-") || args[i] == "-"); ++i) {
                o.dvd_args.push_back(args[i]);
            }
            const auto& act = o.dvd_action;
            const usize n = o.dvd_args.size();
            const bool good = act == "add-title" || act == "scenes" || act == "encode" || act == "author" ||
                                      act == "menu" || act == "import"
                                  ? n == 1
                              : act == "image" && vcd                                           ? n == 1
                              : act == "add-chapter" || act == "image" || act == "start-script" ? n == 2
                              : act == "script"                                                 ? n == 1 || n == 2
                              : act == "add-button"                                             ? n >= 2
                              : act == "add-slideshow" || act == "make"                         ? n >= 1
                                                                                                : n == 0;
            if (!good) {
                return fail(ErrorCode::invalid_argument,
                            std::string("Wrong count of arguments for ") + (vcd ? "vcd " : "dvd ") + act);
            }
        }
        if (o.command == Command::samples) {
            for (; i < args.size() && !args[i].starts_with("-"); ++i) {
                o.sample_files.emplace_back(args[i]);
            }
            if (o.sample_files.empty()) {
                return fail(ErrorCode::invalid_argument, "samples needs one or more E-mu files (.E4B, .exb or .ebl)");
            }
        }
        if (o.command == Command::floppy) {
            const bool no_image =
                o.floppy_action == "formats" || o.floppy_action == "adapters" || o.floppy_action == "systems";
            for (i = no_image ? 2 : 3; i < args.size() && !args[i].starts_with("-"); ++i) {
                o.floppy_args.push_back(args[i]);
            }
            const auto& act = o.floppy_action;
            const usize n = o.floppy_args.size();
            const bool good =
                no_image || act == "new" || act == "info" || act == "read" || act == "write" || act == "batch" ? n == 0
                : act == "list"                                                                                ? n <= 1
                : act == "rename"                                                                              ? n == 2
                : act == "label"                                                                               ? n <= 1
                : act == "boot-load" || act == "boot-save" || act == "save"                                    ? n == 1
                : act == "extract" || act == "make"                                                            ? true
                                                                                                               : n >= 1;
            if (!good) {
                return fail(ErrorCode::invalid_argument, "Wrong count of arguments for floppy " + act);
            }
        }
        if (o.command == Command::partition) {
            const auto& act = o.partition_action;
            for (i = act == "kinds" ? 2 : 3; i < args.size() && !args[i].starts_with("-"); ++i) {
                o.partition_args.push_back(args[i]);
            }
            const usize n = o.partition_args.size();
            const bool good =
                act == "kinds" || act == "report" || act == "mbr" || act == "show"                    ? n == 0
                : act == "add" || act == "copy" || act == "erase" || act == "grow" || act == "shrink" ? n == 1 || n == 2
                : act == "resize" || act == "format" || act == "move" || act == "name" || act == "boot" ? n == 2
                                                                                                        : n == 1;
            if (!good) {
                return fail(ErrorCode::invalid_argument, "Wrong count of arguments for partition " + act);
            }
        }
        if (o.command == Command::wipe) {
            for (i = 2; i < args.size() && !args[i].starts_with("-"); ++i) {
                o.wipe_paths.push_back(args[i]);
            }
        }
        if (o.command == Command::volume) {
            for (i = 3; i < args.size() && !args[i].starts_with("-"); ++i) {
                o.volume_args.push_back(args[i]);
            }
            const usize n = o.volume_args.size();
            if (o.volume_action == "rename" ? n != 2 : n == 0) {
                return fail(ErrorCode::invalid_argument, "Wrong count of arguments for volume " + o.volume_action);
            }
        }
        if (o.command == Command::drive && args.size() >= 2 && !args[1].starts_with("-")) {
            i = drive_tool_has_value(o.drive_tool.tool) ? 3 : 2;
        }
        if (o.command == Command::build) {
            for (; i < args.size() && !args[i].starts_with("-"); ++i) {
                o.data_build.sources.emplace_back(args[i]);
            }
            if (o.data_build.sources.empty()) {
                return fail(ErrorCode::invalid_argument, "build needs files or folders");
            }
        }
        if (o.command == Command::photocd_make) {
            for (; i < args.size() && !args[i].starts_with("-"); ++i) {
                o.photo_cd_sources.emplace_back(args[i]);
            }
            if (o.photo_cd_sources.empty()) {
                return fail(ErrorCode::invalid_argument, "photocd-make needs the pictures or a folder of pictures");
            }
        }
        if (o.command == Command::checksum) {
            for (; i < args.size() && !args[i].starts_with("-"); ++i) {
                o.checksum_items.emplace_back(args[i]);
            }
        }
        if (o.command == Command::convert_audio) {
            for (; i < args.size() && !args[i].starts_with("-"); ++i) {
                o.audio_convert.inputs.emplace_back(args[i]);
            }
            if (o.audio_convert.inputs.empty()) {
                return fail(ErrorCode::invalid_argument, "convert-audio needs one or more audio files");
            }
        }
        if (o.command == Command::cd_project) {
            for (; i < args.size() && !args[i].starts_with("-"); ++i) {
                o.cd_project.inputs.emplace_back(args[i]);
            }
            if (o.cd_project.inputs.empty()) {
                return fail(ErrorCode::invalid_argument, "cd-project needs a project file, a CUE sheet or audio files");
            }
        }
        if (o.command == Command::master) {
            for (; i < args.size() && !args[i].starts_with("-"); ++i) {
                o.master.inputs.emplace_back(args[i]);
            }
            if (o.master.inputs.empty()) {
                return fail(ErrorCode::invalid_argument, "master needs one or more audio files");
            }
        }
    } else if (!args.empty()) {
        o.command = Command::rip;
    }

    auto value = [&](const std::string& name) -> Result<std::string> {
        if (i + 1 >= args.size()) {
            return fail(ErrorCode::invalid_argument, name + " needs a value");
        }
        return args[++i];
    };
    auto number = [&](const std::string& name, int low, int high) -> Result<int> {
        auto text = value(name);
        if (!text.ok()) {
            return text.error();
        }
        const auto n = to_int(text.value(), low, high);
        if (!n) {
            return fail(ErrorCode::invalid_argument,
                        name + " needs a number from " + std::to_string(low) + " to " + std::to_string(high));
        }
        return *n;
    };

    for (; i < args.size(); ++i) {
        const std::string& a = args[i];
        bool known = true;
        if (a == "--help" || a == "-h") {
            o.command = Command::help;
        } else if (a == "--version") {
            o.command = Command::version;
        } else if (a == "--licenses" || a == "--licences") {
            o.command = Command::licenses;
        } else if (a == "--drive") {
            auto v = value(a);
            if (!v.ok()) {
                return v.error();
            }
            o.drive = v.value();
        } else if (a == "--from" && o.command == Command::usb) {
            auto v = value(a);
            if (!v.ok()) {
                return v.error();
            }
            o.usb_from = v.value();
        } else if (a == "--format" && o.command == Command::usb) {
            auto v = value(a);
            if (!v.ok()) {
                return v.error();
            }
            auto format = parse_drive_image_format(v.value());
            if (!format.ok()) {
                return format.error();
            }
            o.usb_format = format.value();
        } else if (o.command == Command::vcd && (a == "--svcd" || a == "--no-menu")) {
            (a == "--svcd" ? o.vcd_super : o.vcd_menu) = a == "--svcd";
        } else if (o.command == Command::vcd && (a == "--album" || a == "--files" || a == "--cdi-player")) {
            auto v = value(a);
            if (!v.ok()) {
                return v.error();
            }
            if (a == "--album") {
                o.vcd_album = v.value();
            } else if (a == "--files") {
                o.vcd_files = v.value();
            } else if (v.value() == "on" || v.value() == "off") {
                o.vcd_cdi_player = v.value() == "on";
            } else {
                return fail(ErrorCode::invalid_argument, "--cdi-player takes on or off, not " + v.value());
            }
        } else if ((o.command == Command::dvd &&
                    (a == "--name" || a == "--standard" || a == "--aspect" || a == "--disc")) ||
                   (o.command == Command::vcd && (a == "--name" || a == "--standard"))) {
            auto v = value(a);
            if (!v.ok()) {
                return v.error();
            }
            const std::string& t = v.value();
            if ((a == "--standard" && t != "ntsc" && t != "pal") || (a == "--aspect" && t != "4:3" && t != "16:9") ||
                (a == "--disc" && t != "dvd5" && t != "dvd9")) {
                return fail(ErrorCode::invalid_argument, "Unknown value for " + a + ": " + t);
            }
            (a == "--name"       ? o.dvd_name
             : a == "--standard" ? o.dvd_standard
             : a == "--aspect"   ? o.dvd_aspect
                                 : o.dvd_disc) = t;
        } else if ((o.command == Command::dvd || o.command == Command::vcd) && o.dvd_action == "menu" &&
                   (a == "--background" || a == "--music" || a == "--length")) {
            auto v = value(a);
            if (!v.ok()) {
                return v.error();
            }
            (a == "--background" ? o.dvd_background : a == "--music" ? o.dvd_music : o.dvd_length) = v.value();
        } else if ((o.command == Command::dvd || o.command == Command::vcd) && a == "--keep-streams") {
            o.dvd_keep_streams = true;
        } else if ((o.command == Command::dvd && (a == "--video-kbps" || a == "--audio-kbps")) ||
                   (o.command == Command::vcd && a == "--video-kbps")) {
            auto v = value(a);
            if (!v.ok()) {
                return v.error();
            }
            u32 n = 0;
            const std::string& t = v.value();
            const auto [end, ec] = std::from_chars(t.data(), t.data() + t.size(), n);
            const bool video = a == "--video-kbps";
            const auto [least, most] = o.command == Command::vcd ? std::pair<u32, u32>{500, 2600}
                                       : video                   ? std::pair<u32, u32>{1000, 9000}
                                                                 : std::pair<u32, u32>{96, 448};
            if (ec != std::errc{} || end != t.data() + t.size() || n < least || n > most) {
                return fail(ErrorCode::invalid_argument, a + " takes " + std::to_string(least) + " to " +
                                                             std::to_string(most) + " kbit/s, not " + t);
            }
            (video ? o.dvd_video_kbps : o.dvd_audio_kbps) = n;
        } else if (o.command == Command::floppy && a == "--system") {
            auto v = value(a);
            if (!v.ok()) {
                return v.error();
            }
            o.floppy_system = v.value();
        } else if (o.command == Command::floppy && (a == "--format" || a == "--label" || a == "--to")) {
            auto v = value(a);
            if (!v.ok()) {
                return v.error();
            }
            (a == "--format" ? o.floppy_format : a == "--label" ? o.floppy_label : o.floppy_to) = v.value();
            o.floppy_format_given = o.floppy_format_given || a == "--format";
        } else if (o.command == Command::partition && (a == "--label" || a == "--create")) {
            auto v = value(a);
            if (!v.ok()) {
                return v.error();
            }
            (a == "--label" ? o.partition_label : o.partition_create) = v.value();
        } else if (o.command == Command::partition && a == "--json") {
            o.partition_json = true;
        } else if (o.command == Command::partition && a == "--deep") {
            o.partition_deep = true;
        } else if (o.command == Command::partition && a == "--logical") {
            o.partition_logical = true;
        } else if (a == "--replace" && o.command == Command::floppy) {
            o.floppy_replace = true;
        } else if (o.command == Command::volume && a == "--to") {
            auto v = value(a);
            if (!v.ok()) {
                return v.error();
            }
            o.volume_to = v.value();
        } else if (a == "--replace" && o.command == Command::volume) {
            o.volume_replace = true;
        } else if (a == "--chkdsk" && o.command == Command::volume) {
            o.volume_chkdsk = true;
        } else if (o.command == Command::floppy && a == "--device") {
            auto v = value(a);
            if (!v.ok()) {
                return v.error();
            }
            o.floppy_device = v.value();
        } else if (o.command == Command::floppy && a == "--stop-on-error") {
            o.floppy_stop_on_error = true;
        } else if (o.command == Command::floppy && a == "--port") {
            auto v = value(a);
            if (!v.ok()) {
                return v.error();
            }
            o.floppy_port = v.value();
        } else if (o.command == Command::floppy && a == "--bus") {
            auto v = value(a);
            if (!v.ok()) {
                return v.error();
            }
            if (v.value() != "ibm" && v.value() != "shugart") {
                return fail(ErrorCode::invalid_argument, "--bus takes ibm or shugart");
            }
            o.floppy_shugart = v.value() == "shugart";
        } else if (o.command == Command::floppy && (a == "--unit" || a == "--retries" || a == "--revs")) {
            auto v = value(a);
            if (!v.ok()) {
                return v.error();
            }
            const std::string& t = v.value();
            if (t.empty() || t.size() > 2 ||
                !std::all_of(t.begin(), t.end(),  /// Tells if a character is a digit.
                             [](char c) { return c >= '0' && c <= '9'; })) {
                return fail(ErrorCode::invalid_argument, a + " takes a number from 0 to 99");
            }
            const auto n = static_cast<u32>(std::stoul(t));
            if (a == "--unit") {
                if (n > 3) {
                    return fail(ErrorCode::invalid_argument, "--unit takes 0 to 3");
                }
                o.floppy_unit = n;
            } else if (a == "--retries") {
                o.floppy_retries = static_cast<s32>(n);
            } else {
                o.floppy_revs = std::max<u32>(n, 1);
            }
        } else if (o.command == Command::floppy && (a == "--first" || a == "--count")) {
            auto v = value(a);
            if (!v.ok()) {
                return v.error();
            }
            const std::string& t = v.value();
            if (t.empty() || t.size() > 5 ||
                !std::all_of(t.begin(), t.end(),  /// Tells if a character is a digit.
                             [](char c) { return c >= '0' && c <= '9'; })) {
                return fail(ErrorCode::invalid_argument, a + " takes a number from 0 to 99999");
            }
            (a == "--first" ? o.floppy_first : o.floppy_count) = static_cast<u32>(std::stoul(t));
        } else if (o.command == Command::floppy && a == "--double-step") {
            o.floppy_double_step = true;
        } else if (o.command == Command::floppy && a == "--no-verify") {
            o.floppy_verify = false;
        } else if (a == "--out") {
            auto v = value(a);
            if (!v.ok()) {
                return v.error();
            }
            o.settings.output_dir = v.value();
            o.out_given = true;
        } else if (a == "--format" && (o.command == Command::convert || o.command == Command::read)) {
            auto v = value(a);
            if (!v.ok()) {
                return v.error();
            }
            auto format = parse_image_output(v.value());
            if (!format.ok()) {
                return format.error();
            }
            o.convert.format = format.value();
            o.convert_format_given = true;
        } else if ((a == "--md5" || a == "--sha1" || a == "--sha256" || a == "--checksums") &&
                   (o.command == Command::convert || o.command == Command::read)) {
            if (a == "--checksums") {
                o.convert.checksums = ChecksumKinds::all();
            } else {
                o.convert.checksums.set(parse_checksum(a.substr(2)).value());
            }
        } else if (a == "--retries" && o.command == Command::read) {
            auto n = number(a, 0, 99);
            if (!n.ok()) {
                return n.error();
            }
            o.read_retries = n.value();
        } else if (a == "--hw-retries" && o.command == Command::read) {
            auto n = number(a, 0, 255);
            if (!n.ok()) {
                return n.error();
            }
            o.hardware_retries = n.value();
        } else if (a == "--checksum" && (o.command == Command::convert || o.command == Command::read ||
                                         o.command == Command::check_image || o.command == Command::checksum)) {
            auto v = value(a);
            if (!v.ok()) {
                return v.error();
            }
            auto kinds = parse_checksum_list(v.value());
            if (!kinds.ok()) {
                return kinds.error();
            }
            auto& target = o.command == Command::convert       ? o.convert.checksums
                           : o.command == Command::check_image ? o.check_kinds
                                                               : o.checksum_kinds;
            target.mask |= kinds.value().mask;
        } else if (a == "--program" && (o.command == Command::menus || o.command == Command::file_types)) {
            auto v = value(a);
            if (!v.ok()) {
                return v.error();
            }
            o.window_program = v.value();
        } else if (a == "--check" && o.command == Command::checksum) {
            o.checksum_check = true;
        } else if (a == "--output" && o.command == Command::checksum) {
            auto v = value(a);
            if (!v.ok()) {
                return v.error();
            }
            o.checksum_output = v.value();
        } else if (a == "--dat" && o.command == Command::check_image) {
            auto v = value(a);
            if (!v.ok()) {
                return v.error();
            }
            o.dats.emplace_back(v.value());
        } else if (a == "--format" && o.command == Command::convert_audio) {
            auto v = value(a);
            if (!v.ok()) {
                return v.error();
            }
            auto format = parse_audio_output(v.value());
            if (!format.ok()) {
                return format.error();
            }
            o.audio_convert.format = format.value();
        } else if (a == "--rate" && o.command == Command::convert_audio) {
            auto n = number(a, 8000, 768000);
            if (!n.ok()) {
                return n.error();
            }
            o.audio_convert.sample_rate = static_cast<u32>(n.value());
        } else if (a == "--bits" && o.command == Command::convert_audio) {
            auto n = number(a, 16, 32);
            if (!n.ok() || (n.value() != 16 && n.value() != 24 && n.value() != 32)) {
                return fail(ErrorCode::invalid_argument, "--bits needs 16, 24 or 32");
            }
            o.audio_convert.bits = n.value();
        } else if (a == "--dither" && o.command == Command::convert_audio) {
            auto v = value(a);
            if (!v.ok()) {
                return v.error();
            }
            auto dither = parse_audio_dither(v.value());
            if (!dither.ok()) {
                return dither.error();
            }
            o.audio_convert.dither = dither.value();
        } else if (a == "--bitrate" && o.command == Command::convert_audio) {
            auto n = number(a, 8, 640);
            if (!n.ok()) {
                return n.error();
            }
            o.audio_convert.bit_rate_kbps = n.value();
        } else if (a == "--dsd-rate" && o.command == Command::convert_audio) {
            auto n = number(a, 64, 512);
            if (!n.ok() || (n.value() != 64 && n.value() != 128 && n.value() != 256 && n.value() != 512)) {
                return fail(ErrorCode::invalid_argument, "--dsd-rate needs 64, 128, 256 or 512");
            }
            o.audio_convert.dsd_rate = static_cast<u32>(n.value()) * 44'100;
        } else if (a == "--no-tags" && o.command == Command::convert_audio) {
            o.audio_convert.keep_tags = false;
        } else if (a == "--format" && o.command == Command::sacd) {
            auto v = value(a);
            if (!v.ok()) {
                return v.error();
            }
            if (v.value() == "dsf") {
                o.sacd.output = SacdOutput::dsf;
            } else if (v.value() == "dsdiff" || v.value() == "dff") {
                o.sacd.output = SacdOutput::dsdiff;
            } else if (v.value() == "flac") {
                o.sacd.output = SacdOutput::flac;
            } else {
                return fail(ErrorCode::invalid_argument, "Unknown SACD format: " + v.value());
            }
        } else if (a == "--format" && o.command == Command::photocd) {
            auto v = value(a);
            if (!v.ok()) {
                return v.error();
            }
            if (v.value() == "png") {
                o.photo_cd.format = PictureFormat::png;
            } else if (v.value() == "tiff" || v.value() == "tif") {
                o.photo_cd.format = PictureFormat::tiff;
            } else {
                return fail(ErrorCode::invalid_argument, "Unknown picture format: " + v.value());
            }
        } else if (a == "--size" && (o.command == Command::photocd || o.command == Command::photocd_make)) {
            auto v = value(a);
            if (!v.ok()) {
                return v.error();
            }
            const std::string& t = v.value();
            if (t == "base16") {
                o.photo_cd.level = fs::PcdLevel::base16;
            } else if (t == "base4") {
                o.photo_cd.level = fs::PcdLevel::base4;
            } else if (t == "base") {
                o.photo_cd.level = fs::PcdLevel::base;
            } else if (t == "4base") {
                o.photo_cd.level = fs::PcdLevel::four_base;
            } else if (t == "16base") {
                o.photo_cd.level = fs::PcdLevel::sixteen_base;
            } else {
                return fail(ErrorCode::invalid_argument, "Unknown Photo CD size: " + t);
            }
        } else if (a == "--color" && (o.command == Command::photocd || o.command == Command::photocd_make)) {
            auto v = value(a);
            if (!v.ok()) {
                return v.error();
            }
            if (v.value() == "kodak") {
                o.photo_cd.color = fs::PcdColor::kodak;
            } else if (v.value() == "srgb") {
                o.photo_cd.color = fs::PcdColor::srgb;
            } else {
                return fail(ErrorCode::invalid_argument, "Unknown Photo CD colour: " + v.value());
            }
        } else if (a == "--name" && (o.command == Command::photocd_make || o.command == Command::build)) {
            auto v = value(a);
            if (!v.ok()) {
                return v.error();
            }
            if (v.value().empty() || v.value().find_first_of("/\\") != std::string::npos) {
                return fail(ErrorCode::invalid_argument, "--name needs a file name without a folder");
            }
            (o.command == Command::build ? o.data_build_name : o.photo_cd_name) = v.value();
        } else if (a == "--format" && o.command == Command::forensic) {
            auto v = value(a);
            if (!v.ok()) {
                return v.error();
            }
            const auto format = forensic_format_from_name(v.value());
            if (!format) {
                return fail(ErrorCode::invalid_argument, "--format must be e01, ex01 or l01");
            }
            o.forensic.format = *format;
            o.forensic_format_given = true;
        } else if (a == "--compression" && o.command == Command::forensic) {
            auto v = value(a);
            if (!v.ok()) {
                return v.error();
            }
            if (v.value() == "none") {
                o.forensic.compression = fs::EwfCompression::none;
            } else if (v.value() == "fast") {
                o.forensic.compression = fs::EwfCompression::fast;
            } else if (v.value() == "best") {
                o.forensic.compression = fs::EwfCompression::best;
            } else {
                return fail(ErrorCode::invalid_argument, "--compression must be none, fast or best");
            }
        } else if (a == "--segment" && o.command == Command::forensic) {
            auto n = number(a, 1, 1 << 20);
            if (!n.ok()) {
                return n.error();
            }
            o.forensic.segment_bytes = static_cast<u64>(n.value()) << 20U;
        } else if ((a == "--case" || a == "--evidence" || a == "--examiner" || a == "--description" ||
                    a == "--notes") &&
                   o.command == Command::forensic) {
            auto v = value(a);
            if (!v.ok()) {
                return v.error();
            }
            auto& info = o.forensic.info;
            auto& field = a == "--case"          ? info.case_number
                          : a == "--evidence"    ? info.evidence_number
                          : a == "--examiner"    ? info.examiner
                          : a == "--description" ? info.description
                                                 : info.notes;
            field = v.value();
        } else if (a == "--label" && o.command == Command::build) {
            auto v = value(a);
            if (!v.ok()) {
                return v.error();
            }
            o.data_build.label = v.value();
        } else if (o.command == Command::build && header_text_field(o.data_build.header, a) != nullptr) {
            auto v = value(a);
            if (!v.ok()) {
                return v.error();
            }
            *header_text_field(o.data_build.header, a) = v.value();
        } else if (o.command == Command::build && header_date_field(o.data_build.header, a) != nullptr) {
            auto v = value(a);
            if (!v.ok()) {
                return v.error();
            }
            auto date = parse_header_date(v.value());
            if (!date.ok()) {
                return fail(ErrorCode::invalid_argument, a + ": " + date.error().message);
            }
            *header_date_field(o.data_build.header, a) = date.value();
        } else if (a == "--preset" && o.command == Command::build) {
            auto v = value(a);
            if (!v.ok()) {
                return v.error();
            }
            if (v.value() != "mp3") {
                return fail(ErrorCode::invalid_argument, "--preset needs mp3");
            }
            apply_mp3_disc_preset(o.data_build);
        } else if (a == "--fs" && o.command == Command::build) {
            auto v = value(a);
            if (!v.ok()) {
                return v.error();
            }
            auto systems = parse_file_systems(v.value());
            if (!systems.ok()) {
                return fail(ErrorCode::invalid_argument, "--fs: " + systems.error().message);
            }
            o.data_build.systems = systems.value();
        } else if (a == "--udf" && o.command == Command::build) {
            auto v = value(a);
            if (!v.ok()) {
                return v.error();
            }
            auto revision = parse_udf_revision(v.value());
            if (!revision.ok()) {
                return fail(ErrorCode::invalid_argument, "--udf: " + revision.error().message);
            }
            o.data_build.udf = revision.value();
        } else if ((a == "--boot" || a == "--boot-efi") && o.command == Command::build) {
            auto v = value(a);
            if (!v.ok()) {
                return v.error();
            }
            (a == "--boot" ? o.boot_bios.file : o.boot_efi) = v.value();
        } else if (a == "--boot-emulation" && o.command == Command::build) {
            auto v = value(a);
            if (!v.ok()) {
                return v.error();
            }
            auto e = parse_boot_emulation(v.value());
            if (!e.ok()) {
                return fail(ErrorCode::invalid_argument, "--boot-emulation: " + e.error().message);
            }
            o.boot_bios.emulation = e.value();
        } else if (a == "--boot-segment" && o.command == Command::build) {
            auto v = value(a);
            if (!v.ok()) {
                return v.error();
            }
            u32 segment = 0;
            const auto& t = v.value();
            const auto r = std::from_chars(t.data(), t.data() + t.size(), segment, 16);
            if (t.empty() || r.ec != std::errc() || r.ptr != t.data() + t.size() || segment > 0xFFFF) {
                return fail(ErrorCode::invalid_argument, "--boot-segment needs a hex number up to FFFF");
            }
            o.boot_bios.load_segment = static_cast<u16>(segment);
        } else if (a == "--boot-sectors" && o.command == Command::build) {
            auto v = value(a);
            if (!v.ok()) {
                return v.error();
            }
            const auto n = to_int(v.value(), 1, 65535);
            if (!n) {
                return fail(ErrorCode::invalid_argument, "--boot-sectors needs 1 to 65535");
            }
            o.boot_bios.sectors = static_cast<u16>(*n);
        } else if (a == "--boot-id" && o.command == Command::build) {
            auto v = value(a);
            if (!v.ok()) {
                return v.error();
            }
            if (v.value().size() > 24) {
                return fail(ErrorCode::invalid_argument, "--boot-id needs at most 24 characters");
            }
            o.boot_bios.id = v.value();
        } else if (a == "--boot-info-table" && o.command == Command::build) {
            o.boot_bios.info_table = true;
        } else if (a == "--hybrid" && o.command == Command::build) {
            o.data_build.hybrid = true;
        } else if (a == "--hybrid-code" && o.command == Command::build) {
            auto v = value(a);
            if (!v.ok()) {
                return v.error();
            }
            o.data_build.hybrid_code = v.value();
        } else if (a == "--append" && o.command == Command::build) {
            o.data_append = true;
        } else if (a == "--iso-level" && o.command == Command::build) {
            auto v = value(a);
            if (!v.ok()) {
                return v.error();
            }
            const auto n = to_int(v.value(), 1, 3);
            if (!n) {
                return fail(ErrorCode::invalid_argument, "--iso-level needs 1, 2 or 3");
            }
            o.data_build.iso_level = *n;
        } else if (a == "--serial" && o.command == Command::photocd_make) {
            auto v = value(a);
            if (!v.ok()) {
                return v.error();
            }
            if (v.value().empty() || v.value().size() > 12) {
                return fail(ErrorCode::invalid_argument, "--serial needs 1 to 12 characters");
            }
            o.photo_cd_make.serial = v.value();
        } else if (a == "--cdi-hold" && o.command == Command::photocd_make) {
            auto v = value(a);
            if (!v.ok()) {
                return v.error();
            }
            const auto n = to_int(v.value(), 0, 3600);
            if (!n) {
                return fail(ErrorCode::invalid_argument, "--cdi-hold needs 0 to 3600 seconds");
            }
            o.photo_cd_make.cdi_hold_seconds = static_cast<u16>(*n);
        } else if (a == "--no-cdi" && o.command == Command::photocd_make) {
            o.photo_cd_make.cdi_viewer = false;
        } else if (a == "--stored" && o.command == Command::photocd) {
            o.photo_cd.upright = false;
        } else if ((a == "--ddp" || a == "--wav" || a == "--save" || a == "--name" || a == "--time-format") &&
                   o.command == Command::cd_project) {
            auto v = value(a);
            if (!v.ok()) {
                return v.error();
            }
            if (a == "--ddp") {
                o.cd_project.ddp_dir = std::filesystem::path(v.value());
            } else if (a == "--wav") {
                o.cd_project.wav_dir = std::filesystem::path(v.value());
            } else if (a == "--save") {
                o.cd_project.save = std::filesystem::path(v.value());
            } else if (a == "--name") {
                o.cd_project.wav_name = v.value();
            } else {
                const auto f = mastering::time_format_from_id(v.value());
                if (!f) {
                    return fail(ErrorCode::invalid_argument, "--time-format: unknown format " + v.value());
                }
                o.cd_project.time_format = *f;
            }
        } else if ((a == "--cd-minutes" || a == "--pause" || a == "--master-lufs") &&
                   o.command == Command::cd_project) {
            auto n = a == "--cd-minutes" ? number(a, 1, 99) : a == "--pause" ? number(a, 0, 60) : number(a, -30, -5);
            if (!n.ok()) {
                return n.error();
            }
            if (a == "--cd-minutes") {
                o.cd_project.cd_minutes = n.value();
            } else if (a == "--pause") {
                o.cd_project.pause_s = static_cast<f64>(n.value());
            } else {
                o.cd_project.master_lufs = static_cast<f64>(n.value());
            }
        } else if (a == "--hdcd" && o.command == Command::cd_project) {
            o.cd_project.hdcd = true;
        } else if (a == "--no-clip-check" && o.command == Command::cd_project) {
            o.cd_project.check_clips = false;
        } else if (a == "--hdcd" && o.command == Command::master) {
            o.master.encoding = mastering::CdEncoding::hdcd;
        } else if (a == "--lufs" && o.command == Command::master) {
            auto n = number(a, -30, -5);
            if (!n.ok()) {
                return n.error();
            }
            o.master.target_lufs = static_cast<f64>(n.value());
        } else if (a == "--keep-level" && o.command == Command::master) {
            o.master.target_lufs.reset();
        } else if (a == "--pause" && o.command == Command::master) {
            auto n = number(a, 0, 60);
            if (!n.ok()) {
                return n.error();
            }
            o.master.pause_s = static_cast<f64>(n.value());
        } else if ((a == "--ddp" || a == "--album" || a == "--artist") && o.command == Command::master) {
            auto v = value(a);
            if (!v.ok()) {
                return v.error();
            }
            if (a == "--ddp") {
                o.master.ddp_dir = std::filesystem::path(v.value());
            } else if (a == "--album") {
                o.master.album_title = v.value();
            } else {
                o.master.album_artist = v.value();
            }
        } else if (a == "--multichannel") {
            o.sacd.multichannel = true;
        } else if (a == "--rate") {
            auto n = number(a, 88200, 176400);
            if (!n.ok() || (n.value() != 88200 && n.value() != 176400)) {
                return fail(ErrorCode::invalid_argument, "--rate needs 88200 or 176400");
            }
            o.sacd.pcm_rate = static_cast<u32>(n.value());
        } else if (a == "--format") {
            auto v = value(a);
            if (!v.ok()) {
                return v.error();
            }
            const auto f = to_format(v.value());
            if (!f) {
                return fail(ErrorCode::invalid_argument, "Unknown format: " + v.value());
            }
            o.settings.codec = *f;
        } else {
            known = false;
        }
        if (known) {
            continue;
        }
        // The options are in two chains of else-if: one long chain is too deeply nested for MSVC (C1061).
        if (a == "--level") {
            auto n = number(a, 0, 12);
            if (!n.ok()) {
                return n.error();
            }
            o.settings.compression_level = n.value();
        } else if (a == "--bitrate") {
            auto n = number(a, 8, 640);
            if (!n.ok()) {
                return n.error();
            }
            o.settings.bit_rate = s64{n.value()} * 1000;
        } else if (a == "--pattern") {
            auto v = value(a);
            if (!v.ok()) {
                return v.error();
            }
            o.settings.name_pattern = v.value();
        } else if (a == "--gaps") {
            auto v = value(a);
            if (!v.ok()) {
                return v.error();
            }
            const auto m = parse_gap_mode(v.value());
            if (!m) {
                return fail(ErrorCode::invalid_argument, "Unknown gap mode: " + v.value());
            }
            o.settings.gap_mode = *m;
        } else if (a == "--offset") {
            auto n = number(a, -5880, 5880);
            if (!n.ok()) {
                return n.error();
            }
            o.settings.rip.read_offset = n.value();
            o.offset_given = true;
        } else if (a == "--tracks") {
            auto v = value(a);
            if (!v.ok()) {
                return v.error();
            }
            const auto t = to_tracks(v.value());
            if (!t || t->empty()) {
                return fail(ErrorCode::invalid_argument, "Bad track list: " + v.value());
            }
            o.settings.tracks = *t;
        } else if (a == "--min-reads") {
            auto n = number(a, 1, 16);
            if (!n.ok()) {
                return n.error();
            }
            o.settings.rip.min_reads = n.value();
        } else if (a == "--max-reads") {
            auto n = number(a, 1, 99);
            if (!n.ok()) {
                return n.error();
            }
            o.settings.rip.max_reads = n.value();
        } else if (a == "--copies" && (o.command == Command::burn || o.command == Command::copy)) {
            auto n = number(a, 1, 99);
            if (!n.ok()) {
                return n.error();
            }
            o.burn.copies = n.value();
        } else if (a == "--write-speed" &&
                   (o.command == Command::burn || o.command == Command::copy || o.command == Command::build)) {
            auto n = number(a, 1, 99);
            if (!n.ok()) {
                return n.error();
            }
            o.burn.write_kbps = static_cast<u16>(n.value() * 176);
        } else if (a == "--test" &&
                   (o.command == Command::burn || o.command == Command::copy || o.command == Command::build)) {
            o.burn.test_write = true;
        } else if (a == "--write-offset" && (o.command == Command::burn || o.command == Command::copy)) {
            auto n = number(a, -5880, 5880);
            if (!n.ok()) {
                return n.error();
            }
            o.burn.write_offset = n.value();
        } else if (a == "--verify" &&
                   (o.command == Command::burn || o.command == Command::copy || o.command == Command::build)) {
            o.burn.verify = true;
        } else if (a == "--verify-offset" &&
                   (o.command == Command::burn || o.command == Command::copy || o.command == Command::verify)) {
            auto n = number(a, -5880, 5880);
            if (!n.ok()) {
                return n.error();
            }
            o.burn.verify_with.read_offset = n.value();
            o.verify_offset_given = true;
        } else if (a == "--no-cd-text" && (o.command == Command::burn || o.command == Command::copy)) {
            o.burn.plan.cd_text = false;
        } else if (a == "--eject" && o.command == Command::burn) {
            o.burn.eject_when_done = true;
        } else if (a == "--keep-open" && (o.command == Command::burn || o.command == Command::build)) {
            o.keep_open = true;
        } else if (a == "--write-mode" && (o.command == Command::burn || o.command == Command::build)) {
            auto v = value(a);
            if (!v.ok()) {
                return v.error();
            }
            if (v.value() == "auto") {
                o.data_mode = cd::DataWriteMode::automatic;
            } else if (v.value() == "dao") {
                o.data_mode = cd::DataWriteMode::at_once;
            } else if (v.value() == "tao") {
                o.data_mode = cd::DataWriteMode::track_at_once;
            } else if (v.value() == "incremental") {
                o.data_mode = cd::DataWriteMode::incremental;
            } else {
                return fail(ErrorCode::invalid_argument, "--write-mode must be auto, dao, tao or incremental");
            }
        } else if (a == "--layer-break" && o.command == Command::burn) {
            auto v = value(a);
            if (!v.ok()) {
                return v.error();
            }
            if (v.value() == "half") {
                o.layer_break = kBalancedLayerBreak;
            } else {
                const auto n = to_int(v.value(), 16, 4'173'824);
                if (!n || *n % 16 != 0) {
                    return fail(ErrorCode::invalid_argument,
                                "--layer-break must be half or a multiple of 16 from 16 to 4173824");
                }
                o.layer_break = *n;
            }
        } else if ((a == "--target" || a == "--temp") && o.command == Command::copy) {
            auto v = value(a);
            if (!v.ok()) {
                return v.error();
            }
            if (a == "--target") {
                o.copy_target = v.value();
            } else {
                o.copy.temp_dir = v.value();
            }
        } else if (a == "--keep-image" && o.command == Command::copy) {
            o.copy.keep_image = true;
        } else if (a == "--full" && o.command == Command::erase) {
            o.erase_full = true;
        } else if (a == "--to" && o.command == Command::usb) {
            auto v = value(a);
            if (!v.ok()) {
                return v.error();
            }
            o.usb_targets.push_back(v.value());
        } else if (a == "--mode" && o.command == Command::usb) {
            auto v = value(a);
            if (!v.ok()) {
                return v.error();
            }
            if (v.value() == "auto") {
                o.usb_mode.reset();
            } else {
                auto mode = parse_usb_write_mode(v.value());
                if (!mode.ok()) {
                    return fail(ErrorCode::invalid_argument, "--mode must be auto, as-is or uefi");
                }
                o.usb_mode = mode.value();
            }
        } else if (a == "--no-verify" && o.command == Command::usb) {
            o.usb_verify = false;
        } else if (a == "--ntfs" && o.command == Command::usb) {
            o.usb_ntfs = true;
        } else if (a == "--split-wim" && o.command == Command::usb) {
            o.usb_split_wim = true;
        } else if (a == "--yes" &&
                   (o.command == Command::erase || o.command == Command::drive || o.command == Command::usb ||
                    o.command == Command::partition || o.command == Command::wipe || o.command == Command::volume)) {
            o.yes = true;
        } else if (a == "--deleted" && o.command == Command::wipe) {
            o.wipe_deleted = true;
        } else if (a == "--free-space" && o.command == Command::wipe) {
            o.wipe_free_space = true;
        } else if (a == "--mode" && o.command == Command::wipe) {
            auto v = value(a);
            if (!v.ok()) {
                return v.error();
            }
            auto mode = parse_erase_mode(v.value());
            if (!mode.ok() || mode.value() == EraseMode::signatures) {
                return fail(ErrorCode::invalid_argument, "wipe --mode takes zeros, random or 3pass");
            }
            o.wipe_mode = v.value();
        } else if (a == "--speed") {
            auto n = number(a, 176, 65535);
            if (!n.ok()) {
                return n.error();
            }
            o.read_speed = n.value();
        } else if (a == "--release") {
            auto n = number(a, 1, 100);
            if (!n.ok()) {
                return n.error();
            }
            o.release = n.value() - 1;
        } else if (a == "--no-c2") {
            o.settings.rip.use_c2 = false;
        } else if (a == "--no-musicbrainz") {
            o.musicbrainz = false;
        } else if (a == "--no-accuraterip") {
            o.accuraterip = false;
        } else if (a == "--no-ctdb") {
            o.ctdb = false;
        } else if (a == "--no-ctdb-repair") {
            o.ctdb_repair = false;
        } else if (a == "--ctdb-submit") {
            o.ctdb_submit = true;
        } else if (a == "--test-and-copy") {
            o.settings.test_and_copy = true;
        } else if (a == "--no-offset-list") {
            o.offset_list = false;
        } else if (a == "--hdcd-decode") {
            o.settings.hdcd_decode = true;
        } else if (a == "--no-cdg") {
            o.settings.write_cdg = false;
        } else if (a == "--image") {
            o.image = true;
        } else if (a == "--no-sub") {
            o.image_sub = false;
        } else if (a == "--library") {
            o.database = kSharedLibrary;
        } else if (a == "--database") {
            auto v = value(a);
            if (!v.ok()) {
                return v.error();
            }
            o.database = v.value();
        } else if (a == "--keep-wav") {
            o.settings.keep_wav = true;
        } else if (a == "--session" && (o.command == Command::files || o.command == Command::extract)) {
            auto v = value(a);
            if (!v.ok()) {
                return v.error();
            }
            const auto n = to_int(v.value(), 1, 99);
            if (!n) {
                return fail(ErrorCode::invalid_argument, "--session needs a number from 1 to 99");
            }
            o.browse.session = *n;
        } else if (a == "--iso" && (o.command == Command::files || o.command == Command::extract)) {
            o.browse.prefer_iso = true;
        } else if (a == "--hfs" && (o.command == Command::files || o.command == Command::extract)) {
            o.browse.prefer_hfs = true;
        } else if (a == "--file-system" && (o.command == Command::files || o.command == Command::extract)) {
            auto v = value(a);
            if (!v.ok()) {
                return v.error();
            }
            const auto n = to_int(v.value(), 1, 99);
            if (!n) {
                return fail(ErrorCode::invalid_argument, "--file-system needs a number from 1 to 99");
            }
            o.browse.volume = *n;
        } else if (a == "--partition" && (o.command == Command::files || o.command == Command::extract ||
                                          o.command == Command::wipe || o.command == Command::volume)) {
            auto v = value(a);
            if (!v.ok()) {
                return v.error();
            }
            const auto n = to_int(v.value(), 1, 256);
            if (!n) {
                return fail(ErrorCode::invalid_argument, "--partition needs a number from 1 to 256");
            }
            o.browse.partition = *n;
        } else if (a == "--password" && (o.command == Command::files || o.command == Command::extract ||
                                         o.command == Command::convert || o.command == Command::check_image)) {
            auto v = value(a);
            if (!v.ok()) {
                return v.error();
            }
            o.browse.password = v.value();
            o.convert.password = v.value();
        } else if (a == "--new-password" && o.command == Command::convert) {
            auto v = value(a);
            if (!v.ok()) {
                return v.error();
            }
            if (v.value().empty()) {
                return fail(ErrorCode::invalid_argument, "--new-password needs a password that is not empty");
            }
            o.convert.output_password = v.value();
        } else if (a == "--aes" && o.command == Command::convert) {
            auto n = number(a, 128, 256);
            if (!n.ok()) {
                return n.error();
            }
            if (n.value() != 128 && n.value() != 256) {
                return fail(ErrorCode::invalid_argument, "--aes needs 128 or 256");
            }
            o.convert.output_key_bits = static_cast<u32>(n.value());
        } else if ((a == "--recursive" || a == "-r") && o.command == Command::files) {
            o.browse_recursive = true;
        } else if (a == "--list" && o.command == Command::files) {
            if (i + 1 >= args.size()) {
                return fail(ErrorCode::invalid_argument, "--list needs a file");
            }
            o.browse_list = args[++i];
        } else if (a == "--overwrite") {
            o.settings.overwrite = true;
            o.convert.overwrite = true;
            o.audio_convert.overwrite = true;
        } else if (a == "--no-cue") {
            o.settings.write_cue = false;
        } else if (a == "--no-log") {
            o.settings.write_log = false;
        } else if (a == "--quiet" || a == "-q") {
            o.quiet = true;
        } else if (o.command == Command::checksum && !a.starts_with("-")) {
            o.checksum_items.emplace_back(a);
        } else {
            return fail(ErrorCode::invalid_argument, "Unknown option: " + a);
        }
    }
    if (o.settings.rip.max_reads < o.settings.rip.min_reads) {
        return fail(ErrorCode::invalid_argument, "--max-reads must be at least --min-reads");
    }
    o.sacd.output_dir = o.settings.output_dir;
    o.sacd.name_pattern = o.settings.name_pattern;
    o.sacd.tracks = o.settings.tracks;
    o.sacd.compression_level = o.settings.compression_level;
    o.sacd.overwrite = o.settings.overwrite;
    o.master.output_dir = o.settings.output_dir;
    o.master.overwrite = o.settings.overwrite;
    o.copy.rip = o.settings.rip;
    o.copy.copies = o.burn.copies;
    o.copy.write_kbps = o.burn.write_kbps;
    o.copy.test_write = o.burn.test_write;
    o.copy.write_offset = o.burn.write_offset;
    o.copy.cd_text = o.burn.plan.cd_text;
    o.burn.plan.cdg_files = o.settings.write_cdg;
    o.copy.cdg = o.settings.write_cdg;
    if (!o.verify_offset_given && o.offset_given) {
        o.burn.verify_with.read_offset = o.settings.rip.read_offset;
    }
    o.copy.verify = o.burn.verify;
    o.copy.verify_with = o.burn.verify_with;
    if (o.copy.temp_dir.empty()) {
        std::error_code ec;
        o.copy.temp_dir = std::filesystem::temp_directory_path(ec);
    }
    o.photo_cd.output_dir = o.settings.output_dir;
    o.photo_cd.pictures = o.settings.tracks;
    o.photo_cd.overwrite = o.settings.overwrite;
    if (o.command == Command::photocd_make) {
        const fs::PcdLevel level = o.photo_cd.level;
        if (level != fs::PcdLevel::base && level != fs::PcdLevel::four_base && level != fs::PcdLevel::sixteen_base) {
            return fail(ErrorCode::invalid_argument, "The size of a new Photo CD must be base, 4base or 16base");
        }
        o.photo_cd_make.level = level;
        o.photo_cd_make.color = o.photo_cd.color;
        o.photo_cd_make.output = o.settings.output_dir / o.photo_cd_name;
        o.photo_cd_make.overwrite = o.settings.overwrite;
    }
    if (o.command == Command::usb && !o.usb_from.empty()) {
        if (o.usb_image.empty() || !o.usb_targets.empty() || o.usb_mode) {
            return fail(ErrorCode::invalid_argument, "usb --from needs the image to write, and no --to or --mode");
        }
    } else if (o.command == Command::usb && o.usb_format) {
        return fail(ErrorCode::invalid_argument, "usb --format needs --from");
    } else if (o.command == Command::usb && o.usb_image.empty() != o.usb_targets.empty()) {
        return fail(ErrorCode::invalid_argument, o.usb_image.empty() ? "usb --to needs the image to write"
                                                                     : "usb IMAGE needs one or more --to drives");
    }
    if (o.command == Command::build) {
        if (!o.data_append && (o.keep_open || o.burn.test_write || o.burn.verify || o.burn.write_kbps != 0xFFFF ||
                               o.data_mode != cd::DataWriteMode::automatic)) {
            return fail(ErrorCode::invalid_argument, "The write options of build need --append");
        }
        o.data_build.overwrite = o.settings.overwrite;
        if (!o.boot_bios.file.empty()) {
            o.data_build.boot.push_back(o.boot_bios);
        }
        if (!o.boot_efi.empty()) {
            BootImage efi;
            efi.file = o.boot_efi;
            efi.platform = fs::BootPlatform::efi;
            efi.id = o.boot_bios.id;
            o.data_build.boot.push_back(efi);
        }
        o.data_build.output =
            o.data_build_name.empty() ? o.settings.output_dir : o.settings.output_dir / o.data_build_name;
    }
    if (o.command == Command::checksum) {
        if (o.checksum_items.empty()) {
            return fail(ErrorCode::invalid_argument,
                        o.checksum_check ? "checksum --check needs checksum files" : "checksum needs files or folders");
        }
        if (o.checksum_check && (o.checksum_kinds.any() || !o.checksum_output.empty())) {
            return fail(ErrorCode::invalid_argument, "checksum --check takes no --checksum or --output");
        }
        if (!o.checksum_kinds.any()) {
            o.checksum_kinds.set(ChecksumKind::sha256);
        }
    }
    if (o.command == Command::wipe) {
        const int asks = (o.wipe_paths.empty() ? 0 : 1) + (o.wipe_deleted ? 1 : 0) + (o.wipe_free_space ? 1 : 0);
        if (asks != 1) {
            return fail(ErrorCode::invalid_argument, "wipe takes paths, --deleted or --free-space (one of them)");
        }
    }
    if (o.command == Command::convert_audio && o.out_given) {
        o.audio_convert.output_dir = o.settings.output_dir;
    }
    if ((o.command == Command::convert || o.command == Command::read) && !o.convert_format_given) {
        const auto format = image_output_from_path(o.convert.output);
        if (!format) {
            return fail(
                ErrorCode::invalid_argument,
                "The extension of the output file does not give a format: use .cue, .ccd, .mds, .nrg, .cdi, .ibp, "
                ".iso, .toast, .cdr, .dmg, .cso, .zso, .dax, .gz, .bz2, .zip, .vhd, .vhdx, .vmdk, .vdi or "
                ".qcow2, or --format");
        }
        o.convert.format = *format;
    }
    return o;
}

}  // namespace dc::dub::cli
