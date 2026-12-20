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
    // One row for each setting, side by side.
    auto& settings = emplace<ui::Stack>(ui::Axis::horizontal, 24.0f);
    for (const auto& [setting, name] :
         {std::pair{SectorMapView::Setting::layer, "Color by"}, std::pair{SectorMapView::Setting::angle, "Angle"}}) {
        auto& row = rows_[static_cast<usize>(setting)];
        row.row = &settings.emplace<ui::Stack>(ui::Axis::horizontal, 8.0f);
        row.row->emplace<ui::Label>(name, ui::TextRole::caption);
        row.list = &row.row->emplace<ui::Dropdown>(std::vector<std::string>{}, 0);
        row.list->set_accessible_name(name);
        row.list->on_change([this, setting](usize index) { show_choice(setting, index); });
    }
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
    for (usize s = 0; s < rows_.size(); ++s) {
        const auto setting = static_cast<SectorMapView::Setting>(s);
        const auto choices = view.choices(setting);
        rows_[s].row->set_visible(!choices.empty());
        if (!choices.empty()) {
            rows_[s].list->set_options(choices);
            rows_[s].list->set_selected(view.choice(setting));
        }
    }
    summary_->set_text(view.map().summary());
    update_detail();
    update_histogram();
}

/// Takes the choice in the shown view and in the other views that have the setting, and shows it in the list.
void SectorMapPanel::show_choice(SectorMapView::Setting setting, usize index) {
    const ChoiceRow& row = rows_[static_cast<usize>(setting)];
    if (row.row->visible() && row.list->selected() != index) {
        row.list->set_selected(index);
    }
    for (SectorMapView* view : views_) {
        if (view->choices(setting).size() > index) {
            view->set_choice(setting, index);
        }
    }
    update_detail();
}

/// Tells if the row of the setting shows.
bool SectorMapPanel::choice_shown(SectorMapView::Setting setting) const noexcept {
    return rows_[static_cast<usize>(setting)].row->visible();
}

/// Takes the layer as a choice of Setting::layer.
void SectorMapPanel::show_layer(usize index) {
    show_choice(SectorMapView::Setting::layer, index);
}

/// Tells if the "Color by" row shows.
bool SectorMapPanel::layers_shown() const noexcept {
    return choice_shown(SectorMapView::Setting::layer);
}

/// Gives the hint before a selection, then the text of the selected item.
void SectorMapPanel::update_detail() {
    const SectorMapView& view = *views_[shown_];
    detail_->set_text(view.selected() == SectorMapView::npos ? view.hint() : view.describe_item(view.selected()));
}

/// Selects the item in the view, then shows its text and its histogram.
void SectorMapPanel::select(usize item) {
    views_[shown_]->select(item);
    update_detail();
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
