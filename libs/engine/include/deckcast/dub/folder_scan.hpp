// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Create › Folder: examines a folder and tells what it holds (a DVD-Video, DVD-Audio or Blu-ray structure, audio,
/// a CD image, video or other data), and which tasks agree with it. For a VIDEO_TS folder, it checks that the IFO
/// tables and the VOB sizes agree before Dub burns the folder as it is.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/dub/data_build.hpp>

#include <filesystem>
#include <string>
#include <vector>

namespace dc::dub {

/// What a folder holds.
enum class FolderKind {
    empty,      ///< No files.
    dvd_video,  ///< A VIDEO_TS folder with IFO and VOB files.
    dvd_audio,  ///< An AUDIO_TS folder with AOB files.
    bluray,     ///< BDMV and CERTIFICATE folders.
    cd_image,   ///< A CUE sheet with its files.
    audio,      ///< Audio files only.
    video,      ///< Video files, with other files or not.
    data,       ///< Other files.
};

/// Gives the name of a kind for people, for example "DVD-Video".
[[nodiscard]] const char* folder_kind_name(FolderKind kind) noexcept;

/// A task that agrees with a folder.
enum class FolderOffer {
    burn,          ///< Burn the folder as it is, with the file systems of its kind.
    image,         ///< Make an image file (.iso or .udf) with the file systems of its kind.
    data_project,  ///< Open the folder as a project on Create › Data disc.
    open_cue,      ///< Open the CUE sheet on Burn › Disc or floppy.
    usb,           ///< Make an ISO and write it to a USB drive.
};

/// Gives the label of an offer for a button, for example "Burn as it is".
[[nodiscard]] const char* folder_offer_label(FolderOffer offer) noexcept;

/// The result of a check of a title set or of the video manager of a VIDEO_TS folder.
struct VideoTsCheck {
    std::string name;     ///< The IFO file, for example "VTS_01_0.IFO".
    std::string problem;  ///< Why the IFO and the files do not agree. Empty when they agree.
};

/// What scan_folder() found.
struct FolderScan {
    std::filesystem::path folder;        ///< The folder.
    FolderKind kind{FolderKind::empty};  ///< What the folder holds.
    usize files{0};                      ///< The files in the folder and below it.
    u64 bytes{0};                        ///< Their bytes.
    usize audio_files{0};                ///< The audio files (FLAC, WAV, MP3, AAC, ALAC, Ogg, Opus, AIFF, DSF, DFF).
    usize video_files{0};                ///< The video files (MP4, MKV, MPG, AVI, MOV, WMV, M2TS and others).
    std::vector<std::filesystem::path> cue_sheets;  ///< The CUE sheets, sorted.
    std::vector<VideoTsCheck> video_ts;             ///< The checks of a VIDEO_TS folder, in the order of the files.
    std::vector<std::string> notes;                 ///< Facts and problems for the user.
    std::vector<FolderOffer> offers;                ///< The tasks that agree with the folder, the best first.

    /// Tells if each check of a VIDEO_TS folder found no problem.
    [[nodiscard]] bool video_ts_ok() const noexcept;
};

/// Examines a folder and the folders below it. The disc structures are found at the top of the folder (VIDEO_TS,
/// AUDIO_TS, BDMV and CERTIFICATE), or when the folder itself is VIDEO_TS, AUDIO_TS or BDMV. It fails with not_found
/// for a folder that does not exist and with io when a folder cannot be read.
[[nodiscard]] Result<FolderScan> scan_folder(const std::filesystem::path& folder);

/// Checks the IFO files of a VIDEO_TS folder against the VOB and BUP files: the IFO size, the BUP size, the menu VOB
/// and the title VOBs of each title set must agree with the sector values of the IFO tables (DVD-Video
/// specification: VMGI_MAT and VTSI_MAT). It fails with not_found when the folder has no VIDEO_TS.IFO.
[[nodiscard]] Result<std::vector<VideoTsCheck>> check_video_ts(const std::filesystem::path& video_ts);

/// Gives the build settings that agree with the kind: UDF 1.02 with ISO 9660 for DVD-Video and DVD-Audio (as players
/// need), UDF 2.50 alone for Blu-ray, and ISO 9660, Joliet and UDF for other files. The source is the folder, and the
/// label is the folder name in upper case (DVD and Blu-ray) or as it is.
[[nodiscard]] DataBuildSettings folder_build_settings(const FolderScan& scan);

}  // namespace dc::dub
