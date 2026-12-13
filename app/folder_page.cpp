// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "folder_page.hpp"

#include <deckcast/base/path.hpp>
#include <deckcast/dub/time_format.hpp>

#include <algorithm>
#include <utility>

namespace dc::dub::app {

namespace {

/// The offers in the order of the buttons.
constexpr std::array<FolderOffer, 5> kOffers{FolderOffer::burn, FolderOffer::image, FolderOffer::data_project,
                                             FolderOffer::open_cue, FolderOffer::usb};

/// Gives the table columns: the fact and its value.
std::vector<ui::Column> fact_columns() {
    auto col = [](std::string title, f32 width, f32 flex) {
        ui::Column c;
        c.title = std::move(title);
        c.width = width;
        c.flex = flex;
        c.sortable = false;
        return c;
    };
    return {col("Fact", 180, 0), col("Value", 400, 1)};
}

}  // namespace

/// Keeps the references and makes the widgets.
FolderPage::FolderPage(ui::Root& root, Shell& shell, Poster post, AppSettings& settings)
    : root_(root),
      shell_(shell),
      post_(std::move(post)),
      settings_(settings),
      model_(std::make_shared<ui::StringTableModel>()) {
    build();
    update_controls();
}

/// Waits for the worker.
FolderPage::~FolderPage() {
    wait_for_worker();
}

/// Lays out the page from the top: header, notices, kind, fact table, task buttons.
void FolderPage::build() {
    auto& page = shell_.page(Page::create_folder);
    page.set_gap(12.0f);

    auto& header = page.emplace<ui::Stack>(ui::Axis::horizontal, 10.0f);
    header.set_align(ui::Align::center);
    header.emplace<ui::Label>("Create from a folder", ui::TextRole::heading);
    folder_field_ = &header.emplace<ui::TextField>("", "Folder");
    folder_field_->set_flex(1);
    browse_button_ = &header.emplace<ui::Button>("Browse...");
    browse_button_->on_click([this] { choose_folder(); });
    examine_button_ = &header.emplace<ui::Button>("Examine");
    examine_button_->on_click([this] {
        if (!folder_field_->text().empty()) {
            set_folder(path_from_utf8(folder_field_->text()));
        }
    });

    for (const auto kind :
         {ui::NoticeKind::info, ui::NoticeKind::success, ui::NoticeKind::warning, ui::NoticeKind::error}) {
        auto& n = page.emplace<ui::Notice>(kind, "");
        n.set_visible(false);
        notices_.push_back(&n);
    }

    kind_label_ = &page.emplace<ui::Label>(
        "Choose a folder. Dub finds VIDEO_TS, AUDIO_TS, BDMV, a CUE sheet, audio, video or other files, and offers "
        "the tasks that agree with them.",
        ui::TextRole::body);
    kind_label_->set_wrap(true);
    table_ = &page.emplace<ui::Table>(fact_columns(), model_, ui::SelectionMode::single);
    table_->set_flex(1);
    table_->set_grid_lines(ui::GridLines::both);

    auto& offer_row = page.emplace<ui::Stack>(ui::Axis::horizontal, 10.0f);
    offer_row.set_align(ui::Align::center);
    offer_row.emplace<ui::Label>("", ui::TextRole::caption).set_flex(1);
    for (usize i = 0; i < kOffers.size(); ++i) {
        const FolderOffer offer = kOffers[i];
        offer_buttons_[i] = &offer_row.emplace<ui::Button>(folder_offer_label(offer));
        offer_buttons_[i]->on_click([this, offer] { run_offer(offer); });
    }
}

/// Joins the worker thread.
void FolderPage::wait_for_worker() {
    if (worker_.joinable()) {
        worker_.join();
    }
}

/// Examines the folder on a new worker thread.
void FolderPage::set_folder(const std::filesystem::path& folder) {
    if (busy_) {
        return;
    }
    wait_for_worker();
    folder_field_->set_text(path_to_utf8(folder));
    busy_ = true;
    scan_.reset();
    update_rows();
    kind_label_->set_text("Examining the folder...");
    show_notice(ui::NoticeKind::info, "", "");
    update_controls();
    worker_ = std::thread([this, folder] {
        auto scan = scan_folder(folder);
        post_([this, scan = std::move(scan)]() mutable { apply_scan(std::move(scan)); });
    });
}

/// Keeps the scan, shows its kind and its facts, and the buttons of its tasks.
void FolderPage::apply_scan(Result<FolderScan> scan) {
    busy_ = false;
    if (!scan.ok()) {
        kind_label_->set_text("");
        show_notice(ui::NoticeKind::error, "The folder could not be examined", scan.error().message);
        update_controls();
        return;
    }
    scan_ = std::move(scan).value();
    std::string kind = std::string(folder_kind_name(scan_->kind)) + ": " + std::to_string(scan_->files) +
                       (scan_->files == 1 ? " file, " : " files, ") + format_size(scan_->bytes);
    kind_label_->set_text(kind);
    if (scan_->kind == FolderKind::empty) {
        show_notice(ui::NoticeKind::warning, "The folder has no files", "Choose another folder.");
    } else if (!scan_->video_ts_ok()) {
        show_notice(ui::NoticeKind::warning, "The VIDEO_TS folder has problems",
                    "Dub does not burn it as it is. The table gives the problems.");
    }
    update_rows();
    update_controls();
}

/// Gives the action the scan and the offer, when the scan offers it.
void FolderPage::run_offer(FolderOffer offer) {
    if (!offers(offer) || !action_) {
        return;
    }
    action_(*scan_, offer);
}

/// Tells if the button of the offer is visible and enabled.
bool FolderPage::offers(FolderOffer offer) const noexcept {
    const auto i = static_cast<usize>(std::find(kOffers.begin(), kOffers.end(), offer) - kOffers.begin());
    return i < kOffers.size() && offer_buttons_[i]->visible() && offer_buttons_[i]->enabled();
}

/// Makes rows for the folder, the counts, the CUE sheets, the VIDEO_TS checks and the notes.
void FolderPage::update_rows() {
    const usize old_count = model_->row_count();
    std::vector<std::vector<std::string>> rows;
    if (scan_) {
        rows.push_back({"Folder", path_to_utf8(scan_->folder)});
        rows.push_back({"Kind", folder_kind_name(scan_->kind)});
        rows.push_back({"Files", std::to_string(scan_->files) + ", " + format_size(scan_->bytes)});
        if (scan_->audio_files > 0) {
            rows.push_back({"Audio files", std::to_string(scan_->audio_files)});
        }
        if (scan_->video_files > 0) {
            rows.push_back({"Video files", std::to_string(scan_->video_files)});
        }
        for (const auto& cue : scan_->cue_sheets) {
            rows.push_back({"CUE sheet", path_to_utf8(cue)});
        }
        for (const auto& check : scan_->video_ts) {
            rows.push_back({check.name, check.problem.empty() ? "Good" : check.problem});
        }
        for (const auto& note : scan_->notes) {
            rows.push_back({"Note", note});
        }
        if (scan_->kind != FolderKind::empty && scan_->kind != FolderKind::cd_image) {
            const auto build = folder_build_settings(*scan_);
            rows.push_back({"Image", std::string(file_systems_name(build.systems)) + ", label " + build.label});
        }
    }
    model_->set_rows(std::move(rows));
    if (model_->row_count() != old_count) {
        table_->rows_changed(root_.context());
    }
    root_.context().invalidate();
}

/// Shows the buttons of the tasks of the scan, and enables the controls when no examination runs.
void FolderPage::update_controls() {
    folder_field_->set_enabled(!busy_);
    browse_button_->set_enabled(!busy_);
    examine_button_->set_enabled(!busy_);
    for (usize i = 0; i < kOffers.size(); ++i) {
        const bool offered =
            scan_ && std::find(scan_->offers.begin(), scan_->offers.end(), kOffers[i]) != scan_->offers.end();
        offer_buttons_[i]->set_visible(offered);
        offer_buttons_[i]->set_enabled(offered && !busy_);
    }
    relayout();
}

/// Shows the notice of the kind with the text, and hides the others.
void FolderPage::show_notice(ui::NoticeKind kind, const std::string& title, const std::string& detail) {
    for (auto* n : notices_) {
        const bool show = !title.empty() && n->kind() == kind;
        n->set_visible(show);
        if (show) {
            n->set_text(title, detail);
        }
    }
    relayout();
}

/// Gives the accessible name of the visible notice: its title and detail.
std::string FolderPage::notice_text() const {
    for (const auto* n : notices_) {
        if (n->visible()) {
            return n->accessible_name();
        }
    }
    return {};
}

/// Shows the folder dialog, then examines the chosen folder.
void FolderPage::choose_folder() {
    ui::FileDialogOptions options;
    options.mode = ui::FileDialogMode::folder;
    options.title = "Choose a folder";
    options.accept_label = "Examine this folder";
    options.folder = folder_field_->text().empty() ? settings_.output_dir : path_from_utf8(folder_field_->text());
    ui::show_file_dialog(root_.context(), std::move(options), [this](ui::FileDialogResult result) {
        if (result.status == ui::FileDialogStatus::failed) {
            show_notice(ui::NoticeKind::error, "The folder dialog failed", result.message);
        }
        if (result.status != ui::FileDialogStatus::chosen || result.paths.empty()) {
            return;
        }
        set_folder(result.paths.front());
    });
}

/// Asks for a layout and a repaint.
void FolderPage::relayout() {
    root_.context().invalidate_layout();
    root_.context().invalidate();
}

}  // namespace dc::dub::app
