// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#pragma once

/// @file
/// Copy of an SACD image: the tracks of the stereo area or the multi-channel area to DSF, DSDIFF or
/// FLAC files. The reader of the image is dc::fs::read_sacd() in core. Run it on a worker thread.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/dub/disc_jobs.hpp>
#include <deckcast/fs/block_source.hpp>
#include <deckcast/fs/sacd.hpp>

#include <atomic>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace dc::dub {

/// The default pattern of the output file names. See dc::media::expand_output_template().
inline constexpr const char* kSacdNamePattern = "{album_artist}/{album}/{track:2} {title}";

/// The format of the files of an SACD copy.
enum class SacdOutput {
    dsf,     ///< DSF with plain DSD. A DST area is decoded.
    dsdiff,  ///< DSDIFF: plain DSD for a plain area, and the DST frames without a change for a DST area.
    flac,    ///< 24-bit FLAC through DSD to PCM. A DST area is decoded.
};

/// Gives the name of an output format: "dsf", "dsdiff" or "flac".
[[nodiscard]] const char* to_string(SacdOutput output) noexcept;

/// The settings of an SACD copy.
struct SacdCopySettings {
    std::filesystem::path output_dir;            ///< The folder of the output files.
    std::string name_pattern{kSacdNamePattern};  ///< The pattern of each track file, without extension.
    SacdOutput output{SacdOutput::dsf};          ///< The format of the files.
    bool multichannel{false};                    ///< Copy the multi-channel area. False copies the stereo area.
    std::vector<int> tracks;                     ///< The track numbers to copy. Empty copies all tracks.
    u32 pcm_rate{88200};                         ///< The FLAC sample rate: 88200 or 176400.
    int compression_level{-1};                   ///< The FLAC effort. -1 gives the default.
    bool overwrite{false};                       ///< Replace files that exist.
};

/// The result of one track.
struct SacdTrackResult {
    int number{0};                 ///< The track number in the area.
    std::filesystem::path output;  ///< The output file.
    u32 frames{0};                 ///< The SACD frames (1/75 s) of the track.
    u32 missing_frames{0};         ///< Frames that the image does not have. They become DSD silence.
    u32 bad_frames{0};             ///< DST frames that did not decode. They become DSD silence.
};

/// The result of an SACD copy.
struct SacdCopyReport {
    fs::SacdDisc disc;                    ///< The facts of the image.
    bool multichannel{false};             ///< True when the multi-channel area was copied.
    bool dst{false};                      ///< True when the area has DST frames.
    std::vector<SacdTrackResult> tracks;  ///< The copied tracks, in order.
};

/// Gives the album data of an area: the album or disc text, the date, and the title, performer,
/// composer and ISRC of each track. Text that is not Latin stays as the disc has it.
[[nodiscard]] AlbumMetadata sacd_album(const fs::SacdDisc& disc, const fs::SacdArea& area);

/// Copies the tracks of an area of an SACD image to files, one track at a time, with no track in
/// memory. Plain DSD goes to DSF or DSDIFF without a change of the bits. A DST area goes to DSDIFF
/// with its DST frames as they are; for DSF and FLAC, dc::dsp::DstDecoder decodes the frames first.
/// FLAC is 24-bit PCM at pcm_rate through dc::dsp::DsdToPcm (SACD 0 dB is PCM full scale), with the
/// tags of sacd_album(). A DSDIFF file gets the track title and artist (DITI and DIAR) and a track
/// start marker.
///
/// It fails with parse for an image that is not SACD, with not_found when the image has no area of
/// that kind, with invalid_argument for a bad setting or a track that is not in the area, and with
/// conflict when a file exists (unless overwrite is set) or when cancel becomes true. The progress
/// gives the track number and 0 to 1.
[[nodiscard]] Result<SacdCopyReport> copy_sacd(fs::BlockSource& source, const SacdCopySettings& settings,
                                               const std::function<void(int track, f64 progress)>& progress = {},
                                               const std::atomic<bool>* cancel = nullptr);

/// Opens an SACD image file and reads its master TOC, area TOCs and text with dc::fs::read_sacd().
/// It fails like read_sacd(), and with not_found or io when the file does not open.
[[nodiscard]] Result<fs::SacdDisc> read_sacd_file(const std::filesystem::path& image);

/// Opens an SACD image file and copies it with copy_sacd().
[[nodiscard]] Result<SacdCopyReport> copy_sacd_file(const std::filesystem::path& image,
                                                    const SacdCopySettings& settings,
                                                    const std::function<void(int track, f64 progress)>& progress = {},
                                                    const std::atomic<bool>* cancel = nullptr);

}  // namespace dc::dub
