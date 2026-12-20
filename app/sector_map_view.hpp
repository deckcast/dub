// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The views of the "Sector map" window (dc::dub::SectorMap).
///
/// SectorMapView is the base class. It keeps the map, the selected item and the item under the pointer, paints the
/// legend (a color swatch, the name and the count of each class of the map) under the map, gives the text of an item
/// to the window and to screen readers, and moves the selection with the arrow keys. The subclasses draw the map and
/// find the item at a point:
///
/// - SurfaceMapView draws a floppy disk as flux tools do: one disk for each head, one ring for each cylinder
///   (cylinder 0 at the outer edge), one arc for each sector at its angle from the index mark (at the top, turning
///   clockwise). An item is a track side; the pointer also names the sector under it.
/// - LinearMapView draws the sectors of a disc as a grid of cells in the order of their addresses. One cell holds
///   one or more sectors and shows the class of the highest rank among them. The first cell of each track has a mark.
///
/// FluxHistogramView draws the flux histogram of a track side.

#include <deckcast/base/types.hpp>
#include <deckcast/dub/sector_map.hpp>
#include <deckcast/ui/ui.hpp>

#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace dc::dub::app {

/// The base class of the views of a sector map.
class SectorMapView : public ui::Widget {
public:
    /// The index of no item.
    static constexpr usize npos = static_cast<usize>(-1);

    /// Gives the color of a class: one color for each class, in light and dark themes.
    [[nodiscard]] static ui::Color class_color(SectorClass c) noexcept;

    /// Sets the function to call when the text of the item under the pointer or of the selection changes.
    void on_describe(std::function<void(const std::string&)> fn) { on_describe_ = std::move(fn); }
    /// Sets the function to call when the user selects an item, with its index.
    void on_select(std::function<void(usize)> fn) { on_select_ = std::move(fn); }
    /// Selects an item by its index, or nothing with npos. It calls neither function.
    void select(usize item) noexcept { selected_ = item < item_count() ? item : npos; }
    /// Gives the index of the selected item, or npos.
    [[nodiscard]] usize selected() const noexcept { return selected_; }
    /// Gives the map.
    [[nodiscard]] const SectorMap& map() const noexcept { return *map_; }

    /// Gives the count of items that the selection can take.
    [[nodiscard]] virtual usize item_count() const noexcept = 0;
    /// Gives the item at a point in window coordinates, or npos.
    [[nodiscard]] virtual usize item_at(ui::Point p) const noexcept = 0;
    /// Gives the text of a point: the item and the sector under it, or an empty text.
    [[nodiscard]] virtual std::string describe_point(ui::Point p) const = 0;
    /// Gives the text of an item, or an empty text for npos.
    [[nodiscard]] virtual std::string describe_item(usize item) const = 0;

    /// The view takes the keyboard focus.
    [[nodiscard]] bool focusable() const noexcept override { return true; }
    /// Gives the name for screen readers.
    [[nodiscard]] std::string accessible_name() const override { return "Sector map"; }
    /// Gives the selected item for screen readers.
    [[nodiscard]] std::string accessible_value() const override { return describe_item(selected_); }

protected:
    /// Keeps the map. The map must live longer than the view.
    explicit SectorMapView(const SectorMap& map) : map_(&map) {}

    /// Gives the height of the map for a width.
    [[nodiscard]] virtual f32 map_height(ui::Context& ctx, f32 width, f32 available_height) = 0;
    /// Paints the map in a rectangle.
    virtual void paint_map(ui::Painter& painter, ui::Context& ctx, const ui::Rect& area) const = 0;
    /// Gives the item after a step of an arrow key: dx is -1 or 1 for left and right, dy for up and down.
    [[nodiscard]] virtual usize step_item(usize item, int dx, int dy) const noexcept = 0;

    /// Gives the rectangle of the map in window coordinates (the bounds without the legend).
    [[nodiscard]] ui::Rect map_rect() const noexcept { return {bounds().x, bounds().y, bounds().width, map_height_}; }

    /// Takes the available width, the height of the map and the height of the legend.
    ui::Size measure_content(ui::Context& ctx, ui::Size available) final;
    /// Lays the map and the legend out again when the parent gives a width that measure_content() did not see (for
    /// example a root that arranges its content without a measure).
    void arrange_content(ui::Context& ctx) final;
    /// Paints the map, then the legend.
    void paint(ui::Painter& painter, ui::Context& ctx) const final;
    /// Describes the point under the pointer, and selects the item under a click.
    bool on_pointer(ui::Context& ctx, const ui::PointerEvent& event) final;
    /// Moves the selection with the arrow keys.
    bool on_key(ui::Context& ctx, const ui::KeyEvent& event) final;

private:
    /// One entry of the legend: a class that the map has, and its text.
    struct LegendEntry {
        SectorClass kind{SectorClass::good};  ///< The class.
        std::string text;                     ///< The name and the count, for example "Bad data CRC: 3".
    };

    /// Makes the legend entries of the classes with sectors, in the order of the classes.
    void build_legend();
    /// Gives the height of the legend for a width, and keeps the place of each entry.
    f32 lay_out_legend(ui::Context& ctx, f32 width);
    /// Paints the legend under the map.
    void paint_legend(ui::Painter& painter, ui::Context& ctx) const;
    /// Sets the selection, calls the functions and repaints.
    void choose(ui::Context& ctx, usize item);
    /// Calls the describe function with a text when it changed.
    void tell(const std::string& text);

    const SectorMap* map_;
    usize selected_{npos};
    f32 map_height_{0};
    f32 measured_width_{-1.0f};  ///< The width of the last layout of the map and the legend.
    std::vector<LegendEntry> legend_;
    std::vector<ui::Point> legend_places_;  ///< The top left of each entry, from the top left of the legend.
    std::string last_text_;
    std::function<void(const std::string&)> on_describe_;
    std::function<void(usize)> on_select_;
};

/// The disk surface view of a SurfaceMap. An item is a track side: cylinder × heads + head.
class SurfaceMapView final : public SectorMapView {
public:
    /// The largest diameter of one disk, in pixels.
    static constexpr f32 max_diameter = 380.0f;
    /// The radius of the hub (no tracks) as a part of the radius of the disk.
    static constexpr f32 hub_part = 0.28f;
    /// The space between two disks and under the disks for the head label, in pixels.
    static constexpr f32 disk_gap = 28.0f;

    /// Makes a view of a map. The map must live longer than the view.
    explicit SurfaceMapView(const SurfaceMap& map) : SectorMapView(map), surface_(&map) {}

    /// Gives the track side of an item, or nullptr.
    [[nodiscard]] const SurfaceTrack* track_of(usize item) const noexcept;
    /// Gives the center of the disk of a head and its radius, in window coordinates.
    [[nodiscard]] std::pair<ui::Point, f32> disk_of(u32 head) const noexcept;

    /// Gives cylinders × heads.
    [[nodiscard]] usize item_count() const noexcept override;
    /// Finds the disk, the ring and so the track side at a point.
    [[nodiscard]] usize item_at(ui::Point p) const noexcept override;
    /// Names the track side and the sector at a point.
    [[nodiscard]] std::string describe_point(ui::Point p) const override;
    /// Names a track side, its speed and the states of its sectors.
    [[nodiscard]] std::string describe_item(usize item) const override;

protected:
    /// Fits the disks side by side in the width, up to max_diameter, with the head labels under them.
    f32 map_height(ui::Context& ctx, f32 width, f32 available_height) override;
    /// Paints each disk: the hub, the rings of arcs, the index mark, the selected ring and the head label.
    void paint_map(ui::Painter& painter, ui::Context& ctx, const ui::Rect& area) const override;
    /// Left and right go to the cylinder before and after; up and down go to the other head.
    [[nodiscard]] usize step_item(usize item, int dx, int dy) const noexcept override;

private:
    /// Finds the head, the cylinder and the turn (0 to 1 from the index mark) of a point; false outside the tracks.
    [[nodiscard]] bool polar(ui::Point p, u32& head, u32& cylinder, f32& turn) const noexcept;
    /// Gives the spot at a turn of a track, or nullptr.
    [[nodiscard]] static const SurfaceSpot* spot_at(const SurfaceTrack& track, f32 turn) noexcept;
    /// Gives the text of one spot of a track.
    [[nodiscard]] std::string describe_spot(const SurfaceTrack& track, const SurfaceSpot& spot) const;

    const SurfaceMap* surface_;
    f32 diameter_{0};  ///< The diameter of one disk after the last layout.
};

/// The grid view of a LinearMap. An item is a cell of the grid.
class LinearMapView final : public SectorMapView {
public:
    /// The width and the height of one cell, with its gap, in pixels.
    static constexpr f32 cell_pitch = 8.0f;
    /// The most rows of the grid: more sectors go into each cell instead.
    static constexpr u32 max_rows = 44;

    /// Makes a view of a map. The map must live longer than the view.
    explicit LinearMapView(const LinearMap& map) : SectorMapView(map), linear_(&map) {}

    /// Gives the sectors of one cell after the last layout.
    [[nodiscard]] u64 sectors_per_cell() const noexcept { return per_cell_; }
    /// Gives the columns of the grid after the last layout.
    [[nodiscard]] u32 columns() const noexcept { return columns_; }
    /// Gives the class of each cell after the last layout.
    [[nodiscard]] const std::vector<SectorClass>& cells() const noexcept { return cells_; }

    /// Gives the count of cells.
    [[nodiscard]] usize item_count() const noexcept override { return cells_.size(); }
    /// Finds the cell at a point.
    [[nodiscard]] usize item_at(ui::Point p) const noexcept override;
    /// Describes the cell at a point.
    [[nodiscard]] std::string describe_point(ui::Point p) const override;
    /// Names the addresses of a cell, its track and its class.
    [[nodiscard]] std::string describe_item(usize item) const override;

protected:
    /// Fits the columns to the width, puts more sectors in a cell when the rows pass max_rows, and computes the class
    /// of each cell once for the width.
    f32 map_height(ui::Context& ctx, f32 width, f32 available_height) override;
    /// Paints each cell, the marks of the first cell of each track, and the selected cell.
    void paint_map(ui::Painter& painter, ui::Context& ctx, const ui::Rect& area) const override;
    /// Left and right go to the cell before and after; up and down go one row.
    [[nodiscard]] usize step_item(usize item, int dx, int dy) const noexcept override;

private:
    /// Gives the rectangle of a cell in window coordinates.
    [[nodiscard]] ui::Rect cell_rect(usize cell) const noexcept;

    const LinearMap* linear_;
    u32 columns_{0};
    u64 per_cell_{1};
    f32 layout_width_{-1.0f};
    std::vector<SectorClass> cells_;
    std::vector<usize> band_cells_;  ///< The cell of the first sector of each band.
};

/// A bar chart of the flux histogram of a track side, with marks at 2, 3 and 4 bit cells.
class FluxHistogramView final : public ui::Widget {
public:
    /// The height of the view, in pixels.
    static constexpr f32 view_height = 112.0f;

    /// Sets the histogram and the cell width, or hides the bars with nullptr. The histogram must live longer than the
    /// view or until the next call.
    void set_histogram(const fs::FluxHistogram* histogram, f32 cell_us, std::string label);

    /// Gives the name for screen readers.
    [[nodiscard]] std::string accessible_name() const override { return "Flux histogram"; }
    /// Gives the label of the track side for screen readers.
    [[nodiscard]] std::string accessible_value() const override { return label_; }

protected:
    /// Takes the available width and view_height.
    ui::Size measure_content(ui::Context& ctx, ui::Size available) override;
    /// Paints the bars, the cell marks, the axis in microseconds and the label.
    void paint(ui::Painter& painter, ui::Context& ctx) const override;

private:
    const fs::FluxHistogram* histogram_{nullptr};
    f32 cell_us_{0};
    std::string label_;
};

}  // namespace dc::dub::app
