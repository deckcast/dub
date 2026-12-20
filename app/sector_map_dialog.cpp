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

/// One entry of the list: a view and its name.
struct ViewEntry {
    std::string name;                     ///< The name in the list.
    std::unique_ptr<SectorMapView> view;  ///< The view.
};

/// Makes the views of a map: the disk view of a surface map; the disc view and the grid of a map of an optical disc;
/// the grid of another linear map.
std::vector<ViewEntry> make_views(const SectorMap& map) {
    std::vector<ViewEntry> out;
    if (map.shape() == SectorMap::Shape::surface) {
        out.push_back({map.title(), std::make_unique<SurfaceMapView>(static_cast<const SurfaceMap&>(map))});
        return out;
    }
    const auto& linear = static_cast<const LinearMap&>(map);
    if (linear.disc_capacity() != 0) {
        out.push_back({"Disc surface", std::make_unique<DiscMapView>(linear)});
        out.push_back({"Sector grid", std::make_unique<LinearMapView>(linear)});
        return out;
    }
    out.push_back({map.title(), std::make_unique<LinearMapView>(linear)});
    return out;
}

}  // namespace

/// Builds the rows from the top: the list (only for two views or more), the summary, the views, the detail line and
/// the histogram.
SectorMapPanel::SectorMapPanel(std::vector<std::shared_ptr<const SectorMap>> maps)
    : ui::Stack(ui::Axis::vertical, 8.0f), maps_(std::move(maps)) {
    std::vector<ViewEntry> entries;
    for (const auto& m : maps_) {
        for (auto& e : make_views(*m)) {
            entries.push_back(std::move(e));
        }
    }
    if (entries.size() > 1) {
        std::vector<std::string> names;
        names.reserve(entries.size());
        for (const auto& e : entries) {
            names.push_back(e.name);
        }
        view_list_ = &emplace<ui::Dropdown>(std::move(names), 0);
        view_list_->set_accessible_name("Map");
        view_list_->on_change([this](usize index) { show_view(index); });
    }
    layer_row_ = &emplace<ui::Stack>(ui::Axis::horizontal, 8.0f);
    layer_row_->emplace<ui::Label>("Color by", ui::TextRole::caption);
    layer_list_ = &layer_row_->emplace<ui::Dropdown>(std::vector<std::string>{}, 0);
    layer_list_->set_accessible_name("Color by");
    layer_list_->on_change([this](usize index) { show_layer(index); });
    summary_ = &emplace<ui::Label>("", ui::TextRole::caption);
    summary_->set_wrap(true);
    for (auto& e : entries) {
        auto& view = add(std::move(e.view));
        view.on_describe([this](const std::string& text) { detail_->set_text(text); });
        view.on_select([this](usize) { update_histogram(); });
        views_.push_back(&view);
    }
    detail_ = &emplace<ui::Label>("", ui::TextRole::value);
    detail_->set_wrap(true);
    histogram_ = &emplace<FluxHistogramView>();
    show_view(0);
}

/// Hides the other views and sets the summary, the hint and the histogram of the map of the view.
void SectorMapPanel::show_view(usize index) {
    if (index >= views_.size()) {
        return;
    }
    shown_ = index;
    if (view_list_ != nullptr && view_list_->selected() != index) {
        view_list_->set_selected(index);
    }
    for (usize i = 0; i < views_.size(); ++i) {
        views_[i]->set_visible(i == index);
    }
    const SectorMapView& view = *views_[index];
    const auto layers = view.layers();
    layer_row_->set_visible(!layers.empty());
    if (!layers.empty()) {
        layer_list_->set_options(layers);
        layer_list_->set_selected(view.layer());
    }
    summary_->set_text(view.map().summary());
    detail_->set_text(view.selected() == SectorMapView::npos ? view.hint() : view.describe_item(view.selected()));
    update_histogram();
}

/// Colors the shown view by the layer, and gives the same layer to the other views that have it.
void SectorMapPanel::show_layer(usize index) {
    if (layer_row_->visible() && layer_list_->selected() != index) {
        layer_list_->set_selected(index);
    }
    for (SectorMapView* view : views_) {
        if (view->layers().size() > index) {
            view->set_layer(index);
        }
    }
    const SectorMapView& view = *views_[shown_];
    detail_->set_text(view.selected() == SectorMapView::npos ? view.hint() : view.describe_item(view.selected()));
}

/// Selects the item in the view, then shows its text and its histogram.
void SectorMapPanel::select(usize item) {
    SectorMapView& view = *views_[shown_];
    view.select(item);
    detail_->set_text(view.selected() == SectorMapView::npos ? view.hint() : view.describe_item(view.selected()));
    update_histogram();
}

/// Gives the histogram of the selected side of a surface map whose tracks have one; hides the view otherwise.
void SectorMapPanel::update_histogram() {
    const SectorMap& map = views_[shown_]->map();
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
