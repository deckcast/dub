// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The drawing of DVD menu pages with dc_ui (roadmap milestone 7, step 6). paint_dvd_page() draws the items of a page
/// into a frame rectangle: pictures, text in its style and button labels. The menu editor of the window draws its
/// canvas with it, and SurfacePagePainter draws the page pictures of the disc with it into a dc_ui SoftwareSurface.
/// One function draws both, so that the disc shows what the editor shows.

#include <deckcast/base/types.hpp>
#include <deckcast/dub/dvd_author.hpp>
#include <deckcast/dvd/project.hpp>
#include <deckcast/ui/font.hpp>
#include <deckcast/ui/image.hpp>
#include <deckcast/ui/painter.hpp>

#include <filesystem>
#include <map>
#include <memory>
#include <string>

namespace dc::dub {

/// Loads the pictures of a project once (any format that dc_media reads). A relative path is read from the base
/// folder.
class PictureCache {
public:
    /// Makes a cache that reads relative paths from a base folder.
    explicit PictureCache(std::filesystem::path base) : base_(std::move(base)) {}
    /// Gives the picture of a path, or nullptr when it cannot be read. The cache keeps the result.
    [[nodiscard]] std::shared_ptr<const ui::Image> get(const std::string& path);
    /// Gives the message of the last picture that could not be read, or an empty text.
    [[nodiscard]] const std::string& last_error() const noexcept { return last_error_; }

private:
    std::filesystem::path base_;                                        ///< The folder of relative paths.
    std::map<std::string, std::shared_ptr<const ui::Image>> pictures_;  ///< The loaded pictures (nullptr: failed).
    std::string last_error_;                                            ///< The last read error.
};

/// How paint_dvd_page() draws a page.
struct PagePaintStyle {
    bool edit_marks{false};           ///< Draw a dashed frame round each button (the editor).
    bool highlights{false};           ///< Draw the colour sets of the buttons (the preview).
    u64 highlight{0};                 ///< The selected button, for highlights.
    bool activated{false};            ///< The selected button is pressed, for highlights.
    PictureCache* pictures{nullptr};  ///< Draw the pictures and the background, or nullptr for boxes with names.
    bool videos{true};                ///< Draw the video pictures. The painters of the disc leave them out.
    std::shared_ptr<const ui::Image> background_frame;  ///< The frame of the background video now, or nullptr.
    std::map<u64, std::shared_ptr<const ui::Image>> item_frames;  ///< The frame now of each item video, by item id.
};

/// Draws the background and the items of a page in a frame rectangle: the pictures, the button pictures under their
/// labels, and the text. A video shows its frame of item_frames (or background_frame), else its first frame from the
/// picture cache. Without a picture cache, a picture is a framed box with its file name.
void paint_dvd_page(ui::Painter& painter, ui::Font& font, const ui::Rect& frame, const dvd::Project& project,
                    const dvd::Menu& menu, const dvd::MenuPage& page, const PagePaintStyle& style);

/// The painter of the disc: draws each page with paint_dvd_page() into a SoftwareSurface, with the pictures and the
/// built-in font of dc_ui. Use it on one thread only (the fonts of dc_ui are not thread-safe).
class SurfacePagePainter final : public DvdPagePainter {
public:
    /// Makes a painter that reads relative paths from a base folder.
    explicit SurfacePagePainter(std::filesystem::path base);
    /// Draws a page and converts it to RGB. It fails when a picture cannot be read.
    [[nodiscard]] Result<media::RgbFrame> paint(const dvd::Project& project, const dvd::Menu& menu, u32 page) override;

private:
    PictureCache pictures_;           ///< The pictures of the project.
    std::shared_ptr<ui::Font> font_;  ///< The built-in font.
};

}  // namespace dc::dub
