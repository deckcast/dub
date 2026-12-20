// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "sector_map_dialog.hpp"

#include "sector_map_view.hpp"

#include <algorithm>
#include <utility>

namespace dc::dub::app {

namespace {

/// The width of the dialog, in pixels.
constexpr f32 kDialogWidth = 860.0f;

/// Makes the view of the shape of a map.
std::unique_ptr<SectorMapView> make_view(const SectorMap& map) {
    if (map.shape() == SectorMap::Shape::surface) {
        return std::make_unique<SurfaceMapView>(static_cast<const SurfaceMap&>(map));
    }
    return std::make_unique<LinearMapView>(static_cast<const LinearMap&>(map));
}

/// Gives the line under the map before the pointer is on it.
std::string hint(const SectorMap& map) {
    return map.shape() == SectorMap::Shape::surface
               ? "Point at a sector to see it. Click a track, or use the arrow keys, to select it."
               : "Point at a cell to see its sectors. The marks show where each track starts.";
}

}  // namespace

/// Builds the rows from the top: the list (only for two maps or more), the summary, the views, the detail line and
/// the histogram.
SectorMapPanel::SectorMapPanel(std::vector<std::shared_ptr<const SectorMap>> maps)
    : ui::Stack(ui::Axis::vertical, 8.0f), maps_(std::move(maps)) {
    if (maps_.size() > 1) {
        std::vector<std::string> names;
        names.reserve(maps_.size());
        for (const auto& m : maps_) {
            names.push_back(m->title());
        }
        auto& list = emplace<ui::Dropdown>(std::move(names), 0);
        list.set_accessible_name("Map");
        list.on_change([this](usize index) { show_map(index); });
    }
    summary_ = &emplace<ui::Label>("", ui::TextRole::caption);
    summary_->set_wrap(true);
    for (const auto& m : maps_) {
        auto& view = add(make_view(*m));
        view.on_describe([this](const std::string& text) { detail_->set_text(text); });
        view.on_select([this](usize) { update_histogram(); });
        views_.push_back(&view);
    }
    detail_ = &emplace<ui::Label>("", ui::TextRole::value);
    detail_->set_wrap(true);
    histogram_ = &emplace<FluxHistogramView>();
    show_map(0);
}

/// Hides the other views and sets the summary, the hint and the histogram of the map.
void SectorMapPanel::show_map(usize index) {
    if (index >= maps_.size()) {
        return;
    }
    shown_ = index;
    for (usize i = 0; i < views_.size(); ++i) {
        views_[i]->set_visible(i == index);
    }
    const SectorMap& map = *maps_[index];
    summary_->set_text(map.summary());
    detail_->set_text(views_[index]->selected() == SectorMapView::npos
                          ? hint(map)
                          : views_[index]->describe_item(views_[index]->selected()));
    update_histogram();
}

/// Selects the item in the view, then shows its text and its histogram.
void SectorMapPanel::select(usize item) {
    SectorMapView& view = *views_[shown_];
    view.select(item);
    detail_->set_text(view.selected() == SectorMapView::npos ? hint(*maps_[shown_])
                                                             : view.describe_item(view.selected()));
    update_histogram();
}

/// Gives the histogram of the selected side of a surface map whose tracks have one; hides the view otherwise.
void SectorMapPanel::update_histogram() {
    const SectorMap& map = *maps_[shown_];
    bool any = false;
    if (map.shape() == SectorMap::Shape::surface) {
        const auto& surface = static_cast<const SurfaceMap&>(map);
        for (const auto& t : surface.tracks()) {
            any = any || t.has_histogram;
        }
        const auto& view = static_cast<const SurfaceMapView&>(*views_[shown_]);
        const SurfaceTrack* track = view.track_of(view.selected());
        if (track != nullptr && track->has_histogram) {
            // The cell width of the read shows where the peaks of good MFM flux are: 2, 3 and 4 cells.
            const f32 cell_us = surface.cell_us();
            histogram_->set_histogram(&track->histogram, cell_us,
                                      "Flux of cylinder " + std::to_string(track->cylinder) + ", head " +
                                          std::to_string(track->head) + " (dashed lines: 2, 3 and 4 bit cells)");
        } else {
            histogram_->set_histogram(nullptr, 0, {});
        }
    }
    histogram_->set_visible(any);
}

/// Makes the dialog with the panel and a Close button.
SectorMapPanel* show_sector_map_dialog(ui::Context& ctx, const std::string& title,
                                       std::vector<std::shared_ptr<const SectorMap>> maps) {
    if (maps.empty()) {
        return nullptr;
    }
    auto dialog = std::make_unique<ui::Dialog>(title, kDialogWidth);
    auto& panel = dialog->set_body(std::make_unique<SectorMapPanel>(std::move(maps)));
    dialog->add_button("Close", {}, ui::DialogButton::cancel);
    ui::Dialog::show(ctx, std::move(dialog));
    return &panel;
}

}  // namespace dc::dub::app
