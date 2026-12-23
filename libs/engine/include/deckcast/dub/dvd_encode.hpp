// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The encode of a DVD project (roadmap milestone 7, step 5). Each title of the project becomes one MPEG-2 program
/// stream file (TITLE_01.mpg, TITLE_02.mpg, ...) in a folder, with the encode of dc_media (encode_dvd_title). The
/// project gives the TV system, the picture shape and the parts of each title. A relative file path in the project is
/// read from the base folder (the folder of the project file). With an automatic video rate, the plan gets the
/// length of all titles and chooses the highest rate that fits the disc size of the project.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/dvd/project.hpp>
#include <deckcast/media/dvd_video.hpp>

#include <atomic>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace dc::dub {

/// The settings of a project encode.
struct DvdEncodeOptions {
    u32 video_kbps{0};    ///< The video rate in kbit/s (1000 to 9000), or 0 to choose the rate that fits the disc.
    u32 audio_kbps{192};  ///< The AC-3 rate in kbit/s.
};

/// The space for the menus and the file system that the automatic rate keeps free: 5 % of the disc.
inline constexpr double kDvdSpaceReserve = 0.05;

/// The lowest video rate that the automatic rate chooses, in kbit/s.
inline constexpr u32 kDvdMinVideoKbps = 1000;
/// The highest video rate that the automatic rate chooses, in kbit/s.
inline constexpr u32 kDvdMaxVideoKbps = 8000;

/// One title in an encode plan.
struct DvdTitlePlan {
    u64 title{0};                  ///< The id of the title in the project.
    std::string name;              ///< The name of the title.
    std::filesystem::path file;    ///< The output file.
    media::DvdTitleSource source;  ///< The parts, with full paths.
    s64 duration{0};               ///< The expected length in ticks (0 when a video does not give its length).
};

/// What an encode does: the format and one file for each title.
struct DvdEncodePlan {
    media::DvdVideoFormat format;      ///< The format of all titles.
    std::vector<DvdTitlePlan> titles;  ///< The titles in project order.
    s64 duration{0};                   ///< The expected length of all titles in ticks.
};

/// The result of the encode of one title.
struct DvdTitleOutput {
    u64 title{0};                   ///< The id of the title in the project.
    std::filesystem::path file;     ///< The written file.
    media::DvdEncodeReport report;  ///< The frames, the length and the clip starts.
};

/// The progress of a project encode.
struct DvdProjectProgress {
    usize title{0};   ///< The index of the title that is encoded.
    usize titles{0};  ///< The number of titles.
    s64 done{0};      ///< The ticks done in all titles.
    s64 total{0};     ///< The expected ticks of all titles (0 when not known).
};

/// Gets the progress of a project encode.
using DvdProjectProgressFn = std::function<void(const DvdProjectProgress&)>;

/// Gives the path of a file of the project: the path as it is when it is absolute or empty, else the path in the
/// base folder.
[[nodiscard]] std::filesystem::path dvd_full_path(const std::string& path, const std::filesystem::path& base);

/// Gives the name of the output file of the title at an index (from 0): "TITLE_01.mpg".
[[nodiscard]] std::string dvd_title_file_name(usize index);

/// Gives the encode format of a project: its TV system and its picture shape, and the rates of the options.
[[nodiscard]] media::DvdVideoFormat dvd_video_format(const dvd::Project& project, const DvdEncodeOptions& options);

/// Gives the parts of a title for the encode. A relative path is read from the base folder.
[[nodiscard]] media::DvdTitleSource dvd_title_source(const dvd::Title& title, const std::filesystem::path& base);

/// Gives the expected length of a title in ticks. It reads the length of each whole video clip; a video that does not
/// give its length counts as 0.
[[nodiscard]] Result<s64> dvd_title_length(const media::DvdTitleSource& source);

/// Gives the video rate in kbit/s that puts a length of ticks on a disc, with kDvdSpaceReserve free and the audio
/// rate added. The rate is kept between kDvdMinVideoKbps and kDvdMaxVideoKbps.
[[nodiscard]] u32 fit_video_kbps(s64 duration, dvd::DiscSize disc, u32 audio_kbps) noexcept;

/// Makes the plan of an encode. It reads the length of each video clip. It fails when the project has no titles, a
/// title has no parts, or a video cannot be read.
[[nodiscard]] Result<DvdEncodePlan> plan_dvd_encode(const dvd::Project& project, const std::filesystem::path& base,
                                                    const std::filesystem::path& folder,
                                                    const DvdEncodeOptions& options);

/// Encodes all titles of a plan into its folder (made when it does not exist). cancel stops the encode with
/// ErrorCode::conflict.
[[nodiscard]] Result<std::vector<DvdTitleOutput>> encode_dvd_plan(const DvdEncodePlan& plan,
                                                                  const DvdProjectProgressFn& progress = {},
                                                                  const std::atomic<bool>* cancel = nullptr);

}  // namespace dc::dub
