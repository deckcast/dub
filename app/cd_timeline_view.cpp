// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "cd_timeline_view.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <string>

namespace dc::dub::app {

namespace mastering = dc::mastering;

namespace {

/// The ruler steps, in sectors: from one sector to ten minutes.
constexpr std::array<s64, 14> kRulerSteps{1, 5, 15, 75, 150, 375, 750, 1500, 2250, 4500, 9000, 22500, 45000, 90000};

/// The least distance between two ruler labels, in pixels.
constexpr f32 kRulerSpacing = 96.0f;

/// The least drag in pixels before a press becomes a drag.
constexpr f32 kDragThreshold = 3.0f;

/// The text style of the ruler and the marker labels.
ui::TextStyle small_style(const ui::Theme& t) {
    return {t.metrics.small_size, 400, 100, true};
}

/// The text style of the event names.
ui::TextStyle name_style(const ui::Theme& t) {
    return {t.metrics.caption_size, 600, 100, false};
}

}  // namespace

/// Keeps the project.
CdTimelineView::CdTimelineView(CdProject& project) : project_(&project) {}

/// Shows another project and clears the selection and the clips.
void CdTimelineView::set_project(CdProject& project) {
    project_ = &project;
    selection_ = CdSelection::none;
    selected_id_ = 0;
    clips_.clear();
    drag_ = Drag::none;
    cursor_ = 0;
}

/// Clamps the zoom to 0.002 to 4 pixels for each sector.
void CdTimelineView::set_zoom(f64 pixels_per_sector) noexcept {
    zoom_ = std::clamp(pixels_per_sector, 0.002, 4.0);
}

/// Fits the program and 5 % of space on the right to the width, from sector 0.
void CdTimelineView::zoom_to_fit() noexcept {
    fit_pending_ = bounds().width < 1.0f;
    const s64 end = std::max<s64>(project_->timeline().end(), 75 * 60);
    const f32 width = std::max(bounds().width, 100.0f);
    set_zoom(static_cast<f64>(width) / (static_cast<f64>(end) * 1.05));
    scroll_ = 0.0;
}

/// Sets the cursor, not below 0, and calls the cursor function.
void CdTimelineView::set_cursor(s64 sector) {
    cursor_ = std::max<s64>(sector, 0);
    if (on_cursor_) {
        on_cursor_(cursor_);
    }
}

/// Sets the selection and calls the selection function.
void CdTimelineView::select(CdSelection kind, u64 id) {
    selection_ = id == 0 ? CdSelection::none : kind;
    selected_id_ = selection_ == CdSelection::none ? 0 : id;
    if (on_select_) {
        on_select_();
    }
}

/// Removes the selection when the event or the marker is gone.
void CdTimelineView::check_selection() {
    const auto& t = project_->timeline();
    bool found = false;
    switch (selection_) {
        case CdSelection::none: return;
        case CdSelection::event: found = t.find_event(selected_id_) != nullptr; break;
        case CdSelection::track: found = t.find_track(selected_id_) != nullptr; break;
        case CdSelection::index:
            found = std::any_of(t.indexes().begin(), t.indexes().end(),
                                [this](const mastering::IndexMarker& m) { return m.id == selected_id_; });
            break;
    }
    if (!found) {
        select(CdSelection::none, 0);
    }
}

/// Deletes the selected item and reports the result.
void CdTimelineView::delete_selected() {
    auto& t = project_->timeline();
    switch (selection_) {
        case CdSelection::none: return;
        case CdSelection::event: report(t.delete_event(selected_id_, ripple_), "Delete Event"); break;
        case CdSelection::track: report(t.remove_track(selected_id_), "Delete Track Marker"); break;
        case CdSelection::index: report(t.remove_index(selected_id_), "Delete Index Marker"); break;
    }
    check_selection();
}

/// Converts a sector to an x position with the zoom and the scroll.
f32 CdTimelineView::x_of(f64 sector) const noexcept {
    return bounds().x + static_cast<f32>((sector - scroll_) * zoom_);
}

/// Converts an x position to a sector with the zoom and the scroll.
f64 CdTimelineView::sector_at(f32 x) const noexcept {
    return scroll_ + static_cast<f64>(x - bounds().x) / zoom_;
}

/// Splits the height below the ruler and the marker lane in two equal layers.
ui::Rect CdTimelineView::layer_rect(s32 layer) const noexcept {
    const ui::Rect& b = bounds();
    const f32 top = b.y + ruler_height + marker_height;
    const f32 h = std::max((b.height - ruler_height - marker_height) / 2.0f, 10.0f);
    return {b.x, top + h * static_cast<f32>(layer), b.width, h};
}

/// Gives the rectangle of an event in its layer, with 3 pixels of space at the top and the bottom.
ui::Rect CdTimelineView::event_rect(const mastering::Event& event) const noexcept {
    const ui::Rect lane = layer_rect(event.layer);
    const f32 x0 = x_of(static_cast<f64>(event.start));
    const f32 x1 = x_of(static_cast<f64>(event.end()));
    return {x0, lane.y + 3.0f, std::max(x1 - x0, 1.0f), lane.height - 6.0f};
}

/// Arranges the children, then fits the zoom when a fit waits for the width.
void CdTimelineView::arrange_content(ui::Context& ctx) {
    ui::Widget::arrange_content(ctx);
    if (fit_pending_ && bounds().width >= 1.0f) {
        zoom_to_fit();
    }
}

/// Takes the available width and at least 220 pixels of height.
ui::Size CdTimelineView::measure_content(ui::Context& /*ctx*/, ui::Size available) {
    return {available.width, std::max(available.height, 220.0f)};
}

/// Paints the layers, the events, the markers, the clips, the cursor and the play position.
void CdTimelineView::paint(ui::Painter& p, ui::Context& ctx) const {
    const ui::Palette& c = ctx.theme().colors;
    const ui::Rect& b = bounds();
    p.fill_rect(b, c.field);
    p.push_clip(b);
    for (s32 layer = 0; layer < mastering::timeline_layers; ++layer) {
        const ui::Rect lane = layer_rect(layer);
        p.fill_rect(lane, layer == 0 ? c.surface : c.control.with_alpha(0.5f));
        p.stroke_line({lane.x, lane.y}, {lane.right(), lane.y}, {c.line, 1});
        const auto& run = ctx.font().shape(layer == 0 ? "A" : "B", small_style(ctx.theme()));
        p.draw_text(run, {lane.x + 4.0f, lane.bottom() - run.descent - 4.0f}, c.text_muted);
    }
    for (const auto& e : project_->timeline().events()) {
        paint_event(p, ctx, e);
    }
    paint_markers(p, ctx);
    paint_ruler(p, ctx);
    const f32 lanes_top = b.y + ruler_height;
    for (const s64 clip : clips_) {
        const f32 x = x_of(static_cast<f64>(clip) / mastering::samples_per_sector);
        p.stroke_line({x, lanes_top}, {x, b.bottom()}, {c.meter_high.with_alpha(0.8f), 1});
    }
    const f32 cx = x_of(static_cast<f64>(cursor_));
    p.stroke_line({cx, b.y}, {cx, b.bottom()}, {c.text, 1});
    if (playhead_ >= 0.0) {
        const f32 px = x_of(playhead_ / mastering::samples_per_sector);
        p.stroke_line({px, b.y}, {px, b.bottom()}, {c.accent, 2});
    }
    p.pop_clip();
    p.stroke_rect(b, {focused() ? c.focus : c.line, 1});
}

/// Paints the ruler: a mark and a label at each step, and smaller marks between them.
void CdTimelineView::paint_ruler(ui::Painter& p, ui::Context& ctx) const {
    const ui::Palette& c = ctx.theme().colors;
    const ui::Rect& b = bounds();
    p.fill_rect({b.x, b.y, b.width, ruler_height}, c.surface);
    p.stroke_line({b.x, b.y + ruler_height}, {b.right(), b.y + ruler_height}, {c.line_strong, 1});
    s64 step = kRulerSteps.back();
    for (const s64 s : kRulerSteps) {
        if (static_cast<f64>(s) * zoom_ >= kRulerSpacing) {
            step = s;
            break;
        }
    }
    const s64 first = static_cast<s64>(std::floor(scroll_ / static_cast<f64>(step))) * step;
    const f64 last = sector_at(b.right());
    for (s64 s = std::max<s64>(first, 0); static_cast<f64>(s) <= last; s += step) {
        const f32 x = x_of(static_cast<f64>(s));
        p.stroke_line({x, b.y + ruler_height - 8.0f}, {x, b.y + ruler_height}, {c.text_muted, 1});
        const f32 half = x_of(static_cast<f64>(s) + static_cast<f64>(step) / 2.0);
        p.stroke_line({half, b.y + ruler_height - 4.0f}, {half, b.y + ruler_height}, {c.line_strong, 1});
        const auto text = mastering::format_time(mastering::sector_to_samples(s), format_);
        const auto& run = ctx.font().shape(text, small_style(ctx.theme()));
        p.draw_text(run, {x + 3.0f, b.y + run.ascent + 2.0f}, c.text_muted);
    }
}

/// Paints the pauses, the track markers with their numbers and the index markers with their numbers.
void CdTimelineView::paint_markers(ui::Painter& p, ui::Context& ctx) const {
    const ui::Palette& c = ctx.theme().colors;
    const ui::Rect& b = bounds();
    const f32 lane_top = b.y + ruler_height;
    p.fill_rect({b.x, lane_top, b.width, marker_height}, c.surface);
    p.stroke_line({b.x, lane_top + marker_height}, {b.right(), lane_top + marker_height}, {c.line, 1});
    const auto& t = project_->timeline();
    const auto& tracks = t.tracks();
    for (usize i = 0; i < tracks.size(); ++i) {
        const auto& m = tracks[i];
        const bool selected = selection_ == CdSelection::track && selected_id_ == m.id;
        const s64 pos = selected && drag_ == Drag::track ? drag_sector_ : m.position;
        if (i > 0 && m.pause > 0) {
            const f32 x0 = x_of(static_cast<f64>(pos - m.pause));
            const f32 x1 = x_of(static_cast<f64>(pos));
            p.fill_rect({x0, lane_top, x1 - x0, b.bottom() - lane_top}, c.text_muted.with_alpha(0.12f));
        }
        const f32 x = x_of(static_cast<f64>(pos));
        const ui::Color color = selected ? c.focus : c.accent;
        p.stroke_line({x, lane_top}, {x, b.bottom()}, {color, selected ? 2.0f : 1.0f});
        ui::Path flag;
        flag.move_to({x, lane_top + 2.0f}).line_to({x + 22.0f, lane_top + 2.0f});
        flag.line_to({x + 22.0f, lane_top + marker_height - 4.0f}).line_to({x, lane_top + marker_height - 4.0f});
        flag.close();
        p.fill_path(flag, color);
        const auto& run = ctx.font().shape(std::to_string(i + 1), small_style(ctx.theme()));
        p.draw_text(run, {x + 11.0f - run.width / 2.0f, lane_top + marker_height / 2.0f + run.ascent / 2.0f - 1.0f},
                    c.on_accent);
        if (!m.data.title.empty()) {
            const auto& title = ctx.font().shape(m.data.title, small_style(ctx.theme()));
            p.draw_text(title, {x + 26.0f, lane_top + marker_height / 2.0f + title.ascent / 2.0f - 1.0f}, c.text);
        }
    }
    for (const auto& m : t.indexes()) {
        const bool selected = selection_ == CdSelection::index && selected_id_ == m.id;
        const s64 pos = selected && drag_ == Drag::index ? drag_sector_ : m.position;
        const f32 x = x_of(static_cast<f64>(pos));
        const ui::Color color = selected ? c.focus : c.text_muted;
        p.stroke_line({x, lane_top + marker_height / 2.0f}, {x, b.bottom()}, {color, 1, ui::LineCap::butt, 4});
        ui::Path tag;
        tag.move_to({x, lane_top + marker_height / 2.0f})
            .line_to({x + 6.0f, lane_top + 4.0f})
            .line_to({x - 6.0f, lane_top + 4.0f})
            .close();
        p.fill_path(tag, color);
    }
}

/// Paints the body, the fade curves, the gain and the name of an event, at the drag place when it is dragged.
void CdTimelineView::paint_event(ui::Painter& p, ui::Context& ctx, const mastering::Event& e) const {
    const ui::Palette& c = ctx.theme().colors;
    const bool selected = selection_ == CdSelection::event && selected_id_ == e.id;
    mastering::Event shown = e;
    if (selected) {
        if (drag_ == Drag::move) {
            shown.start = drag_sector_;
            shown.layer = drag_layer_;
        } else if (drag_ == Drag::trim_start) {
            const s64 s = std::min(drag_sector_, e.end() - 1);
            shown.length = e.end() - s;
            shown.start = s;
        } else if (drag_ == Drag::trim_end) {
            shown.length = std::max<s64>(drag_sector_ - e.start, 1);
        }
    }
    const ui::Rect r = event_rect(shown);
    if (r.right() < bounds().x || r.x > bounds().right()) {
        return;
    }
    const ui::Color fill = e.mute ? c.text_disabled : c.accent;
    p.fill_rect(r, fill.with_alpha(selected ? 0.55f : 0.3f), 3.0f);
    p.stroke_rect(r, {selected ? c.focus : fill, selected ? 2.0f : 1.0f}, 3.0f);

    // The fade curves: the gain of the shape from the bottom (silence) to the top (full gain).
    const auto curve = [&](const mastering::Fade& fade, bool in) {
        if (fade.length <= 0) {
            return;
        }
        const f32 w = static_cast<f32>(static_cast<f64>(fade.length) * zoom_);
        const f32 x0 = in ? r.x : r.right() - w;
        ui::Path path;
        constexpr int points = 16;
        for (int i = 0; i <= points; ++i) {
            const f64 t = static_cast<f64>(i) / points;
            const f64 g = mastering::fade_shape_gain(fade.shape, in ? t : 1.0 - t);
            const ui::Point pt{x0 + w * static_cast<f32>(t), r.bottom() - r.height * static_cast<f32>(g)};
            if (i == 0) {
                path.move_to(pt);
            } else {
                path.line_to(pt);
            }
        }
        p.stroke_path(path, {c.text, 1.5f});
    };
    curve(e.fade_in, true);
    curve(e.fade_out, false);

    std::string name;
    if (const auto* m = project_->timeline().find_media(e.media)) {
        name = m->name;
    }
    if (e.gain_db != 0.0) {
        char gain[24];
        std::snprintf(gain, sizeof(gain), "  %+.1f dB", e.gain_db);
        name += gain;
    }
    if (!e.effects.empty()) {
        name += "  FX";
    }
    if (!name.empty() && r.width > 24.0f) {
        p.push_clip({r.x + 2.0f, r.y, r.width - 4.0f, r.height});
        const auto& run = ctx.font().shape(name, name_style(ctx.theme()));
        p.draw_text(run, {std::max(r.x, bounds().x) + 6.0f, r.y + run.ascent + 4.0f}, c.text);
        p.pop_clip();
    }
}

/// Rounds the x to a sector and snaps it to the edges, the markers and the cursor when snap is on.
s64 CdTimelineView::snapped(f32 x, std::optional<u64> ignore_event) const {
    const s64 sector = std::max<s64>(std::llround(sector_at(x)), 0);
    if (!snap_) {
        return sector;
    }
    const s64 tolerance = std::max<s64>(std::llround(static_cast<f64>(hit_distance * 1.5f) / zoom_), 1);
    return project_->timeline().snap(sector, tolerance, ignore_event, {cursor_});
}

/// Gives the event under the point, the top layer item first.
const mastering::Event* CdTimelineView::event_at(ui::Point p) const noexcept {
    for (const auto& e : project_->timeline().events()) {
        const ui::Rect r = event_rect(e);
        if (p.x >= r.x && p.x <= r.right() && p.y >= r.y && p.y <= r.bottom()) {
            return &e;
        }
    }
    return nullptr;
}

/// Selects and starts drags on a press, moves the drag place on a move, and makes the edit on a release. The
/// wheel scrolls, and zooms at the pointer with Ctrl.
bool CdTimelineView::on_pointer(ui::Context& ctx, const ui::PointerEvent& event) {
    const ui::Rect& b = bounds();
    const ui::Point pos = event.position;
    if (event.type == ui::PointerType::wheel) {
        if ((event.modifiers & ui::mod_control) != 0) {
            const f64 anchor = sector_at(pos.x);
            set_zoom(zoom_ * std::pow(1.25, -static_cast<f64>(event.wheel.y)));
            scroll_ = std::max(anchor - static_cast<f64>(pos.x - b.x) / zoom_, 0.0);
        } else {
            const f32 lines = event.wheel.x != 0.0f ? event.wheel.x : event.wheel.y;
            set_scroll(scroll_ + static_cast<f64>(lines * 48.0f) / zoom_);
        }
        changed(ctx);
        return true;
    }
    if (event.type == ui::PointerType::down && event.button == ui::PointerButton::left) {
        ctx.root().set_focus(this);
        grab_x_ = pos.x;
        const auto& t = project_->timeline();
        if (pos.y < b.y + ruler_height) {
            drag_ = Drag::cursor;
            set_cursor(std::max<s64>(std::llround(sector_at(pos.x)), 0));
            changed(ctx);
            return true;
        }
        if (pos.y < b.y + ruler_height + marker_height) {
            for (const auto& m : t.tracks()) {
                if (std::abs(x_of(static_cast<f64>(m.position)) + 11.0f - pos.x) <= 11.0f) {
                    select(CdSelection::track, m.id);
                    drag_ = Drag::track;
                    grab_sector_ = drag_sector_ = m.position;
                    changed(ctx);
                    return true;
                }
            }
            for (const auto& m : t.indexes()) {
                if (std::abs(x_of(static_cast<f64>(m.position)) - pos.x) <= hit_distance) {
                    select(CdSelection::index, m.id);
                    drag_ = Drag::index;
                    grab_sector_ = drag_sector_ = m.position;
                    changed(ctx);
                    return true;
                }
            }
            select(CdSelection::none, 0);
            drag_ = Drag::cursor;
            set_cursor(snapped(pos.x, std::nullopt));
            changed(ctx);
            return true;
        }
        if (const auto* e = event_at(pos)) {
            select(CdSelection::event, e->id);
            const ui::Rect r = event_rect(*e);
            if (pos.x - r.x <= hit_distance && r.width > 3 * hit_distance) {
                drag_ = Drag::trim_start;
                grab_sector_ = drag_sector_ = e->start;
            } else if (r.right() - pos.x <= hit_distance && r.width > 3 * hit_distance) {
                drag_ = Drag::trim_end;
                grab_sector_ = drag_sector_ = e->end();
            } else {
                drag_ = Drag::move;
                grab_sector_ = drag_sector_ = e->start;
                drag_layer_ = e->layer;
            }
            changed(ctx);
            return true;
        }
        select(CdSelection::none, 0);
        drag_ = Drag::cursor;
        set_cursor(snapped(pos.x, std::nullopt));
        changed(ctx);
        return true;
    }
    if (event.type == ui::PointerType::move && drag_ != Drag::none) {
        if (drag_ == Drag::cursor) {
            set_cursor(std::max<s64>(std::llround(sector_at(pos.x)), 0));
        } else if (drag_ == Drag::move) {
            const auto* e = project_->timeline().find_event(selected_id_);
            if (e == nullptr) {
                drag_ = Drag::none;
                return true;
            }
            // Snap the start, or the end when the end is nearer to a snap point.
            const f64 delta = static_cast<f64>(pos.x - grab_x_) / zoom_;
            const f32 start_x = x_of(static_cast<f64>(grab_sector_) + delta);
            const s64 by_start = snapped(start_x, e->id);
            const s64 raw = std::max<s64>(std::llround(static_cast<f64>(grab_sector_) + delta), 0);
            const s64 by_end = snapped(x_of(static_cast<f64>(raw + e->length)), e->id) - e->length;
            drag_sector_ = std::max<s64>(std::llabs(by_end - raw) < std::llabs(by_start - raw) ? by_end : by_start, 0);
            drag_layer_ = pos.y >= layer_rect(1).y ? 1 : 0;
        } else {
            const f64 delta = static_cast<f64>(pos.x - grab_x_) / zoom_;
            const std::optional<u64> ignore =
                drag_ == Drag::trim_start || drag_ == Drag::trim_end ? std::optional<u64>(selected_id_) : std::nullopt;
            drag_sector_ = snapped(x_of(static_cast<f64>(grab_sector_) + delta), ignore);
        }
        changed(ctx);
        return true;
    }
    if (event.type == ui::PointerType::up && drag_ != Drag::none) {
        finish_drag(ctx);
        return true;
    }
    return false;
}

/// Makes the edit of the drag when the pointer moved far enough, and ends the drag.
void CdTimelineView::finish_drag(ui::Context& ctx) {
    const Drag drag = drag_;
    drag_ = Drag::none;
    auto& t = project_->timeline();
    if (drag == Drag::cursor || drag == Drag::none) {
        changed(ctx);
        return;
    }
    const auto* e = t.find_event(selected_id_);
    const bool moved = drag_sector_ != grab_sector_ || (drag == Drag::move && e != nullptr && drag_layer_ != e->layer);
    if (!moved) {
        changed(ctx);
        return;
    }
    switch (drag) {
        case Drag::move: report(t.move_event(selected_id_, drag_sector_, drag_layer_, ripple_), "Move Event"); break;
        case Drag::trim_start: report(t.trim_start(selected_id_, drag_sector_), "Trim Event Start"); break;
        case Drag::trim_end: report(t.trim_end(selected_id_, drag_sector_, ripple_), "Trim Event End"); break;
        case Drag::track: {
            const auto* m = t.find_track(selected_id_);
            if (m != nullptr) {
                report(t.move_track(selected_id_, drag_sector_, m->pause), "Move Track Marker");
            }
            break;
        }
        case Drag::index: report(t.move_index(selected_id_, drag_sector_), "Move Index Marker"); break;
        case Drag::none:
        case Drag::cursor: break;
    }
    changed(ctx);
}

/// Deletes with Delete or Backspace, moves the cursor with the arrows (one second, one sector with Shift), Home and
/// End, and gives other keys to the page.
bool CdTimelineView::on_key(ui::Context& ctx, const ui::KeyEvent& event) {
    if (event.type != ui::KeyType::down) {
        return false;
    }
    const s64 step = (event.modifiers & ui::mod_shift) != 0 ? 1 : mastering::sectors_per_second;
    switch (event.key) {
        case ui::Key::del:
        case ui::Key::backspace: delete_selected(); break;
        case ui::Key::left: set_cursor(cursor_ - step); break;
        case ui::Key::right: set_cursor(cursor_ + step); break;
        case ui::Key::home: set_cursor(0); break;
        case ui::Key::end: set_cursor(project_->timeline().end()); break;
        case ui::Key::escape: select(CdSelection::none, 0); break;
        default: return on_other_key_ ? on_other_key_(event) : false;
    }
    changed(ctx);
    return true;
}

/// Reads the play position, keeps the view on it, and asks for a tick in 1/30 s while the playback runs.
bool CdTimelineView::on_tick(ui::Context& ctx) {
    if (!on_play_position_) {
        return false;
    }
    const f64 position = on_play_position_();
    if (position < 0.0 && playhead_ < 0.0) {
        return false;
    }
    const bool moved = position != playhead_;
    playhead_ = position;
    if (position >= 0.0) {
        // Page the view when the play position leaves it.
        const f64 sector = position / mastering::samples_per_sector;
        const f64 visible = static_cast<f64>(bounds().width) / zoom_;
        if (sector < scroll_ || sector > scroll_ + visible) {
            scroll_ = std::max(sector - visible * 0.1, 0.0);
        }
        ctx.request_tick_at(ctx.now() + 1.0 / 30.0);
    }
    return moved;
}

/// Calls the edit function.
void CdTimelineView::report(const Result<void>& result, const std::string& name) {
    if (on_edit_) {
        on_edit_(result, name);
    }
}

/// Asks for a repaint.
void CdTimelineView::changed(ui::Context& ctx) const {
    ctx.invalidate();
}

}  // namespace dc::dub::app
