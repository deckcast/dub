// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The DVD-Audio disc of Dub (roadmap milestone 8, step 7). make_dvd_audio() decodes audio files with FFmpeg into the
/// format of each group (with TPDF dither to 16 or 24 bits), writes the AUDIO_TS folder with the writer of core
/// (write_audio_ts()), and can build a disc image: ISO 9660 and UDF 1.02, the files of AUDIO_TS one after the other in
/// the order of the writer, and an empty VIDEO_TS folder. The image writes AUDIO_PP.IFO again with the absolute sectors
/// of its place on the disc. The disc has LPCM audio only: no menu, no still pictures, no MLP and no CPPM.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/dvd/audio_ts.hpp>
#include <deckcast/dvd/project.hpp>

#include <atomic>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace dc::dub {

/// One track of a DVD-Audio group: an audio file and its title.
struct DvdAudioSource {
    std::filesystem::path file;  ///< The audio file (any format that FFmpeg decodes).
    std::string title;           ///< The title, for the report (the AUDIO_TS files hold no text).
};

/// One group of the disc: the format and the tracks, which play without gaps.
struct DvdAudioGroupInput {
    dvd::DvdAudioFormat format;          ///< The format of all tracks of the group.
    std::vector<DvdAudioSource> tracks;  ///< The tracks, in order.
};

/// The choices of a DVD-Audio job.
struct DvdAudioSettings {
    std::filesystem::path output_dir;          ///< The folder that gets AUDIO_TS and an empty VIDEO_TS.
    std::optional<std::filesystem::path> iso;  ///< Also an image of the disc.
    std::string label;                         ///< The volume label (see dvd_volume_label()).
    bool overwrite{false};                     ///< Replace an AUDIO_TS folder or an image that exists.
};

/// What a DVD-Audio job did.
struct DvdAudioReport {
    std::filesystem::path audio_ts;            ///< The AUDIO_TS folder.
    dvd::AudioTsReport folder;                 ///< The files and the tracks of the folder.
    u64 clipped{0};                            ///< The samples that the dither clipped.
    std::optional<std::filesystem::path> iso;  ///< The image, when the settings ask for one.
    u64 iso_sectors{0};                        ///< The sectors of the image.
    u64 first_sector{0};                       ///< The sector of AUDIO_PP.IFO in the image (and in the folder copy).
};

/// Gives the format that suits a file: its own sample rate when DVD-Audio has it (else 48 kHz, or 44.1 kHz for a rate
/// of the 44.1 kHz family), 24 bits, and 1 channel for a mono file, else 2.
[[nodiscard]] Result<dvd::DvdAudioFormat> suggest_dvd_audio_format(const std::filesystem::path& file);

/// Makes a DVD-Audio disc: each group becomes one title of gapless tracks. FFmpeg decodes each file two times: first
/// to count its samples, then to write them. It fails with invalid_argument when the groups break the limits of the
/// writer (1 to 9 groups, 1 to 99 tracks, 99 in all, a valid format) or when the image is larger than a single-layer
/// DVD, with conflict when AUDIO_TS or the image exists (unless overwrite) or for a cancel, and with the errors of
/// the decoder and the files. progress gets the part done (0 to 1).
[[nodiscard]] Result<DvdAudioReport> make_dvd_audio(const std::vector<DvdAudioGroupInput>& groups,
                                                    const DvdAudioSettings& settings,
                                                    const std::function<void(f64)>& progress = {},
                                                    const std::atomic<bool>* cancel = nullptr);

}  // namespace dc::dub
