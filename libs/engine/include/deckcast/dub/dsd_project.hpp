// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// DSD mastering in Dub (milestone 8, step 5): an SACD album project of core `dc_sacd` with the audio files of Dub.
/// This file adds what core leaves to the program: the probe and the read of PCM files (through `dc_media`), clips
/// from files, the rules check with these probes, and the render of an area to a DSDIFF Edited Master (the DSD of the
/// area with its track and index markers and its text).

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/sacd/check.hpp>
#include <deckcast/sacd/project.hpp>
#include <deckcast/sacd/render.hpp>

#include <atomic>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace dc::dub {

/// The file name extension of an SACD album project of Dub.
inline constexpr const char* kDsdProjectExtension = ".dubsacd";

/// Probes an audio file: DSF and DSDIFF files from their headers, other files (WAV, FLAC and so on) through FFmpeg.
/// It gives no value when the file cannot be opened.
[[nodiscard]] std::optional<sacd::AudioProbe> probe_dsd_audio(const std::string& file);

/// Gives the PCM rate that a file of a rate goes through PCM to DSD at: the rate when it is 1, 2, 4 or 8 times 44100,
/// else 88200 (up to 96 kHz) or 176400 (above 96 kHz).
[[nodiscard]] u32 dsd_pcm_rate(u32 file_rate) noexcept;

/// Gives a reader of PCM files through FFmpeg, at the rate of dsd_pcm_rate().
[[nodiscard]] sacd::PcmReadFn dsd_pcm_reader();

/// Gives a reader of clips: read_clip() of core with dsd_pcm_reader().
[[nodiscard]] sacd::ClipReadFn dsd_clip_reader();

/// Adds audio files to the end of an area, one clip and one track for each file, with the length of the file. The
/// title of a track is the file name without its extension. It fails, and changes nothing, when a file cannot be
/// opened or has no length.
[[nodiscard]] Result<void> add_dsd_files(sacd::Project& project, sacd::Area& area,
                                         const std::vector<std::filesystem::path>& files);

/// Checks a project with the probe of Dub.
[[nodiscard]] std::vector<sacd::Issue> check_dsd_project(const sacd::Project& project, sacd::CheckOptions options = {});

/// Finds a disc by its number, or gives nullptr.
[[nodiscard]] sacd::Disc* find_dsd_disc(sacd::Project& project, u16 number) noexcept;

/// Gives the area of a disc: the multi-channel area when multichannel is true, else the stereo area. It gives
/// nullptr when the disc does not have it.
[[nodiscard]] sacd::Area* dsd_area(sacd::Disc& disc, bool multichannel) noexcept;

/// Makes the DSDIFF metadata of an Edited Master for an area: a track start marker for each track (with the title of
/// the first text channel), an index marker for each index point, the album title and performer, and a master ID
/// from the catalog number, the disc number and the area.
[[nodiscard]] formats::DsdiffMetadata dsd_master_metadata(const sacd::Project& project, const sacd::Disc& disc,
                                                          const sacd::Area& area);

/// The choices of a DSDIFF Edited Master.
struct DsdMasterOptions {
    bool dst{false};  ///< Code the audio with the DST encoder of core (a DST frame for each SACD frame).
};

/// What a master render did.
struct DsdMasterReport {
    sacd::RenderReport render;  ///< The report of the render.
    u64 bytes{0};               ///< The size of the DSDIFF file.
    u64 coded_frames{0};        ///< With DST: the frames that DST made smaller.
    u64 plain_frames{0};        ///< With DST: the frames that stay plain DSD in their DST frame.
};

/// Renders an area to a DSDIFF Edited Master file. It writes "<file>.part" and gives it its name at the end, so a
/// failure or a cancel (ErrorCode::conflict) leaves no file. The project must have no error in the rules check.
[[nodiscard]] Result<DsdMasterReport> write_dsd_master(const sacd::Project& project, const sacd::Disc& disc,
                                                       const sacd::Area& area, const std::filesystem::path& file,
                                                       const sacd::RenderProgressFn& progress = {},
                                                       const std::atomic<bool>* cancel = nullptr);

/// Renders an area to a DSDIFF Edited Master file with options. With dst, the file has DST frames (an FRTE chunk and a
/// DSTF chunk for each SACD frame), as an SACD authoring facility takes them; the frames decode to the same bits as
/// the plain master.
[[nodiscard]] Result<DsdMasterReport> write_dsd_master(const sacd::Project& project, const sacd::Disc& disc,
                                                       const sacd::Area& area, const std::filesystem::path& file,
                                                       const DsdMasterOptions& options,
                                                       const sacd::RenderProgressFn& progress = {},
                                                       const std::atomic<bool>* cancel = nullptr);

}  // namespace dc::dub
