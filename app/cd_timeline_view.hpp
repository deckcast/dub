// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The disc timeline of the Create › Audio CD page. The view shows a ruler in a time format, a lane of track and
/// index markers with the pauses, and the two layers of events with their fades and names. The pointer selects and
/// drags events, trims their edges, and drags markers. The view snaps to sectors, and to the edges of events, the
/// markers and the cursor when snap is on. Each drag is one named step of the undo history of the timeline.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/dub/cd_project.hpp>
#include <deckcast/mastering/timecode.hpp>
#include <deckcast/ui/ui.hpp>

#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace dc::dub::app {

/// The kinds of item that the timeline view can select.
enum class CdSelection {
    none,   ///< Nothing is selected.
    event,  ///< An event of a layer.
    track,  ///< A track marker.
    index,  ///< An index marker.
};

/// The disc timeline view.
class CdTimelineView : public ui::Widget {
public:
    /// The height of the ruler, in pixels.
    static constexpr f32 ruler_height = 24.0f;
    /// The height of the marker lane, in pixels.
    static constexpr f32 marker_height = 26.0f;
    /// The distance in pixels in which a pointer hits an edge or a marker.
    static constexpr f32 hit_distance = 6.0f;

    /// Makes a view of a project. The project must live longer than the view.
    explicit CdTimelineView(CdProject& project);

    /// Sets the project to show. The project must live longer than the view.
    void set_project(CdProject& project);

    /// Sets the function to call after the view changed the timeline. It gets the result of the edit and its name.
    void on_edit(std::function<void(const Result<void>&, const std::string&)> fn) { on_edit_ = std::move(fn); }
    /// Sets the function to call when the selection changes.
    void on_select(std::function<void()> fn) { on_select_ = std::move(fn); }
    /// Sets the function to call when the cursor moves, with the cursor in sectors.
    void on_cursor(std::function<void(s64)> fn) { on_cursor_ = std::move(fn); }
    /// Sets the function to call for a key that the view does not use. It gives true when it used the key.
    void on_other_key(std::function<bool(const ui::KeyEvent&)> fn) { on_other_key_ = std::move(fn); }
    /// Sets the function that gives the play position in samples on each frame, or a negative value when nothing
    /// plays.
    void on_play_position(std::function<f64()> fn) { on_play_position_ = std::move(fn); }

    /// Sets the time format of the ruler.
    void set_time_format(mastering::TimeFormat format) noexcept { format_ = format; }
    /// Gives the time format of the ruler.
    [[nodiscard]] mastering::TimeFormat time_format() const noexcept { return format_; }
    /// Sets the zoom: pixels for each sector. It is clamped to 0.002 to 4.
    void set_zoom(f64 pixels_per_sector) noexcept;
    /// Gives the zoom in pixels for each sector.
    [[nodiscard]] f64 zoom() const noexcept { return zoom_; }
    /// Sets the zoom so that the whole program fits the width.
    void zoom_to_fit() noexcept;
    /// Sets the first visible sector.
    void set_scroll(f64 sector) noexcept { scroll_ = sector < 0 ? 0 : sector; }
    /// Gives the first visible sector.
    [[nodiscard]] f64 scroll() const noexcept { return scroll_; }
    /// Turns snap on or off.
    void set_snap(bool snap) noexcept { snap_ = snap; }
    /// Tells if snap is on.
    [[nodiscard]] bool snap() const noexcept { return snap_; }
    /// Turns ripple on or off: a move, a trim of the end or a delete of an event moves the events after it.
    void set_ripple(bool ripple) noexcept { ripple_ = ripple; }
    /// Tells if ripple is on.
    [[nodiscard]] bool ripple() const noexcept { return ripple_; }

    /// Sets the edit cursor, in sectors.
    void set_cursor(s64 sector);
    /// Gives the edit cursor, in sectors.
    [[nodiscard]] s64 cursor() const noexcept { return cursor_; }
    /// Sets the play position, in samples, or hides it with a negative value.
    void set_playhead(f64 sample) noexcept { playhead_ = sample; }
    /// Sets the positions of clips that the clip check found, in samples.
    void set_clips(std::vector<s64> samples) { clips_ = std::move(samples); }

    /// Selects an item, or nothing.
    void select(CdSelection kind, u64 id);
    /// Gives the kind of the selected item.
    [[nodiscard]] CdSelection selection() const noexcept { return selection_; }
    /// Gives the identifier of the selected item. It is 0 when nothing is selected.
    [[nodiscard]] u64 selected_id() const noexcept { return selected_id_; }
    /// Removes the selection when the item is not on the timeline any more.
    void check_selection();
    /// Deletes the selected item: an event (with ripple when it is on), a track marker or an index marker.
    void delete_selected();

    /// Gives the x position of a sector, in window coordinates.
    [[nodiscard]] f32 x_of(f64 sector) const noexcept;
    /// Gives the sector at an x position in window coordinates.
    [[nodiscard]] f64 sector_at(f32 x) const noexcept;
    /// Gives the rectangle of a layer, in window coordinates.
    [[nodiscard]] ui::Rect layer_rect(s32 layer) const noexcept;
    /// Gives the rectangle of an event, in window coordinates.
    [[nodiscard]] ui::Rect event_rect(const mastering::Event& event) const noexcept;

    /// The view takes the keyboard focus.
    [[nodiscard]] bool focusable() const noexcept override { return true; }
    /// Gives the name for screen readers.
    [[nodiscard]] std::string accessible_name() const override { return "Disc timeline"; }

protected:
    /// Takes the available width and at least 220 pixels of height.
    ui::Size measure_content(ui::Context& ctx, ui::Size available) override;
    /// Paints the ruler, the markers, the pauses, the events, the clips, the cursor and the play position.
    void paint(ui::Painter& painter, ui::Context& ctx) const override;
    /// Selects, drags, trims, sets the cursor, scrolls and zooms.
    bool on_pointer(ui::Context& ctx, const ui::PointerEvent& event) override;
    /// Deletes the selection, moves the cursor, and gives other keys to the page.
    bool on_key(ui::Context& ctx, const ui::KeyEvent& event) override;
    /// Moves the play position while the playback runs, and asks for the next frame.
    bool on_tick(ui::Context& ctx) override;
    /// Fits the zoom after the first layout when zoom_to_fit() came before it.
    void arrange_content(ui::Context& ctx) override;
    /// Clips the events to the view.
    [[nodiscard]] bool clips_children() const noexcept override { return true; }

private:
    /// What a drag of the pointer changes.
    enum class Drag {
        none,        ///< No drag.
        cursor,      ///< The cursor follows the pointer.
        move,        ///< The selected event moves.
        trim_start,  ///< The start of the selected event moves.
        trim_end,    ///< The end of the selected event moves.
        track,       ///< The selected track marker moves.
        index,       ///< The selected index marker moves.
    };

    /// Paints the ruler with the time labels.
    void paint_ruler(ui::Painter& p, ui::Context& ctx) const;
    /// Paints the track and index markers and the pauses.
    void paint_markers(ui::Painter& p, ui::Context& ctx) const;
    /// Paints one event with its fades and name, at its place or at the drag place.
    void paint_event(ui::Painter& p, ui::Context& ctx, const mastering::Event& e) const;
    /// Gives the sector of a pointer position: rounded, clamped at 0, and snapped when snap is on.
    [[nodiscard]] s64 snapped(f32 x, std::optional<u64> ignore_event) const;
    /// Finds the event at a point, or gives nullptr.
    [[nodiscard]] const mastering::Event* event_at(ui::Point p) const noexcept;
    /// Ends a drag and makes the edit.
    void finish_drag(ui::Context& ctx);
    /// Calls the edit function with a result.
    void report(const Result<void>& result, const std::string& name);
    /// Asks for a repaint.
    void changed(ui::Context& ctx) const;

    CdProject* project_;
    mastering::TimeFormat format_{mastering::TimeFormat::cd_time};
    f64 zoom_{0.05};   ///< Pixels for each sector.
    f64 scroll_{0.0};  ///< The first visible sector.
    bool snap_{true};  ///< Snap to edges and markers.
    bool ripple_{false};
    bool fit_pending_{false};  ///< zoom_to_fit() waits for a width.
    s64 cursor_{0};
    f64 playhead_{-1.0};
    std::vector<s64> clips_;
    CdSelection selection_{CdSelection::none};
    u64 selected_id_{0};
    Drag drag_{Drag::none};
    f32 grab_x_{0};       ///< The x of the pointer at the start of the drag.
    s64 grab_sector_{0};  ///< The start of the item at the start of the drag.
    s64 drag_sector_{0};  ///< The new place during the drag.
    s32 drag_layer_{0};   ///< The new layer during the drag.
    std::function<void(const Result<void>&, const std::string&)> on_edit_;
    std::function<void()> on_select_;
    std::function<void(s64)> on_cursor_;
    std::function<bool(const ui::KeyEvent&)> on_other_key_;
    std::function<f64()> on_play_position_;
};

}  // namespace dc::dub::app
