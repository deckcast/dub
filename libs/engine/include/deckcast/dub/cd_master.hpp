// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#pragma once

/// @file
/// An audio CD master from audio files: the mastering chain of core (dc::mastering), then 16-bit WAV
/// files with a CUE sheet and, if asked, a DDP fileset for replication. The 16 bits come from dither or
/// from HDCD encoding; an HDCD master gets a check with the HDCD decoder. Run it on a worker thread:
/// it keeps the album in memory.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/mastering/mastering.hpp>

#include <atomic>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace dc::dub {

/// The settings of a CD master.
struct CdMasterSettings {
    std::vector<std::filesystem::path> inputs;  ///< The audio files, one for each track, in order.
    std::filesystem::path output_dir;           ///< The folder of the WAV files and the CUE sheet.
    std::string album_title;                    ///< The album title. Empty uses the tag of the first file.
    std::string album_artist;                   ///< The album artist. Empty uses the tag of the first file.
    mastering::CdEncoding encoding{mastering::CdEncoding::dither};  ///< Dither or HDCD.
    std::optional<f64> target_lufs{-14.0};  ///< The album loudness, or none to keep the level (only the limiter).
    f64 pause_s{2.0};                       ///< The silence between two tracks, in seconds.
    std::optional<std::filesystem::path> ddp_dir;  ///< Also write a DDP fileset into this folder.
    bool overwrite{false};                         ///< Replace files that exist.
};

/// The result of one track.
struct CdMasterTrack {
    std::filesystem::path input;   ///< The audio file.
    std::filesystem::path output;  ///< The 16-bit WAV file.
    std::string title;             ///< The title from the tags, or the file name.
    std::string artist;            ///< The artist from the tags, or empty.
    f64 seconds{0.0};              ///< The length.
};

/// The result of a CD master.
struct CdMasterReport {
    mastering::MasteringReport mastering;      ///< The loudness, the peaks and, for HDCD, the decoder check.
    std::vector<CdMasterTrack> tracks;         ///< The tracks, in order.
    std::filesystem::path cue;                 ///< The CUE sheet.
    std::optional<std::filesystem::path> ddp;  ///< The DDP folder, when one was written.
    s64 clipped{0};                            ///< Samples that the 16-bit conversion of the DDP clipped. 0 is good.
};

/// Gives the HDCD check of a report in one line, for example "HDCD: 40 codes, peak extension, gain down to -6.0
/// dB, decoder difference -105.2 dBFS RMS, -74.1 dBFS peak, -9.3 LUFS without a decoder". A report without HDCD gives
/// an empty text.
[[nodiscard]] std::string hdcd_check_summary(const mastering::MasteringReport& report);

/// Decodes the files (FFmpeg, to 44.1 kHz stereo), masters them as one album with
/// dc::mastering::master_album(), and writes one 16-bit WAV file for each track ("01 Title.wav")
/// and a CUE sheet ("album.cue") into the output folder. The CUE sheet has the pause before each
/// track as PREGAP. With ddp_dir it also writes a DDP 2.00 fileset with the PQ sheet.
///
/// It fails with invalid_argument when there is no input or for a bad setting, with the error of
/// the decoder for a file that does not decode, with conflict when a file exists (unless overwrite
/// is set) or when cancel becomes true, and with the error of the disc layout for an album that does
/// not fit the Red Book rules (for example a track shorter than 4 s). The progress gives 0 to 1.
[[nodiscard]] Result<CdMasterReport> master_cd(const CdMasterSettings& settings,
                                               const std::function<void(f64)>& progress = {},
                                               const std::atomic<bool>* cancel = nullptr);

}  // namespace dc::dub
