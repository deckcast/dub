// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The maker of a Video CD or a Super Video CD image from a project (roadmap milestone 9, step 6). The steps are:
///
/// 1. Draw the menu pages with paint_dvd_pages() from numbered_vcd_menus(), on the UI thread when the painter needs it.
/// 2. make_vcd_image() encodes each title into an MPEG program stream. A title that is one MPEG file which already
///    agrees with the format is not encoded again. A menu page becomes a still, or a short clip when it has a video or
///    music.
/// 3. Core (vcd::DiscWriter) writes the BIN file and the CUE sheet. A Video CD also gets the CD-i player with its play
///    index (vcd_cdi.hpp), and the files of VcdSettings::files go on the data track.
///
/// "Write disc" writes the image to a CD.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/dub/dvd_author.hpp>
#include <deckcast/dub/vcd_cdi.hpp>
#include <deckcast/dub/vcd_project.hpp>
#include <deckcast/media/dvd_video.hpp>
#include <deckcast/vcd/writer.hpp>

#include <atomic>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace dc::dub {

/// The painter of a program without fonts: the page of PlainPagePainter with the number of each button in large digits,
/// because the viewer of a Video CD must see the numbers. Use it with the pages of numbered_vcd_menus().
class NumberPagePainter final : public DvdPagePainter {
public:
    /// Makes a painter that reads relative paths from a base folder.
    explicit NumberPagePainter(std::filesystem::path base) : plain_(std::move(base)) {}
    /// Paints the plain page, then the numbers.
    [[nodiscard]] Result<media::RgbFrame> paint(const dvd::Project& project, const dvd::Menu& menu, u32 page) override;

private:
    PlainPagePainter plain_;  ///< The painter of the page without the numbers.
};

/// A file of the user for the data track.
struct VcdExtraFile {
    std::string path;            ///< The path on the disc, for example "/EXTRAS/README.TXT".
    std::filesystem::path file;  ///< The file on the computer.
};

/// Gives the files of a folder and of its folders for the data track, with the names of the folder. An ISO 9660 name
/// has capital letters, digits and "_" only, so the disc writer changes the other characters.
[[nodiscard]] Result<std::vector<VcdExtraFile>> list_vcd_extra_files(const std::filesystem::path& folder);

/// The settings of a make.
struct VcdImageOptions {
    std::filesystem::path bin;  ///< The BIN file. The CUE sheet gets the same name.
    bool overwrite{false};      ///< Replace the files when they exist.
    bool keep_streams{false};   ///< Keep the work folder with the encoded streams.
};

/// What a make does now.
enum class VcdImageStage : u8 {
    titles,   ///< It encodes the titles.
    menus,    ///< It encodes the menu pages.
    reading,  ///< It reads the streams and places them on the disc.
    writing,  ///< It writes the image.
};

/// The progress of a make.
struct VcdImageProgress {
    VcdImageStage stage{VcdImageStage::titles};  ///< The stage.
    u64 done{0};                                 ///< The work done in the stage.
    u64 total{0};                                ///< The work of the stage (0 when not known).
};

/// Gets the progress of a make.
using VcdImageProgressFn = std::function<void(const VcdImageProgress&)>;

/// The result of a make.
struct VcdImageReport {
    std::filesystem::path bin;          ///< The BIN file.
    std::filesystem::path cue;          ///< The CUE sheet.
    u32 sectors{0};                     ///< The sectors of the disc. 75 sectors are one second.
    usize encoded{0};                   ///< The titles that were encoded.
    usize copied{0};                    ///< The titles that already agreed with the format.
    usize menu_pages{0};                ///< The menu pages.
    bool cdi_player{false};             ///< The disc has the CD-i player.
    std::vector<std::string> warnings;  ///< The warnings, one sentence each.
    std::filesystem::path streams;      ///< The work folder (removed unless kept).
};

/// Gives the encode format of a project.
[[nodiscard]] media::DvdVideoFormat vcd_video_format(const VcdProject& project) noexcept;

/// Tells why a title must be encoded, or gives an empty text when its file can go on the disc as it is: the title is
/// one whole MPEG file without music, and the file agrees with the format and the TV system of the project.
[[nodiscard]] std::string vcd_encode_reason(const VcdProject& project, const dvd::Title& title,
                                            const std::filesystem::path& base,
                                            const std::atomic<bool>* cancel = nullptr);

/// Gives the plan of the CD-i player for the disc of a project. The places of the entries come from the tracks and the
/// segments of the disc writer; without them, all items start at their first sector.
[[nodiscard]] VcdCdiPlan vcd_cdi_plan(const VcdProject& project, const VcdDiscPlan& plan,
                                      const vcd::DiscWriter* writer = nullptr);

/// Makes the disc image. pages must have a picture for each page of each menu. Relative paths of the project are read
/// from the base folder. It fails when the check of the project finds an error, when a file exists (unless overwrite is
/// set), or when an encode or a write fails. cancel stops it with ErrorCode::conflict.
[[nodiscard]] Result<VcdImageReport> make_vcd_image(const VcdProject& project, const std::filesystem::path& base,
                                                    const std::vector<DvdPageFrame>& pages,
                                                    const VcdImageOptions& options,
                                                    const VcdImageProgressFn& progress = {},
                                                    const std::atomic<bool>* cancel = nullptr);

}  // namespace dc::dub
