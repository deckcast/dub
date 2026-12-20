// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "sector_map_view.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <string>

namespace dc::dub::app {

namespace {

/// The color of each class and its alpha, by the value of the class.
struct ClassColor {
    u32 rgb;    ///< The color.
    f32 alpha;  ///< The opacity: below 1 for classes of no data, so that they take the tone of the background.
};

/// The colors of the classes. Errors are red, orange and magenta; data are green, blue, teal and violet; empty
/// sectors and gaps are gray.
constexpr std::array<ClassColor, kSectorClassCount> kClassColors{{
    {0x3FB950, 1.0f},   // good
    {0xE5534B, 1.0f},   // bad_data
    {0xF0883E, 1.0f},   // bad_header
    {0xDB61A2, 1.0f},   // missing
    {0x6E7681, 0.45f},  // unformatted
    {0xD29922, 1.0f},   // boot
    {0xBC8CFF, 1.0f},   // fat
    {0x1F6FEB, 1.0f},   // root_folder
    {0x58A6FF, 1.0f},   // folder
    {0x3FB950, 1.0f},   // file
    {0x8B949E, 0.30f},  // free
    {0xF0883E, 1.0f},   // lost
    {0x58A6FF, 1.0f},   // audio
    {0x3FB950, 1.0f},   // mode1
    {0x2EA0A0, 1.0f},   // mode2_form1
    {0xBC8CFF, 1.0f},   // mode2_form2
    {0x8B949E, 0.60f},  // pregap
    {0x8B949E, 0.15f},  // gap
    {0x8B949E, 0.35f},  // empty
    {0xDB61A2, 1.0f},   // unreadable
    {0xE5534B, 1.0f},   // edc_error
    {0xD29922, 1.0f},   // system_area
    {0xBC8CFF, 1.0f},   // volume_records
    {0x8B949E, 0.30f},  // unused
}};

/// The size of a legend swatch, in pixels.
constexpr f32 kSwatch = 12.0f;
/// The space between legend entries and lines, in pixels.
constexpr f32 kLegendGap = 14.0f;
/// The height of one legend line, in pixels.
constexpr f32 kLegendLine = 20.0f;
/// The rank from which a class is an error that the surface view draws wider (see sector_class_rank()).
constexpr u8 kErrorRank = 60;
/// The space between the map and the legend, in pixels.
constexpr f32 kLegendTop = 10.0f;

/// The text style of the legend and the labels.
ui::TextStyle caption_style(const ui::Theme& t) {
    return {t.metrics.caption_size, 400, 100, true};
}

/// Gives a count with a space between groups of three digits, for example "2 295 104".
std::string grouped(u64 n) {
    std::string digits = std::to_string(n);
    std::string out;
    for (usize i = 0; i < digits.size(); ++i) {
        if (i != 0 && (digits.size() - i) % 3 == 0) {
            out.push_back(' ');
        }
        out.push_back(digits[i]);
    }
    return out;
}

/// Gives a turn as whole degrees, for example "143°".
std::string degrees(f32 turn) {
    return std::to_string(static_cast<int>(std::lround(turn * 360.0f)) % 360) + "\u00B0";
}

}  // namespace

// ---------------------------------------------------------------------------------------------------------------------
// SectorMapView

/// Reads the color table.
ui::Color SectorMapView::class_color(SectorClass c) noexcept {
    const ClassColor& cc = kClassColors[static_cast<usize>(c)];
    return ui::Color::hex(cc.rgb).with_alpha(cc.alpha);
}

/// Adds one entry for each class with sectors.
void SectorMapView::build_legend() {
    legend_.clear();
    for (usize i = 0; i < kSectorClassCount; ++i) {
        const auto c = static_cast<SectorClass>(i);
        if (map_->count(c) != 0) {
            add_legend(class_color(c), std::string(to_string(c)) + ": " + grouped(map_->count(c)));
        }
    }
}

/// Places the entries left to right, and starts a new line when an entry does not fit.
f32 SectorMapView::lay_out_legend(ui::Context& ctx, f32 width) {
    if (legend_.empty()) {
        build_legend();
    }
    legend_places_.clear();
    f32 x = 0;
    f32 y = 0;
    for (const auto& e : legend_) {
        const f32 w = kSwatch + 6.0f + ctx.font().shape(e.text, caption_style(ctx.theme())).width;
        if (x > 0 && x + w > width) {
            x = 0;
            y += kLegendLine;
        }
        legend_places_.push_back({x, y});
        x += w + kLegendGap;
    }
    return legend_.empty() ? 0.0f : y + kLegendLine;
}

/// Measures the map for the width, then the legend under it.
ui::Size SectorMapView::measure_content(ui::Context& ctx, ui::Size available) {
    measured_width_ = available.width;
    map_height_ = map_height(ctx, available.width, available.height);
    return {available.width, map_height_ + kLegendTop + lay_out_legend(ctx, available.width)};
}

/// Measures again for the width of the bounds when it is new.
void SectorMapView::arrange_content(ui::Context& ctx) {
    if (bounds().width != measured_width_) {
        (void)measure_content(ctx, {bounds().width, bounds().height});
    }
}

/// Paints the map in its rectangle, then the legend.
void SectorMapView::paint(ui::Painter& p, ui::Context& ctx) const {
    p.push_clip(bounds());
    paint_map(p, ctx, map_rect());
    paint_legend(p, ctx);
    p.pop_clip();
}

/// Paints a swatch and a text for each entry at its place.
void SectorMapView::paint_legend(ui::Painter& p, ui::Context& ctx) const {
    const ui::Palette& c = ctx.theme().colors;
    const f32 top = bounds().y + map_height_ + kLegendTop;
    for (usize i = 0; i < legend_.size() && i < legend_places_.size(); ++i) {
        const ui::Point at{bounds().x + legend_places_[i].x, top + legend_places_[i].y};
        const ui::Rect swatch{at.x, at.y + (kLegendLine - kSwatch) / 2.0f - 2.0f, kSwatch, kSwatch};
        p.fill_rect(swatch, c.field, 2.0f);
        p.fill_rect(swatch, legend_[i].color, 2.0f);
        p.stroke_rect(swatch, {c.line_strong, 1}, 2.0f);
        const auto& run = ctx.font().shape(legend_[i].text, caption_style(ctx.theme()));
        p.draw_text(run, {at.x + kSwatch + 6.0f, at.y + run.ascent}, c.text);
    }
}

/// Describes the point on a move, and selects the item on a press of the left button.
bool SectorMapView::on_pointer(ui::Context& ctx, const ui::PointerEvent& event) {
    if (event.type == ui::PointerType::move) {
        const std::string text = describe_point(event.position);
        tell(text.empty() ? describe_item(selected_) : text);
        return true;
    }
    if (event.type == ui::PointerType::leave) {
        tell(describe_item(selected_));
        return false;
    }
    if (event.type != ui::PointerType::down || event.button != ui::PointerButton::left) {
        return false;
    }
    ctx.root().set_focus(this);
    const usize item = item_at(event.position);
    if (item != npos) {
        choose(ctx, item);
        const std::string text = describe_point(event.position);
        tell(text.empty() ? describe_item(item) : text);
    }
    return true;
}

/// Steps the selection with the arrow keys; Home and End go to the first and the last item.
bool SectorMapView::on_key(ui::Context& ctx, const ui::KeyEvent& event) {
    if (event.type != ui::KeyType::down || item_count() == 0) {
        return false;
    }
    const usize from = selected_ == npos ? 0 : selected_;
    switch (event.key) {
        case ui::Key::left: choose(ctx, step_item(from, -1, 0)); break;
        case ui::Key::right: choose(ctx, selected_ == npos ? 0 : step_item(from, 1, 0)); break;
        case ui::Key::up: choose(ctx, step_item(from, 0, -1)); break;
        case ui::Key::down: choose(ctx, step_item(from, 0, 1)); break;
        case ui::Key::home: choose(ctx, 0); break;
        case ui::Key::end: choose(ctx, item_count() - 1); break;
        default: return false;
    }
    tell(describe_item(selected_));
    return true;
}

/// Keeps the item, tells the window and repaints.
void SectorMapView::choose(ui::Context& ctx, usize item) {
    selected_ = item < item_count() ? item : npos;
    if (on_select_) {
        on_select_(selected_);
    }
    ctx.invalidate();
}

/// Calls the function only for a new text, so that a move inside one item does no work.
void SectorMapView::tell(const std::string& text) {
    if (text == last_text_) {
        return;
    }
    last_text_ = text;
    if (on_describe_) {
        on_describe_(text);
    }
}

// ---------------------------------------------------------------------------------------------------------------------
// SurfaceMapView

/// Looks the track up by its cylinder and head.
const SurfaceTrack* SurfaceMapView::track_of(usize item) const noexcept {
    const u32 heads = surface_->heads();
    if (item >= item_count()) {
        return nullptr;
    }
    return surface_->track(static_cast<u32>(item / heads), static_cast<u32>(item % heads));
}

/// Puts the disks side by side from the left of the map, the first head on the left.
std::pair<ui::Point, f32> SurfaceMapView::disk_of(u32 head) const noexcept {
    const ui::Rect r = map_rect();
    const f32 heads = static_cast<f32>(surface_->heads());
    const f32 used = diameter_ * heads + disk_gap * (heads - 1.0f);
    const f32 left = r.x + std::max((r.width - used) / 2.0f, 0.0f);
    const f32 radius = diameter_ / 2.0f;
    return {{left + static_cast<f32>(head) * (diameter_ + disk_gap) + radius, r.y + radius}, radius};
}

/// Counts the track sides of the full size of the map.
usize SurfaceMapView::item_count() const noexcept {
    return usize{surface_->cylinders()} * surface_->heads();
}

/// Turns a point into the head of its disk, the cylinder of its ring and the turn from the index mark. The ring of
/// cylinder 0 is at the outer edge.
bool SurfaceMapView::polar(ui::Point p, u32& head, u32& cylinder, f32& turn) const noexcept {
    if (surface_->cylinders() == 0 || diameter_ <= 0) {
        return false;
    }
    for (u32 h = 0; h < surface_->heads(); ++h) {
        const auto [center, radius] = disk_of(h);
        const f32 dx = p.x - center.x;
        const f32 dy = p.y - center.y;
        const f32 r = std::sqrt(dx * dx + dy * dy);
        const f32 hub = radius * hub_part;
        if (r > radius || r < hub) {
            continue;
        }
        const f32 ring = (radius - hub) / static_cast<f32>(surface_->cylinders());
        head = h;
        cylinder = std::min(static_cast<u32>((radius - r) / ring), surface_->cylinders() - 1);
        // The screen y goes down, so atan2 turns clockwise; a quarter turn puts 0 at the top.
        const f32 a = std::atan2(dy, dx) / (2.0f * std::numbers::pi_v<f32>)+0.25f;
        turn = a - std::floor(a);
        return true;
    }
    return false;
}

/// Finds the spot whose arc holds the turn, on the circle.
const SurfaceSpot* SurfaceMapView::spot_at(const SurfaceTrack& track, f32 turn) noexcept {
    for (const auto& s : track.spots) {
        f32 d = turn - s.angle;
        d -= std::floor(d);
        if (d < s.span) {
            return &s;
        }
    }
    return nullptr;
}

/// Gives the item of the ring under the point.
usize SurfaceMapView::item_at(ui::Point p) const noexcept {
    u32 head = 0;
    u32 cylinder = 0;
    f32 turn = 0;
    if (!polar(p, head, cylinder, turn)) {
        return npos;
    }
    return usize{cylinder} * surface_->heads() + head;
}

/// Names the sector under the point, or the track side when no sector is there.
std::string SurfaceMapView::describe_point(ui::Point p) const {
    u32 head = 0;
    u32 cylinder = 0;
    f32 turn = 0;
    if (!polar(p, head, cylinder, turn)) {
        return {};
    }
    const SurfaceTrack* track = surface_->track(cylinder, head);
    if (track == nullptr) {
        return "Cylinder " + std::to_string(cylinder) + ", head " + std::to_string(head) + ": no data";
    }
    const SurfaceSpot* spot = spot_at(*track, turn);
    if (spot == nullptr) {
        return describe_item(usize{cylinder} * surface_->heads() + head) + "; gap at " + degrees(turn);
    }
    return describe_spot(*track, *spot);
}

/// Gives the sector number, its class, its reads and its place.
std::string SurfaceMapView::describe_spot(const SurfaceTrack& track, const SurfaceSpot& spot) const {
    std::string text = "Cylinder " + std::to_string(track.cylinder) + ", head " + std::to_string(track.head) +
                       ", sector " + std::to_string(spot.sector);
    if (spot.block != ~u64{0}) {
        text += " (block " + std::to_string(spot.block) + ")";
    }
    text += ": ";
    text += to_string(spot.kind);
    if (spot.reads > 0) {
        text += ", " + std::to_string(spot.good_reads) + " of " + std::to_string(spot.reads) +
                (spot.reads == 1 ? " read good" : " reads good");
    }
    text += spot.placed ? ", at " + degrees(spot.angle) : ", place estimated";
    return text;
}

/// Gives the track side, its speed and the count of sectors of each class on it.
std::string SurfaceMapView::describe_item(usize item) const {
    if (item == npos || item >= item_count()) {
        return {};
    }
    const u32 heads = surface_->heads();
    const auto cylinder = static_cast<u32>(item / heads);
    const auto head = static_cast<u32>(item % heads);
    std::string text = "Cylinder " + std::to_string(cylinder) + ", head " + std::to_string(head);
    const SurfaceTrack* track = surface_->track(cylinder, head);
    if (track == nullptr) {
        return text + ": no data";
    }
    if (track->spots.empty()) {
        return text + ": " + to_string(SectorClass::unformatted);
    }
    std::array<u32, kSectorClassCount> counts{};
    for (const auto& s : track->spots) {
        ++counts[static_cast<usize>(s.kind)];
    }
    text += ": " + std::to_string(track->spots.size()) + " sectors";
    for (usize i = 0; i < counts.size(); ++i) {
        if (counts[i] != 0) {
            text += ", " + std::to_string(counts[i]) + " " + to_string(static_cast<SectorClass>(i));
        }
    }
    if (track->rpm > 0) {
        text += ", " + std::to_string(static_cast<int>(std::lround(track->rpm))) + " rpm";
    }
    return text;
}

/// Fits the disks in the width, keeps them within max_diameter and a part of the available height.
f32 SurfaceMapView::map_height(ui::Context& ctx, f32 width, f32 available_height) {
    const f32 heads = static_cast<f32>(surface_->heads());
    f32 d = std::min((width - disk_gap * (heads - 1.0f)) / heads, max_diameter);
    if (available_height > 0) {
        d = std::min(d, available_height * 0.6f);
    }
    diameter_ = std::max(d, 80.0f);
    return diameter_ + 6.0f + ctx.theme().metrics.caption_size + 6.0f;
}

/// Paints each disk: a field color, one arc for each spot in its ring, the index mark, the ring of the selection and
/// the label of the head.
void SurfaceMapView::paint_map(ui::Painter& p, ui::Context& ctx, const ui::Rect& /*area*/) const {
    const ui::Palette& c = ctx.theme().colors;
    const u32 cylinders = std::max<u32>(surface_->cylinders(), 1);
    for (u32 h = 0; h < surface_->heads(); ++h) {
        const auto [center, radius] = disk_of(h);
        const f32 hub = radius * hub_part;
        const f32 ring = (radius - hub) / static_cast<f32>(cylinders);
        const f32 width = ring > 3.0f ? ring - 0.6f : ring;
        p.fill_circle(center, radius, c.control);
        // Two passes: the sectors of low rank first, then the errors with a wider stroke on top, so that one bad
        // sector of a thin ring stays visible.
        const f32 error_width = std::max(width, 5.0f);
        for (int pass = 0; pass < 2; ++pass) {
            for (u32 cyl = 0; cyl < cylinders; ++cyl) {
                const SurfaceTrack* track = surface_->track(cyl, h);
                const f32 mid = radius - ring * (static_cast<f32>(cyl) + 0.5f);
                if (track == nullptr || track->spots.empty()) {
                    if (pass == 0 && track != nullptr) {
                        p.stroke_circle(center, mid, {class_color(SectorClass::unformatted), width});
                    }
                    continue;
                }
                for (const auto& s : track->spots) {
                    const bool error = sector_class_rank(s.kind) >= kErrorRank;
                    if (error != (pass == 1)) {
                        continue;
                    }
                    const f32 sweep = s.span * 360.0f;
                    const f32 gap = sweep > 4.0f ? 0.8f : 0.0f;
                    p.stroke_arc(center, mid, s.angle * 360.0f - 90.0f + gap / 2.0f, std::max(sweep - gap, 0.5f),
                                 {class_color(s.kind), error ? error_width : width});
                }
            }
        }
        p.fill_circle(center, hub - 2.0f, c.surface);
        p.stroke_circle(center, radius, {c.line_strong, 1});
        // The index mark at the top.
        p.fill_rect({center.x - 1.5f, center.y - radius - 6.0f, 3.0f, 6.0f}, c.text);
        if (selected() != npos && selected() % surface_->heads() == h) {
            const auto cyl = static_cast<f32>(selected() / surface_->heads());
            const ui::Stroke mark{focused() ? c.focus : c.accent, 1.5f};
            p.stroke_circle(center, radius - ring * cyl, mark);
            p.stroke_circle(center, radius - ring * (cyl + 1.0f), mark);
        }
        const std::string label = "Head " + std::to_string(h);
        const auto& run = ctx.font().shape(label, caption_style(ctx.theme()));
        p.draw_text(run, {center.x - run.width / 2.0f, center.y + radius + 6.0f + run.ascent}, c.text_muted);
    }
}

/// Moves along the cylinders with left and right, and between the heads with up and down.
usize SurfaceMapView::step_item(usize item, int dx, int dy) const noexcept {
    const usize heads = surface_->heads();
    const usize count = item_count();
    if (count == 0) {
        return npos;
    }
    usize cyl = item / heads;
    usize head = item % heads;
    if (dx < 0 && cyl > 0) {
        --cyl;
    } else if (dx > 0 && (cyl + 1) * heads < count) {
        ++cyl;
    }
    if (dy < 0 && head > 0) {
        --head;
    } else if (dy > 0 && head + 1 < heads) {
        ++head;
    }
    return cyl * heads + head;
}

// ---------------------------------------------------------------------------------------------------------------------
// CellMapView

namespace {

/// The band of a cell that no band holds.
constexpr u32 kNoBand = ~u32{0};

/// The colors of the tracks layer, used in turn. Red is left out: it tells an error on the other layers.
constexpr std::array<u32, 8> kTrackColors{0x58A6FF, 0x3FB950, 0xD29922, 0xBC8CFF,
                                          0xF0883E, 0x2EA0A0, 0xDB61A2, 0x6E7681};

/// The most tracks that the legend of the tracks layer names.
constexpr usize kLegendTracks = 24;

}  // namespace

/// Gives the names of the layers: the file layer only when the map has one.
std::vector<std::string> CellMapView::choices(Setting setting) const {
    if (setting != Setting::layer) {
        return {};
    }
    std::vector<std::string> out{"Sector state", "Tracks"};
    if (linear_->has_files()) {
        out.emplace_back("Files (" + linear_->file_system() + ")");
    }
    return out;
}

/// Keeps the layer, then makes the cells and the legend again at the next layout.
void CellMapView::set_choice(Setting setting, usize index) {
    if (setting != Setting::layer) {
        return;
    }
    const usize count = linear_->has_files() ? 3 : 2;
    const auto next = static_cast<Layer>(std::min(index, count - 1));
    if (next == layer_) {
        return;
    }
    layer_ = next;
    const u64 per_cell = per_cell_;
    per_cell_ = 0;
    if (per_cell != 0) {
        build_cells(per_cell);
    }
    reset_layout();
}

/// Gives a palette color in turn.
ui::Color CellMapView::track_color(usize band) noexcept {
    return ui::Color::hex(kTrackColors[band % kTrackColors.size()]);
}

/// Gives the color of the band on the tracks layer, else the color of the class of the cell.
ui::Color CellMapView::cell_color(usize cell) const noexcept {
    if (layer_ == Layer::tracks) {
        const u32 band = cell < cell_bands_.size() ? cell_bands_[cell] : kNoBand;
        return band == kNoBand ? class_color(SectorClass::gap) : track_color(band);
    }
    const ui::Color color = class_color(cells_[cell]);
    return cell < cell_shade_.size() && cell_shade_[cell] != 0 ? color.with_alpha(0.6f) : color;
}

/// Gives the classes of the file layer when it is shown, else the classes of the sector state.
const std::vector<SectorClass>& CellMapView::layer_classes() const noexcept {
    return layer_ == Layer::files && linear_->has_files() ? linear_->usage() : linear_->blocks();
}

/// Gives the color of the track of the block, else of its class, with the shade of its file on the file layer.
ui::Color CellMapView::block_color(u64 block) const noexcept {
    if (layer_ == Layer::tracks) {
        const MapBand* band = linear_->band_at(block);
        return band == nullptr ? class_color(SectorClass::gap)
                               : track_color(static_cast<usize>(band - linear_->bands().data()));
    }
    const SectorClass c = layer_classes()[block];
    const ui::Color color = class_color(c);
    if (c == SectorClass::file && !file_shades_.empty()) {
        if (const MapFile* f = linear_->file_at(block); f != nullptr) {
            return file_shades_[static_cast<usize>(f - linear_->files().data())] != 0 ? color.with_alpha(0.6f) : color;
        }
    }
    return color;
}

/// Gives the band on the tracks layer, else the class (and the shade of the file on the file layer).
u32 CellMapView::block_key(u64 block) const noexcept {
    if (layer_ == Layer::tracks) {
        const MapBand* band = linear_->band_at(block);
        return band == nullptr ? kNoBand : static_cast<u32>(band - linear_->bands().data());
    }
    const SectorClass c = layer_classes()[block];
    u32 shade = 0;
    if (c == SectorClass::file && !file_shades_.empty()) {
        if (const MapFile* f = linear_->file_at(block); f != nullptr) {
            shade = file_shades_[static_cast<usize>(f - linear_->files().data())];
        }
    }
    return static_cast<u32>(c) * 2 + shade;
}

/// Tells if the class of the block is an error on the sector state layer.
bool CellMapView::block_error(u64 block) const noexcept {
    return layer_ == Layer::state && sector_class_rank(linear_->blocks()[block]) >= kErrorRank;
}

/// Gives the band on the tracks layer, else the class.
u32 CellMapView::cell_key(usize cell) const noexcept {
    if (layer_ == Layer::tracks) {
        return cell < cell_bands_.size() ? cell_bands_[cell] : kNoBand;
    }
    const u32 shade = cell < cell_shade_.size() ? cell_shade_[cell] : 0;
    return static_cast<u32>(cells_[cell]) * 2 + shade;
}

/// Tells if the class of the cell is an error on the sector state layer.
bool CellMapView::cell_error(usize cell) const noexcept {
    return layer_ == Layer::state && sector_class_rank(cells_[cell]) >= kErrorRank;
}

/// Gives the classes of the shown layer with their counts, or one entry for each track.
void CellMapView::build_legend() {
    if (layer_ == Layer::tracks) {
        const auto& bands = linear_->bands();
        for (usize i = 0; i < bands.size() && i < kLegendTracks; ++i) {
            add_legend(track_color(i), bands[i].label);
        }
        if (bands.size() > kLegendTracks) {
            add_legend(class_color(SectorClass::gap),
                       std::to_string(bands.size() - kLegendTracks) + " more tracks (point at them)");
        }
        return;
    }
    if (layer_ == Layer::files) {
        const auto& counts = linear_->usage_counts();
        for (usize i = 0; i < kSectorClassCount; ++i) {
            if (counts[i] != 0) {
                const auto c = static_cast<SectorClass>(i);
                add_legend(class_color(c), std::string(to_string(c)) + ": " + grouped(counts[i]));
            }
        }
        return;
    }
    SectorMapView::build_legend();
}

/// Computes the class of each cell and the cell of each band, once for each count of sectors in a cell.
void CellMapView::build_cells(u64 per_cell) {
    per_cell = std::max<u64>(per_cell, 1);
    if (per_cell == per_cell_) {
        return;
    }
    per_cell_ = per_cell;
    const u64 count = (linear_->size() + per_cell - 1) / per_cell;
    cells_.resize(count);
    const bool files = layer_ == Layer::files && linear_->has_files();
    for (u64 i = 0; i < count; ++i) {
        cells_[i] = files ? linear_->worst_use(i * per_cell, per_cell) : linear_->worst(i * per_cell, per_cell);
    }
    // The band of the first sector of each cell, in one pass over the bands in order.
    cell_bands_.assign(count, kNoBand);
    const auto& bands = linear_->bands();
    usize b = 0;
    for (u64 i = 0; i < count && !bands.empty(); ++i) {
        const u64 first = i * per_cell;
        while (b < bands.size() && bands[b].first + bands[b].count <= first) {
            ++b;
        }
        if (b == bands.size()) {
            break;
        }
        if (bands[b].first <= first) {
            cell_bands_[i] = static_cast<u32>(b);
        }
    }
    // On the file layer, the shade of the file of each cell: two files side by side have two shades.
    if (files && file_shades_.empty()) {
        file_shades_.resize(linear_->files().size(), 0);
        u8 shade = 0;
        for (usize i = 0; i < file_shades_.size(); ++i) {
            if (!linear_->files()[i].folder) {
                file_shades_[i] = shade;
                shade ^= 1;
            }
        }
    }
    cell_shade_.assign(files ? count : 0, 0);
    for (u64 i = 0; i < cell_shade_.size(); ++i) {
        if (cells_[i] == SectorClass::file) {
            if (const MapFile* f = linear_->file_at(i * per_cell); f != nullptr) {
                cell_shade_[i] = file_shades_[static_cast<usize>(f - linear_->files().data())];
            }
        }
    }
    band_cells_.clear();
    for (const auto& band : bands) {
        band_cells_.push_back(band.first / per_cell);
    }
    // The index marks: the indexes that do not start a band, which has a track mark already.
    index_marks_.clear();
    usize next_band = 0;
    for (const auto& index : linear_->indexes()) {
        while (next_band < bands.size() && bands[next_band].first < index.first) {
            ++next_band;
        }
        if (next_band >= bands.size() || bands[next_band].first != index.first) {
            index_marks_.push_back(index.first);
        }
    }
    if (selected() >= cells_.size()) {
        select(npos);
    }
}

/// Describes the cell under the point.
std::string CellMapView::describe_point(ui::Point p) const {
    return describe_item(item_at(p));
}

/// Gives the addresses of the cell, the track of its first sector and its class.
std::string CellMapView::describe_item(usize item) const {
    if (item == npos || item >= cells_.size()) {
        return {};
    }
    const u64 first = item * per_cell_;
    const u64 last = std::min<u64>(first + per_cell_, linear_->size()) - 1;
    const s64 base = linear_->first_address();
    std::string text = "LBA " + std::to_string(base + static_cast<s64>(first));
    if (last != first) {
        text += " to " + std::to_string(base + static_cast<s64>(last));
    }
    if (const MapBand* band = linear_->band_at(first); band != nullptr) {
        const MapIndex* index = linear_->index_at(first);
        text += " (" + band->label + (index != nullptr ? ", index " + std::to_string(index->number) : "") + ")";
    }
    text += ": ";
    text += to_string(cells_[item]);
    if (last != first) {
        // Name the other classes in the cell, so that one bad sector in a large cell is easy to find.
        const bool files = layer_ == Layer::files && linear_->has_files();
        const auto& classes = files ? linear_->usage() : linear_->blocks();
        std::array<u32, kSectorClassCount> counts{};
        for (u64 b = first; b <= last; ++b) {
            ++counts[static_cast<usize>(classes[b])];
        }
        std::string rest;
        for (usize i = 0; i < counts.size(); ++i) {
            if (counts[i] != 0) {
                rest += (rest.empty() ? "" : ", ") + std::to_string(counts[i]) + " " +
                        to_string(static_cast<SectorClass>(i));
            }
        }
        text += " (" + rest + ")";
    }
    if (layer_ == Layer::files) {
        // Name the file or the folder of the first sector of the cell that one holds.
        for (u64 b = first; b <= last; ++b) {
            if (const MapFile* f = linear_->file_at(b); f != nullptr) {
                text += ", " + std::string(f->folder ? "folder " : "file ") + f->path;
                break;
            }
        }
    }
    return text;
}

// ---------------------------------------------------------------------------------------------------------------------
// LinearMapView

/// Gives the rectangle of a cell from its row and column.
ui::Rect LinearMapView::cell_rect(usize cell) const noexcept {
    const ui::Rect r = map_rect();
    const usize cols = std::max<u32>(columns_, 1);
    return {r.x + static_cast<f32>(cell % cols) * cell_pitch, r.y + static_cast<f32>(cell / cols) * cell_pitch,
            cell_pitch - 1.0f, cell_pitch - 1.0f};
}

/// Finds the row and the column of the point.
usize LinearMapView::item_at(ui::Point p) const noexcept {
    const ui::Rect r = map_rect();
    if (p.x < r.x || p.y < r.y || columns_ == 0) {
        return npos;
    }
    const auto col = static_cast<usize>((p.x - r.x) / cell_pitch);
    const auto row = static_cast<usize>((p.y - r.y) / cell_pitch);
    if (col >= columns_) {
        return npos;
    }
    const usize cell = row * columns_ + col;
    return cell < cells().size() ? cell : npos;
}

/// Gives the columns for the width and the sectors of a cell for max_rows.
f32 LinearMapView::map_height(ui::Context& /*ctx*/, f32 width, f32 /*available_height*/) {
    columns_ = static_cast<u32>(std::max(std::floor(width / cell_pitch), 1.0f));
    const u64 blocks = linear().size();
    const u64 capacity = u64{columns_} * max_rows;
    build_cells((blocks + capacity - 1) / capacity);
    const u64 rows = (cells().size() + columns_ - 1) / columns_;
    return static_cast<f32>(std::max<u64>(rows, 1)) * cell_pitch;
}

/// Paints each cell in its color, a mark on the first cell of each track, and the selection.
void LinearMapView::paint_map(ui::Painter& p, ui::Context& ctx, const ui::Rect& /*area*/) const {
    const ui::Palette& c = ctx.theme().colors;
    for (usize i = 0; i < cells().size(); ++i) {
        const ui::Rect r = cell_rect(i);
        p.fill_rect(r, c.control);
        p.fill_rect(r, cell_color(i));
    }
    for (const usize cell : band_cells()) {
        if (cell < cells().size()) {
            const ui::Rect r = cell_rect(cell);
            p.fill_rect({r.x - 1.5f, r.y - 1.0f, 3.0f, cell_pitch + 1.0f}, c.text);
        }
    }
    // An index mark is half as high as a track mark, in the accent color.
    for (const u64 block : index_marks()) {
        const auto cell = static_cast<usize>(block / sectors_per_cell());
        if (cell < cells().size()) {
            const ui::Rect r = cell_rect(cell);
            p.fill_rect({r.x - 1.5f, r.y - 1.0f, 3.0f, cell_pitch / 2.0f + 2.0f}, c.accent);
        }
    }
    if (selected() != npos && selected() < cells().size()) {
        const ui::Rect r = cell_rect(selected());
        p.stroke_rect({r.x - 1.0f, r.y - 1.0f, r.width + 2.0f, r.height + 2.0f}, {focused() ? c.focus : c.accent, 2});
    }
}

/// Moves one cell left or right, or one row up or down, within the cells.
usize LinearMapView::step_item(usize item, int dx, int dy) const noexcept {
    if (cells().empty()) {
        return npos;
    }
    s64 next = static_cast<s64>(item) + dx + static_cast<s64>(dy) * columns_;
    next = std::clamp<s64>(next, 0, static_cast<s64>(cells().size()) - 1);
    return static_cast<usize>(next);
}

// ---------------------------------------------------------------------------------------------------------------------
// DiscMapView

namespace {

/// The height of the line of the disc name under the disc, in pixels.
constexpr f32 kDiscLabel = 24.0f;

/// Gives the turn (0 to 1, from the top, clockwise) of a point around a center.
f32 turn_of(ui::Point p, ui::Point center) noexcept {
    // The screen y goes down, so atan2 turns clockwise; a quarter turn puts 0 at the top.
    const f32 a = std::atan2(p.y - center.y, p.x - center.x) / (2.0f * std::numbers::pi_v<f32>)+0.25f;
    return a - std::floor(a);
}

}  // namespace

/// Keeps the map and finds the spiral of its disc.
DiscMapView::DiscMapView(const LinearMap& map) : CellMapView(map), spiral_(disc_spiral(map)) {}

/// Tells that the radius is to scale, and where the angle comes from.
std::string DiscMapView::hint() const {
    return std::string(
               "To scale: each sector is at its place on the spiral, from the center to the edge. The radius "
               "is near the real one; ") +
           (spiral_.measured() ? "the angle was measured from the drive (DPM), from the gray mark at the top. "
                               : "the angle is an estimate. ") +
           "Black marks show where each track starts, short colored marks the other track indexes.";
}

/// Adds the angle setting for a map with DPM data; the layers come from CellMapView.
std::vector<std::string> DiscMapView::choices(Setting setting) const {
    if (setting == Setting::angle) {
        return linear().has_dpm() ? std::vector<std::string>{"Measured (DPM)", "Estimated"}
                                  : std::vector<std::string>{};
    }
    return CellMapView::choices(setting);
}

/// Gives 0 for measured angles and 1 for estimated angles, else the layer.
usize DiscMapView::choice(Setting setting) const noexcept {
    if (setting == Setting::angle) {
        return spiral_.measured() ? 0 : 1;
    }
    return CellMapView::choice(setting);
}

/// Makes the spiral with or without the measured angles, and the grid again at the next layout.
void DiscMapView::set_choice(Setting setting, usize index) {
    if (setting != Setting::angle) {
        CellMapView::set_choice(setting, index);
        return;
    }
    const bool measured = index == 0 && linear().has_dpm();
    if (measured == spiral_.measured()) {
        return;
    }
    spiral_ = disc_spiral(linear(), measured);
    raster_.blocks.clear();
    reset_layout();
}

/// Puts the disc at the middle of the width, at the top of the map.
std::pair<ui::Point, f32> DiscMapView::disc() const noexcept {
    const ui::Rect r = map_rect();
    const f32 radius = diameter_ / 2.0f;
    return {{r.x + r.width / 2.0f, r.y + radius}, radius};
}

/// Turns the radius and the turn of the block into a point; turn 0 is at the top.
ui::Point DiscMapView::block_point(u64 block) const noexcept {
    const auto [center, radius] = disc();
    const auto r = static_cast<f32>(spiral_.radius(block)) * scale();
    const f32 a = (static_cast<f32>(spiral_.turn(block)) - 0.25f) * 2.0f * std::numbers::pi_v<f32>;
    return {center.x + r * std::cos(a), center.y + r * std::sin(a)};
}

/// Gives the point of the middle block of the cell.
ui::Point DiscMapView::cell_point(usize cell) const noexcept {
    if (cell >= cells().size()) {
        return disc().first;
    }
    const u64 first = cell * sectors_per_cell();
    const u64 last = std::min<u64>(first + sectors_per_cell(), linear().size()) - 1;
    return block_point((first + last) / 2);
}

/// Turns the point into a radius in mm and a turn, then into the sector of the track there.
usize DiscMapView::item_at(ui::Point p) const noexcept {
    if (cells().empty() || diameter_ <= 0) {
        return npos;
    }
    const auto [center, radius] = disc();
    const f32 dx = p.x - center.x;
    const f32 dy = p.y - center.y;
    const f64 r_mm = std::sqrt(dx * dx + dy * dy) / scale();
    if (r_mm < spiral_.inner_mm || r_mm > spiral_.outer_mm) {
        return npos;
    }
    const f64 block = spiral_.block_at(r_mm, turn_of(p, center));
    if (block < 0 || block >= static_cast<f64>(linear().size())) {
        return npos;
    }
    return std::min<usize>(static_cast<usize>(block) / sectors_per_cell(), cells().size() - 1);
}

/// Fits the disc, puts the sectors into at most max_cells cells, and makes the grid of the shown layer again when
/// the diameter or the layer changed.
f32 DiscMapView::map_height(ui::Context& /*ctx*/, f32 width, f32 /*available_height*/) {
    diameter_ = std::max(std::min(width, max_diameter), 120.0f);
    build_cells((linear().size() + max_cells - 1) / max_cells);
    if (diameter_ != raster_diameter_ || cell_layer() != raster_layer_ || raster_.blocks.empty()) {
        raster_diameter_ = diameter_;
        raster_layer_ = cell_layer();
        const f32 band_px = static_cast<f32>(spiral_.outer_mm - spiral_.inner_mm) * scale();
        const auto rings = static_cast<u32>(std::max(band_px / ring_px, 1.0f));
        raster_ = raster_disc(spiral_, layer_classes(), rings, angle_cells);
    }
    return diameter_ + kDiscLabel;
}

/// Paints the disc: the body, the runs of grid cells of one color in each ring (errors in a second pass, wider), the
/// marks of the tracks and the indexes, the selection, the hole and the name of the disc.
void DiscMapView::paint_map(ui::Painter& p, ui::Context& ctx, const ui::Rect& /*area*/) const {
    const ui::Palette& c = ctx.theme().colors;
    const auto [center, radius] = disc();
    const f32 k = scale();
    const auto r0 = static_cast<f32>(spiral_.inner_mm) * k;
    const auto r1 = static_cast<f32>(spiral_.outer_mm) * k;
    p.fill_circle(center, radius, c.control);
    p.stroke_circle(center, radius, {c.line_strong, 1});

    const u32 rings = raster_.rings;
    const u32 angles = raster_.angles;
    const f32 ring_w = rings == 0 ? 0.0f : (r1 - r0) / static_cast<f32>(rings);
    const f32 sweep_cell = 360.0f / static_cast<f32>(std::max<u32>(angles, 1));
    for (int pass = 0; pass < 2; ++pass) {
        for (u32 ring = 0; ring < rings; ++ring) {
            const f32 mid = r0 + ring_w * (static_cast<f32>(ring) + 0.5f);
            // Join the grid cells of one color in a run, so that a ring takes a few arcs.
            u32 a = 0;
            while (a < angles) {
                const u32 block = raster_.at(ring, a);
                if (block == DiscRaster::none) {
                    ++a;
                    continue;
                }
                const u32 key = block_key(block);
                const bool error = block_error(block);
                u32 end = a + 1;
                while (end < angles && raster_.at(ring, end) != DiscRaster::none &&
                       block_key(raster_.at(ring, end)) == key) {
                    ++end;
                }
                if (error == (pass == 1)) {
                    p.stroke_arc(center, mid, static_cast<f32>(a) * sweep_cell - 90.0f,
                                 static_cast<f32>(end - a) * sweep_cell,
                                 {block_color(block), error ? std::max(ring_w + 2.0f, 4.0f) : ring_w + 0.3f});
                }
                a = end;
            }
        }
    }

    // A radial line at a block: across a few rings, from the radius of the block outward.
    const auto mark = [&](u64 block, f32 length, ui::Color color) {
        if (block >= linear().size()) {
            return;
        }
        const auto r = static_cast<f32>(spiral_.radius(block)) * k;
        const f32 a = (static_cast<f32>(spiral_.turn(block)) - 0.25f) * 2.0f * std::numbers::pi_v<f32>;
        p.stroke_line({center.x + (r - 1.0f) * std::cos(a), center.y + (r - 1.0f) * std::sin(a)},
                      {center.x + (r + length) * std::cos(a), center.y + (r + length) * std::sin(a)}, {color, 2.5f});
    };
    for (const auto& band : linear().bands()) {
        mark(band.first, 8.0f, c.text);
    }
    for (const u64 block : index_marks()) {
        mark(block, 5.0f, c.accent);
    }

    if (selected() != npos && selected() < cells().size()) {
        p.stroke_circle(cell_point(selected()), 5.0f, {focused() ? c.focus : c.accent, 2.0f});
    }

    // The clamping area and the center hole.
    p.stroke_circle(center, r0 - 1.0f, {c.line_strong, 1});
    p.fill_circle(center, hole_mm * k, c.surface);
    p.stroke_circle(center, hole_mm * k, {c.line_strong, 1});
    // Turn 0 of the spiral at the top, gray: the disc has no mark at the real start.
    p.fill_rect({center.x - 1.0f, center.y - r0 - 2.0f, 2.0f, 6.0f}, c.text_muted);

    std::string label = linear().disc_media();
    if (!label.empty()) {
        const u64 capacity = std::max<u64>(linear().disc_capacity(), 1);
        if (linear().size() < capacity) {
            const auto used =
                static_cast<int>(std::lround(100.0 * static_cast<f64>(linear().size()) / static_cast<f64>(capacity)));
            label += ", " + std::to_string(used) + "% used";
        }
        const auto last_mm = spiral_.radius(linear().size() == 0 ? 0 : linear().size() - 1);
        const auto tenths = static_cast<int>(std::lround(last_mm * 10.0));
        label += ", last sector at " + std::to_string(tenths / 10) + "." + std::to_string(tenths % 10) + " mm";
        label += spiral_.measured() ? ", measured angles" : "";
        const auto& run = ctx.font().shape(label, caption_style(ctx.theme()));
        p.draw_text(run, {center.x - run.width / 2.0f, center.y + radius + 6.0f + run.ascent}, c.text_muted);
    }
}

/// Moves one cell along the track with left and right, and to the sector one grid ring out (up) or in (down).
usize DiscMapView::step_item(usize item, int dx, int dy) const noexcept {
    if (cells().empty()) {
        return npos;
    }
    if (dy == 0 || raster_.rings == 0) {
        return static_cast<usize>(
            std::clamp<s64>(static_cast<s64>(item) + dx, 0, static_cast<s64>(cells().size()) - 1));
    }
    const usize cell = std::min(item, cells().size() - 1);
    const u64 block = (cell * sectors_per_cell() + std::min<u64>((cell + 1) * sectors_per_cell(), linear().size())) / 2;
    const f64 ring_mm = (spiral_.outer_mm - spiral_.inner_mm) / raster_.rings;
    const f64 r = std::clamp(spiral_.radius(block) - dy * ring_mm, spiral_.inner_mm, spiral_.outer_mm);
    const f64 next = std::clamp(spiral_.block_at(r, spiral_.turn(block)), 0.0, static_cast<f64>(linear().size() - 1));
    return std::min<usize>(static_cast<usize>(next) / sectors_per_cell(), cells().size() - 1);
}

// ---------------------------------------------------------------------------------------------------------------------
// FluxHistogramView

/// Keeps the histogram and the label, and asks for nothing: the window repaints after the selection.
void FluxHistogramView::set_histogram(const fs::FluxHistogram* histogram, f32 cell_us, std::string label) {
    histogram_ = histogram;
    cell_us_ = cell_us;
    label_ = std::move(label);
}

/// Takes the available width and the fixed height.
ui::Size FluxHistogramView::measure_content(ui::Context& /*ctx*/, ui::Size available) {
    return {available.width, view_height};
}

/// Paints the frame, the label, the bars on a square-root scale (so that small peaks of a damaged track show), the
/// dashed marks at 2, 3 and 4 cells, and the axis with a label for each 2 µs.
void FluxHistogramView::paint(ui::Painter& p, ui::Context& ctx) const {
    const ui::Palette& c = ctx.theme().colors;
    const ui::Rect& b = bounds();
    const auto style = caption_style(ctx.theme());
    const f32 axis = ctx.theme().metrics.caption_size + 6.0f;
    const ui::Rect plot{b.x, b.y + axis, b.width, b.height - 2.0f * axis};
    p.fill_rect(plot, c.control, 4.0f);
    const auto& title =
        ctx.font().shape(label_.empty() ? std::string("Select a track to see its flux") : label_, style);
    p.draw_text(title, {b.x, b.y + title.ascent}, label_.empty() ? c.text_muted : c.text);
    if (histogram_ == nullptr) {
        return;
    }
    u32 top = 0;
    for (const u32 v : *histogram_) {
        top = std::max(top, v);
    }
    const f32 bar = plot.width / static_cast<f32>(fs::kFluxHistogramBins);
    if (top > 0) {
        const f32 scale = std::sqrt(static_cast<f32>(top));
        for (usize i = 0; i < histogram_->size(); ++i) {
            const f32 h = std::sqrt(static_cast<f32>((*histogram_)[i])) / scale * (plot.height - 4.0f);
            if (h > 0) {
                p.fill_rect({plot.x + static_cast<f32>(i) * bar, plot.bottom() - h, std::max(bar - 0.5f, 0.5f), h},
                            c.accent);
            }
        }
    }
    if (cell_us_ > 0) {
        for (const f32 cells : {2.0f, 3.0f, 4.0f}) {
            const f32 x = plot.x + cells * cell_us_ / fs::kFluxHistogramBinUs * bar + bar / 2.0f;
            if (x < plot.right()) {
                p.stroke_line({x, plot.y}, {x, plot.bottom()}, {c.text_muted, 1, ui::LineCap::butt, 3});
            }
        }
    }
    for (int us = 0; us <= 12; us += 2) {
        const f32 x = plot.x + static_cast<f32>(us) / fs::kFluxHistogramBinUs * bar;
        const auto& run = ctx.font().shape(std::to_string(us) + (us == 12 ? " \u00B5s" : ""), style);
        p.draw_text(run, {std::min(x, plot.right() - run.width), plot.bottom() + 4.0f + run.ascent}, c.text_muted);
    }
}

}  // namespace dc::dub::app
