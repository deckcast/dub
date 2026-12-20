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
/// - CellMapView puts the sectors of a LinearMap into cells: one cell holds one or more sectors and shows the class of
///   the highest rank among them. Its subclasses place the cells:
///   - LinearMapView draws a grid of cells in the order of their addresses. The first cell of each track has a mark.
///   - DiscMapView draws an optical disc: the cells on the spiral from the center to the edge.
///
/// FluxHistogramView draws the flux histogram of a track side.

#include <deckcast/base/types.hpp>
#include <deckcast/dub/disc_surface.hpp>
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
    /// Gives the line that tells how to use the view, for the time before the pointer is on it.
    [[nodiscard]] virtual std::string hint() const = 0;

    /// The settings of a view that the dialog shows as lists above the map.
    enum class Setting : u8 {
        layer,  ///< "Color by": what colors the map, for example "Sector state" or "Tracks".
        angle,  ///< "Angle": where the angle of a sector on a disc comes from (measured or estimated).
    };
    /// Gives the names of the choices of a setting, or nothing when the view does not have the setting. The default
    /// has no settings.
    [[nodiscard]] virtual std::vector<std::string> choices(Setting setting) const {
        (void)setting;
        return {};
    }
    /// Gives the index of the current choice of a setting.
    [[nodiscard]] virtual usize choice(Setting setting) const noexcept {
        (void)setting;
        return 0;
    }
    /// Takes a choice of a setting (an index into choices()). The default does nothing.
    virtual void set_choice(Setting setting, usize index) { (void)setting, (void)index; }

    /// Gives the names of the layers that the view can color the map by (the choices of Setting::layer).
    [[nodiscard]] std::vector<std::string> layers() const { return choices(Setting::layer); }
    /// Gives the index of the layer that colors the map.
    [[nodiscard]] usize layer() const noexcept { return choice(Setting::layer); }
    /// Colors the map by a layer (an index into layers()).
    void set_layer(usize index) { set_choice(Setting::layer, index); }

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

    /// Makes the legend entries of the map. The default gives the classes of the map that have sectors, with their
    /// counts, in the order of the classes. A subclass calls add_legend() for each entry.
    virtual void build_legend();
    /// Adds a legend entry: a color swatch and a text.
    void add_legend(ui::Color color, std::string text) { legend_.push_back({color, std::move(text)}); }
    /// Makes the legend and the layout again at the next measure, for example after a change of layer.
    void reset_layout() noexcept {
        legend_.clear();
        measured_width_ = -1.0f;
    }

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
    /// One entry of the legend: a color and its text.
    struct LegendEntry {
        ui::Color color;   ///< The color of the swatch.
        std::string text;  ///< The name and the count, for example "Bad data CRC: 3".
    };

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
    /// Tells to point at a sector and to select a track.
    [[nodiscard]] std::string hint() const override {
        return "Point at a sector to see it. Click a track, or use the arrow keys, to select it.";
    }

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

/// The base class of the views of a LinearMap that put the sectors into cells. One cell holds one or more sectors and
/// shows the class of the highest rank among them. An item is a cell. The subclasses place the cells.
class CellMapView : public SectorMapView {
public:
    /// Gives the sectors of one cell after the last layout.
    [[nodiscard]] u64 sectors_per_cell() const noexcept { return per_cell_; }
    /// Gives the class of each cell after the last layout: of the sector state, or of the file layer when it is shown.
    [[nodiscard]] const std::vector<SectorClass>& cells() const noexcept { return cells_; }
    /// Gives the linear map.
    [[nodiscard]] const LinearMap& linear() const noexcept { return *linear_; }
    /// Gives the first block of each track index that does not start a band (index 1 after a pregap, index 2 and
    /// up), after the last build_cells().
    [[nodiscard]] const std::vector<u64>& index_marks() const noexcept { return index_marks_; }

    /// Gives the count of cells.
    [[nodiscard]] usize item_count() const noexcept override { return cells_.size(); }
    /// Describes the cell at a point.
    [[nodiscard]] std::string describe_point(ui::Point p) const override;
    /// Names the addresses of a cell, its track and its class, and on the file layer the file or folder there.
    [[nodiscard]] std::string describe_item(usize item) const override;

    /// The layers that color the cells.
    enum class Layer : u8 {
        state,   ///< The class of each sector (audio, data, errors).
        tracks,  ///< One color for each track.
        files,   ///< The use of each sector by the file system (only for a map with a file layer).
    };
    /// Gives the layers "Sector state", "Tracks" and, for a map with a file layer, "Files".
    [[nodiscard]] std::vector<std::string> choices(Setting setting) const override;
    /// Gives the index of the shown layer.
    [[nodiscard]] usize choice(Setting setting) const noexcept override {
        return setting == Setting::layer ? static_cast<usize>(layer_) : 0;
    }
    /// Colors the cells by a layer and makes the cells and the legend again.
    void set_choice(Setting setting, usize index) override;
    /// Gives the shown layer.
    [[nodiscard]] Layer cell_layer() const noexcept { return layer_; }
    /// Gives the color of a cell on the shown layer.
    [[nodiscard]] ui::Color cell_color(usize cell) const noexcept;
    /// Gives a key that is the same for two cells of the same color on the shown layer.
    [[nodiscard]] u32 cell_key(usize cell) const noexcept;
    /// Tells if a cell shows an error, which the views draw on top.
    [[nodiscard]] bool cell_error(usize cell) const noexcept;
    /// Gives the color of one block on the shown layer.
    [[nodiscard]] ui::Color block_color(u64 block) const noexcept;
    /// Gives a key that is the same for two blocks of the same color on the shown layer.
    [[nodiscard]] u32 block_key(u64 block) const noexcept;
    /// Tells if a block shows an error on the shown layer.
    [[nodiscard]] bool block_error(u64 block) const noexcept;
    /// Gives the classes of the blocks that rank the blocks of the shown layer: the file layer, else the state.
    [[nodiscard]] const std::vector<SectorClass>& layer_classes() const noexcept;
    /// Gives the color of a track (an index into the bands): a palette of distinct colors, used in turn.
    [[nodiscard]] static ui::Color track_color(usize band) noexcept;

protected:
    /// Keeps the map. The map must live longer than the view.
    explicit CellMapView(const LinearMap& map) : SectorMapView(map), linear_(&map) {}

    /// Gives the legend of the shown layer: the classes and their counts, or one entry for each track.
    void build_legend() override;

    /// Puts a count of sectors in each cell and computes the class of each cell and the cell of each band. It does
    /// nothing when the count did not change since the last call.
    void build_cells(u64 per_cell);
    /// Gives the cell of the first sector of each band after the last build_cells().
    [[nodiscard]] const std::vector<usize>& band_cells() const noexcept { return band_cells_; }

private:
    const LinearMap* linear_;
    Layer layer_{Layer::state};
    u64 per_cell_{0};
    std::vector<SectorClass> cells_;
    std::vector<u32> cell_bands_;  ///< The band of the first sector of each cell, or kNoBand.
    std::vector<u8> cell_shade_;   ///< On the file layer: the shade (0 or 1) of the file of each cell.
    std::vector<u8> file_shades_;  ///< The shade of each extent of LinearMap::files(): it changes at each file.
    std::vector<usize> band_cells_;
    std::vector<u64> index_marks_;
};

/// The grid view of a LinearMap: the cells in rows, in the order of their addresses. The first cell of each track
/// has a mark.
class LinearMapView final : public CellMapView {
public:
    /// The width and the height of one cell, with its gap, in pixels.
    static constexpr f32 cell_pitch = 8.0f;
    /// The most rows of the grid: more sectors go into each cell instead.
    static constexpr u32 max_rows = 44;

    /// Makes a view of a map. The map must live longer than the view.
    explicit LinearMapView(const LinearMap& map) : CellMapView(map) {}

    /// Gives the columns of the grid after the last layout.
    [[nodiscard]] u32 columns() const noexcept { return columns_; }
    /// Finds the cell at a point.
    [[nodiscard]] usize item_at(ui::Point p) const noexcept override;
    /// Tells to point at a cell, and what the marks are.
    [[nodiscard]] std::string hint() const override {
        return "Point at a cell to see its sectors. Black marks show where each track starts, short colored marks "
               "the other track indexes.";
    }

protected:
    /// Fits the columns to the width, and puts more sectors in a cell when the rows pass max_rows.
    f32 map_height(ui::Context& ctx, f32 width, f32 available_height) override;
    /// Paints each cell, the marks of the first cell of each track, and the selected cell.
    void paint_map(ui::Painter& painter, ui::Context& ctx, const ui::Rect& area) const override;
    /// Left and right go to the cell before and after; up and down go one row.
    [[nodiscard]] usize step_item(usize item, int dx, int dy) const noexcept override;

private:
    /// Gives the rectangle of a cell in window coordinates.
    [[nodiscard]] ui::Rect cell_rect(usize cell) const noexcept;

    u32 columns_{0};
};

/// The disc view of a LinearMap of an optical disc, to physical scale: each sector at its place on the spiral of the
/// disc (see disc_surface.hpp), so that damage at a radius of the disc shows at that radius. The view puts the
/// sectors into a polar grid of thin rings and 1-degree cells, and each cell shows the sector of the highest rank
/// there. The start of the track is at the top; the track turns clockwise. The part of the disc after the last
/// sector stays empty.
class DiscMapView final : public CellMapView {
public:
    /// The largest diameter of the disc, in pixels.
    static constexpr f32 max_diameter = 440.0f;
    /// The radius of the disc, in mm.
    static constexpr f32 disc_mm = 60.0f;
    /// The radius of the center hole, in mm.
    static constexpr f32 hole_mm = 7.5f;
    /// The width of one ring of the grid, in pixels.
    static constexpr f32 ring_px = 2.0f;
    /// The cells of one ring of the grid.
    static constexpr u32 angle_cells = 360;
    /// The most cells of the list that the arrow keys walk.
    static constexpr u32 max_cells = 8192;

    /// Makes a view of a map. The map must live longer than the view.
    explicit DiscMapView(const LinearMap& map);

    /// Gives the spiral of the disc.
    [[nodiscard]] const DiscSpiral& spiral() const noexcept { return spiral_; }
    /// Gives the polar grid after the last layout.
    [[nodiscard]] const DiscRaster& raster() const noexcept { return raster_; }
    /// Gives the count of rings of the grid after the last layout.
    [[nodiscard]] u32 rings() const noexcept { return raster_.rings; }
    /// Gives the center of the disc and its radius, in window coordinates.
    [[nodiscard]] std::pair<ui::Point, f32> disc() const noexcept;
    /// Gives the point of a block on the disc, in window coordinates.
    [[nodiscard]] ui::Point block_point(u64 block) const noexcept;
    /// Gives the point of the middle sector of a cell, in window coordinates.
    [[nodiscard]] ui::Point cell_point(usize cell) const noexcept;
    /// Finds the sector on the track under a point, and gives its cell.
    [[nodiscard]] usize item_at(ui::Point p) const noexcept override;
    /// Tells how the view places the sectors, where the angle comes from, and what the marks are.
    [[nodiscard]] std::string hint() const override;

    /// Gives the layers of CellMapView, and for a map with measured angles the angles "Measured (DPM)" and
    /// "Estimated".
    [[nodiscard]] std::vector<std::string> choices(Setting setting) const override;
    /// Gives the current layer, or 0 for measured angles and 1 for estimated angles.
    [[nodiscard]] usize choice(Setting setting) const noexcept override;
    /// Takes a layer, or the source of the angles: the spiral and the grid are made again.
    void set_choice(Setting setting, usize index) override;

protected:
    /// Fits the disc in the width, and makes the grid again when the width or the layer changes.
    f32 map_height(ui::Context& ctx, f32 width, f32 available_height) override;
    /// Paints the disc, the runs of grid cells of one color in each ring (errors last and wider), the marks of the
    /// tracks and the indexes, the selected sector and the name of the disc.
    void paint_map(ui::Painter& painter, ui::Context& ctx, const ui::Rect& area) const override;
    /// Left and right go to the cell before and after; up and down go to the sector one grid ring out and in.
    [[nodiscard]] usize step_item(usize item, int dx, int dy) const noexcept override;

private:
    /// Gives the pixels of one mm after the last layout.
    [[nodiscard]] f32 scale() const noexcept { return diameter_ / 2.0f / disc_mm; }

    DiscSpiral spiral_;
    DiscRaster raster_;
    f32 diameter_{0};
    f32 raster_diameter_{-1.0f};        ///< The diameter of the last grid.
    Layer raster_layer_{Layer::state};  ///< The layer of the last grid.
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
