// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#pragma once

/// @file
/// The settings of the window program that stay between runs.

#include <deckcast/base/types.hpp>
#include <deckcast/dub/disc_jobs.hpp>

#include <filesystem>
#include <string>

namespace dc::dub::app {

/// The output formats of the format control, in its order.
enum class OutputFormat { flac, wav, mp3, opus };

/// The settings that stay between runs.
struct AppSettings {
    std::filesystem::path output_dir;               ///< The output folder.
    OutputFormat format{OutputFormat::flac};        ///< The output format.
    GapMode gap_mode{GapMode::append_to_previous};  ///< The gap mode.
    int read_offset{0};                             ///< The read offset correction of the drive, in samples.
    bool read_offset_set{false};                    ///< The user gave read_offset. Else the drive offset list does.
    bool online{true};                              ///< Ask MusicBrainz and AccurateRip.
    bool add_to_library{true};                      ///< Add the files of a rip to the shared library.
    bool disc_image{false};                         ///< Rip a disc image (BIN, CUE and SUB) and no track files.
    int image_format{0};  ///< The container of a disc image on Copy › CD or DVD: an index of dc::dub::kImageOutputs.
    bool measure_dpm{false};        ///< After a CD image rip, measure the angles of the sectors (DPM).
    bool hdcd_decode{false};        ///< Also write a decoded 24-bit file of each HDCD track.
    bool test_and_copy{false};      ///< Read each track two times and compare the CRCs.
    bool ctdb_repair{true};         ///< Repair a rip with the CTDB repair data when an entry matches with errors.
    bool ctdb_submit{false};        ///< The user agreed to send each good rip to CTDB.
    int sacd_output{0};             ///< The SACD copy format: 0 DSF, 1 DSDIFF, 2 FLAC (SacdOutput).
    bool sacd_multichannel{false};  ///< Copy the multi-channel area of an SACD image.
    u32 sacd_pcm_rate{88200};       ///< The FLAC rate of an SACD copy: 88200 or 176400.
    int photo_cd_format{0};         ///< The Photo CD picture format: 0 PNG, 1 TIFF (PictureFormat).
    int photo_cd_level{2};          ///< The Photo CD size: 0 Base/16 to 4 16Base (fs::PcdLevel).
    int photo_cd_color{0};          ///< The Photo CD colour: 0 Kodak, 1 sRGB (fs::PcdColor).
    bool photo_cd_upright{true};    ///< Turn each Photo CD picture upright.
    int photo_cd_make_level{2};     ///< The size of a new Photo CD: 0 Base, 1 4Base, 2 16Base.
    int photo_cd_make_color{0};     ///< The colour of a new Photo CD: 0 Kodak, 1 sRGB.
    int photo_cd_make_cdi{3};       ///< The CD-i viewer of a new Photo CD: 0 none, 1 click to
                                    ///< go on, 2 5 s, 3 8 s, 4 15 s for each picture.
    int data_systems{3};        ///< The file systems of Create › Data disc: 0 ISO 9660 to 4 UDF (FileSystems order).
    int data_udf{0};            ///< The UDF revision of Create › Data disc: 0 1.02 to 5 2.60.
    bool data_mp3{false};       ///< Create › Data disc makes a disc for MP3 players (apply_mp3_disc_preset()).
    int data_media{1};          ///< The disc of Create › Data disc for the space: an entry of kDataMedia.
    int burn_speed{0};          ///< The write speed of Burn › Audio CD: 0 the fastest, else an entry of kBurnSpeeds.
    int burn_write_offset{0};   ///< The write offset of the drive, in samples.
    bool burn_cd_text{true};    ///< Write the text of the CUE sheet as CD-TEXT.
    bool burn_verify{false};    ///< Read each written disc again and compare it with the image.
    bool usb_verify{true};      ///< Read each USB drive again after Burn › USB drive and compare it with the image.
    bool forensic_mode{false};  ///< Tools › Forensic mode: no writes to drives, and the system does not mount them.
    bool ask_admin_at_start{true};  ///< Windows: start again with the UAC prompt when Dub has no administrator rights.
    std::string mount_block_restore;  ///< The restore data of the active mount block (see
                                      ///< dc::fs::MountBlock::restore_data()). Not empty at a start: Dub crashed.
    int burn_when_done{0};        ///< After the last disc of Burn › Disc or floppy: 0 nothing, 1 eject, 2 close Dub.
    int convert_image_format{0};  ///< The output of Convert › Disc image: an index of dc::dub::kImageOutputs.
    u32 convert_checksums{32};    ///< The checksum files of Convert › Disc image: a dc::dub::ChecksumKinds mask
                                  ///< (32 is SHA-256).
    std::string convert_dat_paths;  ///< The DAT files and folders of "Check tracks", separated by ";" (UTF-8).
    u32 checksum_kinds{32};         ///< The checksum files of Explore › Checksums: a dc::dub::ChecksumKinds mask.
    int convert_audio_format{0};    ///< The output of Convert › Audio files: an index of dc::dub::kAudioOutputs.
    u32 convert_audio_rate{0};      ///< The PCM rate of Convert › Audio files: 0 keeps the rate.
    int convert_audio_bits{0};      ///< The bits of Convert › Audio files: 0 keeps them, else 16, 24 or 32.
    int convert_audio_dither{1};    ///< The dither of Convert › Audio files: 0 none, 1 TPDF, 2 shaped.
    u32 convert_audio_dsd_rate{2822400};  ///< The DSD rate of Convert › Audio files.
    bool convert_audio_tags{true};        ///< Convert › Audio files copies the tags and the pictures.
    std::filesystem::path
        convert_audio_dir;       ///< The output folder of Convert › Audio files. Empty: next to each input.
    bool show_start_page{true};  ///< Show the start page when Dub starts.
    std::string last_page{
        "copy-disc"};  ///< The key of the last page (see shell.hpp), for a start without the start page.
};

/// Gives the settings file: "settings.json" in the folder of the program settings of the user
/// (%APPDATA%\DeckCast Dub, ~/Library/Application Support/DeckCast Dub, or
/// $XDG_CONFIG_HOME/deckcast-dub).
[[nodiscard]] std::filesystem::path settings_file();

/// Gives the default output folder: the Music folder of the user.
[[nodiscard]] std::filesystem::path default_music_dir();

/// Reads the settings file. A missing or bad file gives the defaults.
[[nodiscard]] AppSettings load_settings(const std::filesystem::path& file);

/// Writes the settings file. A failure is ignored: the settings are not important enough to stop the program.
void save_settings(const AppSettings& settings, const std::filesystem::path& file);

}  // namespace dc::dub::app
