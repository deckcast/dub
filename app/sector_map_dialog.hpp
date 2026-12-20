// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The "Sector map" window of Dub: a dialog that shows one or more sector maps (dc::dub::SectorMap) of an image. A
/// list picks the map when there is more than one (for a flux image: the read quality and the disk use). Under the
/// map, a line names the sector under the pointer or the selected item, and a flux map shows the flux histogram of
/// the selected track side. The Create › Floppy page and the Convert › Disc image page open it.

#include <deckcast/dub/sector_map.hpp>
#include <deckcast/ui/ui.hpp>

#include <memory>
#include <string>
#include <vector>

namespace dc::dub::app {

class SectorMapView;
class FluxHistogramView;

/// The body of the "Sector map" dialog. It owns the maps and makes the views of each map (two for an optical disc:
/// the disc and the grid); the list shows one view at a time.
class SectorMapPanel final : public ui::Stack {
public:
    /// Builds the list, the summary, a view for each map, the detail line and the histogram. maps must not be empty.
    explicit SectorMapPanel(std::vector<std::shared_ptr<const SectorMap>> maps);

    /// Shows the view at an index of the list.
    void show_view(usize index);
    /// Colors the views by a layer (an index into SectorMapView::layers()), as the "Color by" list does.
    void show_layer(usize index);
    /// Tells if the "Color by" row shows: only for a view with layers.
    [[nodiscard]] bool layers_shown() const noexcept { return layer_row_->visible(); }
    /// Selects an item of the shown view, as a click does: the detail line and the histogram follow.
    void select(usize item);
    /// Gives the index of the shown view.
    [[nodiscard]] usize shown() const noexcept { return shown_; }
    /// Gives the count of views. A map of an optical disc has two views: the disc and the grid.
    [[nodiscard]] usize view_count() const noexcept { return views_.size(); }
    /// Gives a view by its index in the list.
    [[nodiscard]] SectorMapView& view(usize index) const noexcept { return *views_[index]; }
    /// Gives the text of the detail line.
    [[nodiscard]] const std::string& detail() const { return detail_->text(); }
    /// Gives the histogram view.
    [[nodiscard]] FluxHistogramView& histogram() const noexcept { return *histogram_; }

private:
    /// Shows the histogram of the selected track side of the shown map, when it has one.
    void update_histogram();

    std::vector<std::shared_ptr<const SectorMap>> maps_;
    std::vector<SectorMapView*> views_;
    ui::Dropdown* view_list_{nullptr};  ///< The list of the views, or nullptr for one view.
    ui::Stack* layer_row_{nullptr};
    ui::Dropdown* layer_list_{nullptr};
    ui::Label* summary_{nullptr};
    ui::Label* detail_{nullptr};
    FluxHistogramView* histogram_{nullptr};
    usize shown_{0};
};

/// Shows sector maps in a dialog with a title, for example "Sector map: disk.scp". The first map shows first. It does
/// nothing when maps is empty.
SectorMapPanel* show_sector_map_dialog(ui::Context& ctx, const std::string& title,
                                       std::vector<std::shared_ptr<const SectorMap>> maps);

}  // namespace dc::dub::app
