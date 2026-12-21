// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The authoring of a DVD project into a VIDEO_TS folder (roadmap milestone 7, step 6). The steps are:
///
/// 1. paint_dvd_pages() paints each page of each menu into a picture with a DvdPagePainter. The window and the
///    command-line program use the painter of dub_render (text, pictures and buttons). PlainPagePainter is the
///    painter of the engine: backgrounds, pictures and button frames, with no text.
/// 2. author_dvd_project() encodes each title (encode_dvd_plan()) and each menu page into MPEG-2 program streams in a
///    work folder. A menu page is a still picture, or a background video that loops under the see-through page
///    (step 9), with the music or silence, for the play length of the menu (dvd_menu_play_length()).
/// 3. dc_dvd (author_video_ts()) writes VIDEO_TS and AUDIO_TS from the streams: the IFO, VOB and BUP files, the
///    button highlights and the chapters.
///
/// The paint is apart from the encode, so that a painter that must run on the UI thread (the fonts of dc_ui) paints
/// first and the long encode runs on a worker thread.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/dub/dvd_encode.hpp>
#include <deckcast/dvd/project.hpp>
#include <deckcast/media/dvd_video.hpp>

#include <atomic>
#include <filesystem>
#include <functional>
#include <vector>

namespace dc::dub {

/// Paints the pages of DVD menus. A page picture has square pixels and the shape of the TV picture (see
/// dvd_page_size()). The encode scales it into the 720-pixel DVD frame.
class DvdPagePainter {
public:
    /// Frees the painter.
    virtual ~DvdPagePainter() = default;
    /// Paints one page of a menu. Where the menu has no background, the page is the grey level of matte().
    [[nodiscard]] virtual Result<media::RgbFrame> paint(const dvd::Project& project, const dvd::Menu& menu,
                                                        u32 page) = 0;
    /// Paints the page without its background twice, on black and on white, and gives the see-through page that goes
    /// over a background video (media::overlay_from_mattes()).
    [[nodiscard]] Result<media::RgbaFrame> paint_overlay(const dvd::Project& project, const dvd::Menu& menu, u32 page);

protected:
    /// Makes the painter.
    DvdPagePainter() = default;
    /// Copies the painter.
    DvdPagePainter(const DvdPagePainter&) = default;
    /// Copies the painter.
    DvdPagePainter& operator=(const DvdPagePainter&) = default;
    /// Gives the grey level of the page where the menu has no background: 0 (black) unless paint_overlay() runs.
    [[nodiscard]] u8 matte() const noexcept { return matte_; }

private:
    u8 matte_{0};  ///< The grey level under the page.
};

/// The painter of the engine, with no text: the background picture of the menu (black when there is none), the
/// picture items, and a light frame for each button. A relative path is read from the base folder.
class PlainPagePainter final : public DvdPagePainter {
public:
    /// Makes a painter that reads relative paths from a base folder.
    explicit PlainPagePainter(std::filesystem::path base) : base_(std::move(base)) {}
    /// Paints the background, the pictures and the button frames.
    [[nodiscard]] Result<media::RgbFrame> paint(const dvd::Project& project, const dvd::Menu& menu, u32 page) override;

private:
    std::filesystem::path base_;  ///< The folder of relative paths.
};

/// The size of a page picture with square pixels: 640 × 480 or 854 × 480 (NTSC), 768 × 576 or 1024 × 576 (PAL).
struct DvdPageSize {
    u32 width{0};   ///< The width in pixels.
    u32 height{0};  ///< The height in pixels.
};

/// Gives the size of a page picture for the TV system and the picture shape of a project.
[[nodiscard]] DvdPageSize dvd_page_size(const dvd::Project& project) noexcept;

/// The picture of one menu page.
struct DvdPageFrame {
    u64 menu{0};               ///< The id of the menu.
    u32 page{0};               ///< The page, from 0.
    media::RgbFrame frame;     ///< The picture.
    media::RgbaFrame overlay;  ///< The see-through page over the background video, or empty for a still background.
};

/// Tells if a background file is a video (by its extension), so that the menu moves.
[[nodiscard]] bool dvd_is_video_file(const std::string& path);

/// Paints each page of each menu, in project order. A menu with a background video also gets the see-through page.
[[nodiscard]] Result<std::vector<DvdPageFrame>> paint_dvd_pages(const dvd::Project& project, DvdPagePainter& painter);

/// Gives the length of the video of a menu: its length, or 0.5 s when it has none.
[[nodiscard]] s64 dvd_menu_length(const dvd::Menu& menu) noexcept;

/// Gives the length that a menu plays: its length, else the longer of the background video and the music ("Auto
/// calculate"), else 0.5 s. Relative paths are read from the base folder. Fails when a file cannot be read.
[[nodiscard]] Result<s64> dvd_menu_play_length(const dvd::Menu& menu, const std::filesystem::path& base);

/// Encodes a still picture with silence for a length of ticks (at least one frame) into a program stream.
[[nodiscard]] Result<void> encode_dvd_still(const media::RgbFrame& frame, s64 length, const std::filesystem::path& file,
                                            const media::DvdVideoFormat& format);

/// The settings of an authoring.
struct DvdAuthorOptions {
    DvdEncodeOptions encode;   ///< The rates of the encode.
    bool keep_streams{false};  ///< Keep the work folder with the encoded streams.
};

/// What an authoring does now.
enum class DvdAuthorStage {
    titles,     ///< It encodes the titles.
    menus,      ///< It encodes the menu pages.
    authoring,  ///< It writes the VIDEO_TS files.
};

/// The progress of an authoring.
struct DvdAuthorProgress {
    DvdAuthorStage stage{DvdAuthorStage::titles};  ///< The stage.
    u64 done{0};                                   ///< The work done in the stage (ticks, pages or sectors).
    u64 total{0};                                  ///< The work of the stage (0 when not known).
};

/// Gets the progress of an authoring.
using DvdAuthorProgressFn = std::function<void(const DvdAuthorProgress&)>;

/// The result of an authoring.
struct DvdAuthorReport {
    std::vector<std::filesystem::path> files;  ///< The files of VIDEO_TS, in disc order.
    u64 sectors{0};                            ///< The 2048-byte sectors of the files.
    usize titles{0};                           ///< The titles encoded.
    usize menu_pages{0};                       ///< The menu pages encoded.
    u32 video_kbps{0};                         ///< The video rate of the titles.
    std::filesystem::path streams;             ///< The work folder of the streams (removed unless kept).
};

/// Gives the name of the work folder of the streams in the output folder: "DUB_STREAMS".
[[nodiscard]] const char* dvd_streams_folder_name() noexcept;

/// Encodes the titles and the menu pages of a project and writes VIDEO_TS and AUDIO_TS into a folder. pages must
/// have a picture for each page of each menu (from paint_dvd_pages()). It fails when the rules check of the project
/// finds an error, when a page picture is missing, or when an encode or a write fails. cancel stops it with
/// ErrorCode::conflict.
[[nodiscard]] Result<DvdAuthorReport> author_dvd_project(const dvd::Project& project, const std::filesystem::path& base,
                                                         const std::filesystem::path& folder,
                                                         const std::vector<DvdPageFrame>& pages,
                                                         const DvdAuthorOptions& options = {},
                                                         const DvdAuthorProgressFn& progress = {},
                                                         const std::atomic<bool>* cancel = nullptr);

}  // namespace dc::dub
