// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#pragma once

/// @file
/// The command line of deckcast-dub-cli.

#include <deckcast/base/result.hpp>
#include <deckcast/dub/audio_convert.hpp>
#include <deckcast/dub/cd_copy.hpp>
#include <deckcast/dub/cd_master.hpp>
#include <deckcast/dub/cd_project.hpp>
#include <deckcast/dub/cue_burn.hpp>
#include <deckcast/dub/dat_verify.hpp>
#include <deckcast/dub/data_build.hpp>
#include <deckcast/dub/data_burn.hpp>
#include <deckcast/dub/drive_image.hpp>
#include <deckcast/dub/drive_tools.hpp>
#include <deckcast/dub/forensic_image.hpp>
#include <deckcast/dub/fs_jobs.hpp>
#include <deckcast/dub/photo_cd_copy.hpp>
#include <deckcast/dub/photo_cd_make.hpp>
#include <deckcast/dub/rip_session.hpp>
#include <deckcast/dub/sacd_copy.hpp>

#include <optional>
#include <string>
#include <vector>

namespace dc::dub::cli {

/// What the program does.
enum class Command {
    help,           ///< Write the usage text.
    version,        ///< Write the version, the repository, the licence and the third-party components.
    licenses,       ///< Write the full licence text and the notices of the third-party components.
    list_drives,    ///< Write the CD drives.
    info,           ///< Write the facts of the disc and the album data.
    offset,         ///< Find the read offset of the drive.
    rip,            ///< Rip the disc.
    sacd,           ///< Copy the tracks of an SACD image to DSF, DSDIFF or FLAC files.
    master,         ///< Master audio files to an audio CD master: 16-bit WAV files, a CUE sheet and DDP.
    cd_project,     ///< Open, check and export a CD mastering project: a project file, a CUE sheet or audio files.
    photocd,        ///< Copy the pictures of a Photo CD image, or one Image Pac, to PNG or TIFF files.
    photocd_make,   ///< Make a Photo CD disc image (BIN and CUE) from pictures.
    burn,           ///< Write an audio CD from a CUE sheet.
    media,          ///< Write the state of the writable disc: blank, appendable or closed, and the free space.
    erase,          ///< Erase a CD-RW.
    copy,           ///< Copy an audio CD: read it to an image, then write the copies.
    verify,         ///< Compare the disc in the drive with a CUE sheet, sector by sector.
    build,          ///< Make a data image (.iso or .udf) from files and folders.
    drive,          ///< Run a drive tool: show the drive, lock the tray, close the disc, set the region and others.
    usb,            ///< List the USB drives, or write an image to one or more USB drives.
    scan,           ///< Examine a folder and tell the tasks that agree with it.
    convert,        ///< Convert a disc image to another container (Convert › Disc image).
    read,           ///< Read the disc in the drive to an image file (Read mode).
    convert_audio,  ///< Convert audio files to another format (Convert › Audio files).
    check_image,    ///< Give the checksums of each track of a disc image, and check them against DAT files.
    checksum,       ///< Write checksum files of files and folders, or check the files of checksum files.
    file_types,     ///< Show, add or remove the connection of the files of Dub to the window program.
    menus,          ///< Show, add or remove the "Checksums with DeckCast Dub" item of the file manager menus.
    files,          ///< List the files of a disc image (the image browser).
    extract,        ///< Extract files and folders of a disc image (the image browser).
    forensic,       ///< Write a disc image or files as a forensic image (E01, Ex01 or L01).
    /// Check a forensic image against its stored MD5 and SHA-1 digests.
    forensic_verify,
    samples,  ///< Save the samples of E-mu sampler files (E4B, EXB with its SamplePool, EBL) as WAV files.
    floppy,   ///< Make or change a floppy image, or read or write a disk on a Greaseweazle floppy adapter.
    /// Report, change or format the partitions of a USB drive, a memory card or a disk image file.
    partition,
    /// Securely erase files and folders, deleted files or the free space of a FAT, exFAT or NTFS volume.
    wipe,
    /// Add, rename and delete files and folders of a FAT, exFAT or NTFS volume.
    volume,
    /// Stop the system from mounting new USB drives and memory cards (forensic mode), or permit it again.
    forensic_mode,
    /// Make or change a DVD-Video project (.dubdvd): titles, slideshows, chapters, menus and the rules check.
    dvd,
    /// Make or change an SACD album project (.dubsacd): DSD and PCM files, tracks, text, the rules check and the
    /// DSDIFF Edited Master.
    dsd,
    /// Make or change a Video CD or Super Video CD project (.dubvcd), and make its disc image.
    vcd,
    /// Make a DVD-Audio disc: the AUDIO_TS folder of LPCM groups and a disc image.
    dvda,
};

/// The value of Options::database for the shared DeckCast library.
inline constexpr const char* kSharedLibrary = "shared";

/// The parsed command line.
/// The settings of the cd-project command.
struct CdProjectOptions {
    std::vector<std::filesystem::path> inputs;     ///< One project file, one CUE sheet, or audio files.
    std::optional<std::filesystem::path> ddp_dir;  ///< Write a DDP fileset into this folder.
    std::optional<std::filesystem::path> wav_dir;  ///< Write one WAV file and a CUE sheet into this folder.
    std::string wav_name{"disc"};                  ///< The name of the WAV file and the CUE sheet.
    std::optional<std::filesystem::path> save;     ///< Save the project to this file.
    mastering::TimeFormat time_format{mastering::TimeFormat::cd_time};  ///< The time format of the track list.
    bool check_clips{true};          ///< Stop an export when the clip check finds a clip.
    std::optional<s32> cd_minutes;   ///< The target disc length: 74 or 80 minutes.
    std::optional<f64> pause_s;      ///< The pause between appended files, in seconds.
    std::optional<f64> master_lufs;  ///< Run the mastering chain to this loudness.
    bool hdcd{false};                ///< With the mastering chain: HDCD in place of dither.
};

struct Options {
    Command command{Command::help};
    std::string drive;         ///< The drive. Empty uses the first drive.
    RipSettings settings;      ///< The rip settings.
    bool musicbrainz{true};    ///< Look up the album at MusicBrainz.
    bool accuraterip{true};    ///< Get the AccurateRip database file.
    bool ctdb{true};           ///< Look up the disc in the CUETools database (CTDB).
    bool ctdb_repair{true};    ///< Repair a rip with the CTDB repair data when an entry matches with errors.
    bool ctdb_submit{false};   ///< Send a good rip to CTDB.
    bool offset_given{false};  ///< True when --offset sets the read offset; else the drive offset list gives it.
    bool offset_list{true};    ///< Use the AccurateRip drive offset list when --offset is not given.
    bool image{false};         ///< Rip a disc image (BIN, CUE and SUB) and no track files.
    bool image_sub{true};      ///< Write the SUB file of a disc image.
    /// The database for the files and the rip record: nothing (the default) uses no database and writes
    /// the files only, kSharedLibrary uses the shared DeckCast library, and other text is a SQLite file.
    std::optional<std::string> database;
    int release{0};                    ///< The MusicBrainz release to use, from 0, in the order of the match.
    std::optional<int> read_speed;     ///< The read speed in kB/s, or nothing for the drive default.
    bool quiet{false};                 ///< Write no progress.
    std::filesystem::path sacd_image;  ///< The SACD image of the sacd command.
    /// The settings of the sacd command. The output folder, the pattern, the tracks, the level and overwrite come
    /// from the same options as for a rip.
    SacdCopySettings sacd;
    /// The settings of the master command. The output folder and overwrite come from --out and --overwrite.
    CdMasterSettings master;
    /// The settings of the cd-project command.
    CdProjectOptions cd_project;
    /// The disc image (CUE, BIN or ISO) or the Image Pac file (.PCD) of the photocd command.
    std::filesystem::path photo_cd_input;
    /// The settings of the photocd command. The output folder, the pictures (--tracks) and overwrite come from
    /// the same options as for a rip.
    PhotoCdCopySettings photo_cd;
    /// The pictures and the folders of pictures of the photocd-make command, in order.
    std::vector<std::filesystem::path> photo_cd_sources;
    /// The settings of the photocd-make command. The size and the colour come from --size and --color, the BIN
    /// file from --out and --name, and the pictures from photo_cd_sources (the program lists the folders).
    PhotoCdMakeSettings photo_cd_make;
    /// The name of the BIN file of the photocd-make command.
    std::string photo_cd_name{"PHOTO_CD.BIN"};
    /// The CUE sheet of the burn command and of the verify command.
    std::filesystem::path burn_cue;
    /// The settings of the burn command.
    BurnSettings burn;
    /// The settings of the copy command. The copies, the speed, the test write, the write offset and CD-TEXT
    /// come from the options of burn, and the read offset and the reads from the options of a rip.
    CopySettings copy;
    std::string copy_target;               ///< The drive that writes the copies. Empty: the drive that reads.
    bool erase_full{false};                ///< Erase the whole disc, not only the table of contents.
    bool yes{false};                       ///< Erase, or run a drive tool that cannot be undone, without the question.
    DriveToolRequest drive_tool;           ///< The drive command: the tool and its value.
    std::filesystem::path usb_image;       ///< The usb command: the image to write. Empty lists the drives.
    std::filesystem::path scan_folder;     ///< The scan command: the folder to examine.
    std::vector<std::string> usb_targets;  ///< The usb command: the drives of --to.
    bool usb_verify{true};                 ///< The usb command: verify each drive (off with --no-verify).
    bool usb_ntfs{false};                  ///< The usb command: --ntfs, an NTFS partition with all the files.
    bool usb_split_wim{false};             ///< The usb command: --split-wim, install.wim as .swm parts.
    std::optional<UsbWriteMode>
        usb_mode;          ///< The usb command: the mode of --mode. Empty: the mode that fits the image.
    std::string usb_from;  ///< The usb command: the drive of --from, to read into the image.
    std::optional<DriveImageFormat>
        usb_format;  ///< The usb command: the format of --format for a read. Empty: from the extension.
    /// True when --verify-offset sets the read offset of the verification. Else --offset sets it, or for a
    /// copy with one drive the read offset of the drive.
    bool verify_offset_given{false};
    /// The burn command of a data image (.iso or .udf): close the session but not the disc.
    bool keep_open{false};
    bool data_append{false};  ///< build: add the image as a new session to the appendable disc in the drive.
    /// The burn command of a data image: the write type of --write-mode.
    cd::DataWriteMode data_mode{cd::DataWriteMode::automatic};
    /// The burn command of a data image: the layer break of --layer-break (0: the value of the drive;
    /// kBalancedLayerBreak: half on each layer).
    s32 layer_break{0};
    /// The settings of the build command. The files and folders come from the arguments, the image from --out
    /// and --name, and overwrite from --overwrite.
    DataBuildSettings data_build;
    /// The name of the image file of the build command. Empty: the label and ".iso" (".udf" for UDF alone).
    std::string data_build_name;
    /// The BIOS boot image of the build command (--boot), with the settings of the --boot-... options.
    BootImage boot_bios;
    /// The UEFI boot image of the build command (--boot-efi).
    std::filesystem::path boot_efi;
    /// The settings of the convert command: the input and the output come from the arguments, the format from
    /// --format or the extension of the output, the checksum files from --md5, --sha1, --sha256 and --checksums,
    /// and overwrite from --overwrite.
    ImageConvertSettings convert;
    std::filesystem::path check_image;                  ///< The disc image of the check-image command.
    std::vector<std::filesystem::path> dats;            ///< The DAT files and folders of --dat.
    ChecksumKinds check_kinds;                          ///< The extra checksums of check-image (--checksum).
    std::vector<std::filesystem::path> checksum_items;  ///< The files and folders, or the checksum files, of checksum.
    ChecksumKinds checksum_kinds;                       ///< The kinds of checksum (--checksum). Empty: SHA-256.
    bool checksum_check{false};                         ///< checksum --check: check the checksum files.
    std::string system_action{"status"};                ///< menus and file-types: "status", "install" or "remove".
    std::string forensic_action{"status"};              ///< forensic-mode: "status", "on" or "off".
    std::filesystem::path
        window_program;  ///< menus and file-types --program: the window program. Empty: the one next to the CLI.
    std::filesystem::path checksum_output;  ///< checksum --output: the path of the checksum files, without extension.
    bool convert_format_given{false};       ///< True when --format sets the container of the convert command.
    /// The read command: the software retries of a data sector (DVD, BD and data CD to ISO) after the first read.
    int read_retries{3};
    /// The read command: the read retry count of the drive (mode page 01h) during the read. No value: no change.
    std::optional<int> hardware_retries;
    /// The settings of the convert-audio command: the inputs come from the arguments, the folder from --out, and the
    /// rest from --format, --rate, --bits, --dither, --bitrate, --dsd-rate, --no-tags and --overwrite.
    AudioConvertSettings audio_convert;
    bool out_given{false};                  ///< True when --out gives the output folder.
    std::filesystem::path browse_image;     ///< files and extract: the disc image.
    bool browse_disc{false};                ///< files and extract --disc: the disc in the drive, not an image.
    std::vector<std::string> browse_paths;  ///< files and extract: the paths in the image. Empty: the root folder.
    BrowseOptions browse;                   ///< files and extract: --session, --iso, --hfs and --file-system.
    bool browse_recursive{false};           ///< files --recursive: list the folders below too.
    std::filesystem::path browse_list;      ///< files --list: write the list of all files to this file.
    std::filesystem::path forensic_source;  ///< forensic: the disc image, folder or file to write.
    std::filesystem::path forensic_output;  ///< forensic and forensic-verify: the image to write or to check.
    bool forensic_format_given{false};      ///< True when --format sets the kind of forensic image.
    /// forensic: the format (--format or the extension of OUTPUT), --compression, --segment and the case facts.
    ForensicMakeOptions forensic;
    std::vector<std::filesystem::path> sample_files;  ///< samples: the E-mu files.
    std::string floppy_action;                        ///< floppy: the action, for example "add".
    std::filesystem::path floppy_image;               ///< floppy: the image file (IMA, IMG, VFD, FLP, DSK or IMZ).
    std::vector<std::string> floppy_args;             ///< floppy: the other arguments of the action.
    std::string floppy_format{"1.44 MB"};             ///< floppy new --format: the name of the floppy format.
    std::string floppy_label;                         ///< floppy new and make --label: the volume label.
    std::string floppy_system;                        ///< floppy make --system: the computer, for example "amiga".
    std::string floppy_to{"/"};                       ///< floppy add --to: the folder of the image.
    bool floppy_replace{false};                       ///< floppy add --replace: overwrite files with the same name.
    bool floppy_format_given{false};                  ///< floppy: --format was given (read finds the format else).
    std::string floppy_port;                          ///< floppy read/write --port: the port of the Greaseweazle.
    std::string floppy_device;  ///< floppy read/write --device: a floppy drive of the system instead of a Greaseweazle.
    bool floppy_stop_on_error{false};           ///< floppy read/write --stop-on-error: stop at the first bad sector.
    u32 floppy_unit{0};                         ///< floppy read/write --unit: the drive unit (0 is A).
    bool floppy_shugart{false};                 ///< floppy read/write --bus shugart: a Shugart bus.
    bool floppy_double_step{false};             ///< floppy read/write --double-step: 40 tracks in 80.
    s32 floppy_retries{-1};                     ///< floppy read/write --retries: the tries (-1: the default).
    u32 floppy_revs{2};                         ///< floppy read --revs: the revolutions of each read.
    bool floppy_verify{true};                   ///< floppy write --no-verify: false.
    u32 floppy_first{1};                        ///< floppy batch --first: the number of the first disk.
    u32 floppy_count{0};                        ///< floppy batch --count: the disks to read (0: until the user stops).
    std::string dvd_action;                     ///< dvd and vcd: the action, for example "add-title".
    std::filesystem::path dvd_project;          ///< dvd and vcd: the project file. vcd make: the BIN file.
    std::vector<std::string> dvd_args;          ///< dvd and vcd: the other arguments of the action.
    std::vector<std::string> dsd_args;          ///< dsd: all arguments after "dsd" (dsd_command.cpp reads them).
    std::vector<std::string> dvda_args;         ///< dvda: all arguments after "dvda" (dvda_command.cpp reads them).
    std::string dvd_name;                       ///< dvd --name: the name of the project, title or chapter.
    std::string dvd_standard{"ntsc"};           ///< dvd new --standard: ntsc or pal.
    std::string dvd_aspect{"4:3"};              ///< dvd new --aspect: 4:3 or 16:9.
    std::string dvd_disc{"dvd5"};               ///< dvd new --disc: dvd5 or dvd9.
    u32 dvd_video_kbps{0};                      ///< dvd encode --video-kbps: the video rate, or 0 to fit the disc.
    u32 dvd_audio_kbps{192};                    ///< dvd encode --audio-kbps: the AC-3 rate.
    bool dvd_keep_streams{false};               ///< dvd author --keep-streams: keep the encoded streams.
    std::optional<std::string> dvd_background;  ///< dvd menu --background: a picture or a video, or "none".
    std::optional<std::string> dvd_music;       ///< dvd menu --music: an audio file, or "none".
    std::optional<std::string> dvd_length;      ///< dvd menu --length: "auto" or a time.
    bool vcd_super{false};                      ///< vcd new and make --svcd: a Super Video CD.
    bool vcd_menu{true};                        ///< vcd make --no-menu: false.
    std::optional<std::string> vcd_album;       ///< vcd --album: the album ID.
    std::optional<bool> vcd_cdi_player;         ///< vcd --cdi-player on or off.
    std::optional<std::string> vcd_files;       ///< vcd --files: a folder of files for the data track, or "none".
    std::string partition_action;               ///< partition: the action, for example "add".
    std::string partition_target;               ///< partition: the drive or the disk image file.
    std::vector<std::string> partition_args;    ///< partition: the other arguments of the action.
    bool partition_json{false};                 ///< partition report --json: write the report as JSON.
    bool partition_deep{false};                 ///< partition report --deep: read each sector of the free space.
    std::string partition_label;                ///< partition format --label: the volume label.
    std::string partition_create;               ///< partition new --create SIZE: make the image file first.
    bool partition_logical{false};              ///< partition add --logical: a logical partition of an MBR.
    std::string wipe_target;                    ///< wipe: the drive or the disk image file.
    std::vector<std::string> wipe_paths;        ///< wipe: the files and folders to erase.
    bool wipe_deleted{false};                   ///< wipe --deleted: write over the deleted files of the volume.
    bool wipe_free_space{false};                ///< wipe --free-space: write over the free space of the volume.
    std::string wipe_mode{"zeros"};             ///< wipe --mode: zeros, random or 3pass.
    std::string volume_action;                  ///< volume: add, mkdir, rename or delete.
    std::string volume_target;                  ///< volume: the drive or the disk image file.
    std::vector<std::string> volume_args;       ///< volume: the sources (add) or the paths and the new name.
    std::string volume_to{"/"};                 ///< volume add --to: the folder of the volume.
    bool volume_replace{false};                 ///< volume add --replace: replace files with the same name.
    bool volume_chkdsk{false};                  ///< volume --chkdsk: repair a volume that is not clean with chkdsk.
};

/// Gives the usage text.
[[nodiscard]] std::string usage();

/// Parses the arguments after the program name. It fails with invalid_argument and a message that
/// names the bad argument.
[[nodiscard]] Result<Options> parse_options(const std::vector<std::string>& args);

}  // namespace dc::dub::cli
