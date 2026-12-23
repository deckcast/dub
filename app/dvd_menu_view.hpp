// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The menu canvas of the pages Create › DVD-Video menus and Create › Video CD (roadmap milestones 7 and 9). In edit
/// mode the view shows one page of a menu in the frame of the TV picture (4:3 or 16:9) with the title and action safe
/// areas. The pointer selects the top item, drags it, and drags the corner handle to change its size. The arrow keys
/// move the selected item by one pixel of the 720-pixel frame. In preview mode the view shows what a player shows
/// (MenuPreview): the page of the shown menu, with the highlight of the selected button in its colour set on a DVD, or
/// the shown title. The keys go to the player, the pointer selects and presses buttons, and a tick moves the time of
/// the player on.

#include <deckcast/base/types.hpp>
#include <deckcast/dub/menu_render.hpp>
#include <deckcast/dvd/project.hpp>
#include <deckcast/ui/ui.hpp>

#include "dvd_video_frames.hpp"
#include "menu_preview.hpp"

#include <functional>
#include <utility>

namespace dc::dub::app {

/// Gives the TV frame in the bounds of the view: the largest rectangle with the shape of the aspect (4:3 or 16:9),
/// in the middle of the bounds.
[[nodiscard]] ui::Rect dvd_frame_rect(const ui::Rect& bounds, dvd::Aspect aspect) noexcept;

/// Gives the id of the top item of a page at a point of the frame (0 to 1 on each axis), or 0. Buttons only when
/// buttons_only is true.
[[nodiscard]] u64 dvd_item_at(const dvd::MenuPage& page, f64 x, f64 y, bool buttons_only = false) noexcept;

/// The menu canvas.
class DvdMenuView : public ui::Widget {
public:
    /// The size of the corner handle of the selected item, in pixels.
    static constexpr f32 handle_size = 10.0f;
    /// The smallest width and height of an item, in frame units.
    static constexpr f64 min_item_size = 0.02;

    /// Makes an empty view. set_project() gives it a project.
    DvdMenuView() = default;

    /// Sets the project to show and edit, or nullptr. The project must live longer than the view, or until the next
    /// call. The view shows the first page of the first menu.
    void set_project(dvd::Project* project);
    /// Shows a page of a menu. The selection is cleared.
    void show_page(u64 menu, u32 page);
    /// Gives the shown menu, or 0.
    [[nodiscard]] u64 menu() const noexcept { return menu_; }
    /// Gives the shown page.
    [[nodiscard]] u32 page() const noexcept { return page_; }

    /// Selects an item of the shown page, or 0 for none.
    void select(u64 item);
    /// Gives the selected item, or 0.
    [[nodiscard]] u64 selected() const noexcept { return selected_; }

    /// Draws the pictures and the background from a cache (the first frame of a background video), or boxes with the
    /// file names with nullptr. The cache must live longer than the view or the next call.
    void set_pictures(PictureCache* pictures) noexcept { pictures_ = pictures; }

    /// Plays the background video and the moving buttons with the frames of a reader, or shows their first frames
    /// with nullptr. In edit mode the videos follow the clock of the window, in the preview the time of the menu. The
    /// reader must live longer than the view or the next call.
    void set_video_frames(DvdVideoFrames* frames) noexcept { frames_ = frames; }

    /// Starts the preview with a player, or stops it with nullptr. The view must show the project of the player, which
    /// must live longer than the preview.
    void set_preview(MenuPreview* player);
    /// Tells if the view shows the preview.
    [[nodiscard]] bool previewing() const noexcept { return player_ != nullptr; }

    /// Sets the function to call after the view moved or resized an item.
    void on_edit(std::function<void()> fn) { on_edit_ = std::move(fn); }
    /// Sets the function to call when the selection changes.
    void on_select(std::function<void()> fn) { on_select_ = std::move(fn); }
    /// Sets the function to call for Delete in edit mode.
    void on_delete(std::function<void()> fn) { on_delete_ = std::move(fn); }
    /// Sets the function to call when the preview shows another part (a menu, a page or a title).
    void on_preview_change(std::function<void()> fn) { on_preview_change_ = std::move(fn); }

    /// Moves the time of the preview on by a number of ticks (90 kHz), as a tick of the window does.
    void advance_preview(s64 ticks);

    /// The view takes the keyboard focus.
    [[nodiscard]] bool focusable() const noexcept override { return true; }
    /// The view is a picture of the menu.
    [[nodiscard]] ui::Role role() const noexcept override { return ui::Role::image; }
    /// Names the shown menu page or title.
    [[nodiscard]] std::string accessible_name() const override;

protected:
    /// Takes the space that the layout gives.
    [[nodiscard]] ui::Size measure_content(ui::Context& ctx, ui::Size available) override;
    /// Draws the frame, the items, the safe areas and the selection, or the preview.
    void paint(ui::Painter& painter, ui::Context& ctx) const override;
    /// Selects, drags and resizes items, or selects and presses buttons in the preview.
    bool on_pointer(ui::Context& ctx, const ui::PointerEvent& event) override;
    /// Moves the selected item or deletes it, or drives the player in the preview.
    bool on_key(ui::Context& ctx, const ui::KeyEvent& event) override;
    /// Moves the time of the preview on with the clock of the window.
    bool on_tick(ui::Context& ctx) override;

private:
    /// What a pointer drag does.
    enum class Drag {
        none,    ///< Nothing.
        move,    ///< Moves the selected item.
        resize,  ///< Moves the bottom-right corner of the selected item.
    };

    /// Gives the shown page, or nullptr.
    [[nodiscard]] dvd::MenuPage* shown_page() const noexcept;
    /// Gives the item of the shown page with the id, or nullptr.
    [[nodiscard]] dvd::MenuItem* find(u64 id) const noexcept;
    /// Converts a point of the window to the frame (0 to 1).
    [[nodiscard]] std::pair<f64, f64> to_frame(ui::Point p) const noexcept;
    /// Converts a rectangle of the frame to the window.
    [[nodiscard]] ui::Rect to_window(const dvd::Rect& r) const noexcept;
    /// Draws the items of a page. In the preview, highlight is the selected button and activated tells its state.
    void paint_page(ui::Painter& p, ui::Context& ctx, const dvd::Menu& menu, const dvd::MenuPage& page, u64 highlight,
                    bool activated) const;
    /// Draws the shown title of the preview.
    void paint_title(ui::Painter& p, ui::Context& ctx) const;
    /// Tells if the shown page moves: its menu has a background video, or an item has a video.
    [[nodiscard]] bool page_moves() const;
    /// Follows the state of the player: shows its menu and page, and calls the preview function after a change.
    void sync_preview();

    dvd::Project* project_{nullptr};
    MenuPreview* player_{nullptr};
    PictureCache* pictures_{nullptr};
    DvdVideoFrames* frames_{nullptr};
    u64 menu_{0};
    u32 page_{0};
    u64 selected_{0};
    Drag drag_{Drag::none};
    f64 grab_x_{0};
    f64 grab_y_{0};
    dvd::Rect grab_rect_;
    f64 last_tick_{-1.0};
    dvd::PlayerState shown_state_;
    std::function<void()> on_edit_;
    std::function<void()> on_select_;
    std::function<void()> on_delete_;
    std::function<void()> on_preview_change_;
};

}  // namespace dc::dub::app
