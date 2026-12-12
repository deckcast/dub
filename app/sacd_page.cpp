// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "sacd_page.hpp"

#include <deckcast/base/path.hpp>

#include <algorithm>
#include <array>
#include <utility>

namespace dc::dub::app {

namespace {

/// The columns of the track table.
enum Col : usize { kNumber, kTitle, kPerformer, kLength, kIsrc, kStatus, kColumnCount };

/// The FLAC sample rates of the rate list, in its order.
constexpr std::array<u32, 2> kRates{88200, 176400};

/// Gives the table columns.
std::vector<ui::Column> track_columns() {
    auto col = [](std::string title, f32 width, f32 flex, bool numeric) {
        ui::Column c;
        c.title = std::move(title);
        c.width = width;
        c.flex = flex;
        c.numeric = numeric;
        c.sortable = false;
        return c;
    };
    return {col("#", 44, 0, true),      col("Title", 180, 2, false), col("Performer", 140, 1, false),
            col("Length", 76, 0, true), col("ISRC", 136, 0, false),  col("Status", 220, 0, false)};
}

/// Gives the text of a frame format.
const char* format_name(fs::SacdFrameFormat format) noexcept {
    return format == fs::SacdFrameFormat::dst ? "DST" : "DSD";
}

}  // namespace

/// Writes minutes and seconds; the frames of the last second are not shown.
std::string format_sacd_time(u32 frames) {
    const u32 seconds = frames / 75;
    const u32 s = seconds % 60;
    return std::to_string(seconds / 60) + (s < 10 ? ":0" : ":") + std::to_string(s);
}

/// Names the area, then gives its channels, frame format, tracks and play time.
std::string describe_sacd_area(const fs::SacdArea& area) {
    return std::string(area.multichannel ? "Multi-channel: " : "Stereo: ") + std::to_string(area.channels) +
           " channels, " + format_name(area.format) + ", " + std::to_string(area.tracks.size()) +
           (area.tracks.size() == 1 ? " track, " : " tracks, ") + format_sacd_time(area.play_frames);
}

/// Keeps the references, makes the widgets and shows the empty state.
SacdPage::SacdPage(ui::Root& root, Shell& shell, Poster post, AppSettings& settings)
    : root_(root),
      shell_(shell),
      post_(std::move(post)),
      settings_(settings),
      model_(std::make_shared<ui::StringTableModel>()) {
    build();
    set_state(State::empty);
}

/// Stops a copy and waits for the worker.
SacdPage::~SacdPage() {
    cancel_ = true;
    wait_for_worker();
}

/// Lays out the page from the top: header, notices, album facts, area, table, copy row, progress.
void SacdPage::build() {
    auto& page = shell_.page(Page::copy_sacd);
    page.set_gap(12.0f);

    auto& header = page.emplace<ui::Stack>(ui::Axis::horizontal, 10.0f);
    header.set_align(ui::Align::center);
    header.emplace<ui::Label>("Copy an SACD image", ui::TextRole::heading);
    image_field_ = &header.emplace<ui::TextField>("", "SACD image file (.iso)");
    image_field_->set_flex(1);
    browse_button_ = &header.emplace<ui::Button>("Browse...");
    browse_button_->on_click([this] { choose_image(); });
    read_button_ = &header.emplace<ui::Button>("Read image");
    read_button_->on_click([this] {
        if (!image_field_->text().empty()) {
            open_image(path_from_utf8(image_field_->text()));
        }
    });

    for (const auto kind :
         {ui::NoticeKind::info, ui::NoticeKind::success, ui::NoticeKind::warning, ui::NoticeKind::error}) {
        auto& n = page.emplace<ui::Notice>(kind, "");
        n.set_visible(false);
        notices_.push_back(&n);
    }

    album_label_ = &page.emplace<ui::Label>("No image is open.", ui::TextRole::body);
    auto& area_row = page.emplace<ui::Stack>(ui::Axis::horizontal, 10.0f);
    area_row.set_align(ui::Align::center);
    area_list_ = &area_row.emplace<ui::Dropdown>(std::vector<std::string>{"Stereo area"});
    area_list_->set_fixed_size({200, 0});
    area_list_->on_change([this](usize i) { choose_area(disc_ && disc_->stereo ? i == 1 : true); });
    areas_label_ = &area_row.emplace<ui::Label>("", ui::TextRole::caption);
    areas_label_->set_flex(1);

    table_ = &page.emplace<ui::Table>(track_columns(), model_, ui::SelectionMode::single);
    table_->set_flex(1);
    table_->set_grid_lines(ui::GridLines::both);

    auto& copy_row = page.emplace<ui::Stack>(ui::Axis::horizontal, 10.0f);
    copy_row.set_align(ui::Align::center);
    format_ = &copy_row.emplace<ui::SegmentedControl>(std::vector<std::string>{"DSF", "DSDIFF", "FLAC"},
                                                      std::clamp(settings_.sacd_output, 0, 2));
    format_->set_fixed_size({210, 0});
    format_->on_change([this](int i) { choose_output(static_cast<SacdOutput>(i)); });
    rate_ = &copy_row.emplace<ui::Dropdown>(std::vector<std::string>{"FLAC 88.2 kHz", "FLAC 176.4 kHz"},
                                            settings_.sacd_pcm_rate == kRates[1] ? usize{1} : usize{0});
    rate_->set_fixed_size({150, 0});
    rate_->on_change([this](usize i) { settings_.sacd_pcm_rate = kRates[std::min<usize>(i, 1)]; });
    overwrite_box_ = &copy_row.emplace<ui::CheckBox>("Replace files", false);
    output_dir_ = &copy_row.emplace<ui::TextField>(path_to_utf8(settings_.output_dir), "Output folder");
    output_dir_->set_flex(1);
    output_dir_->on_change([this](const std::string& t) { settings_.output_dir = path_from_utf8(t); });
    output_button_ = &copy_row.emplace<ui::Button>("Browse...");
    output_button_->on_click([this] { choose_output_folder(); });
    cancel_button_ = &copy_row.emplace<ui::Button>("Cancel");
    cancel_button_->on_click([this] { cancel(); });
    copy_button_ = &copy_row.emplace<ui::Button>("Copy tracks", ui::ButtonKind::primary);
    copy_button_->on_click([this] { start_copy(); });

    auto& progress_row = page.emplace<ui::Stack>(ui::Axis::horizontal, 12.0f);
    progress_row.set_align(ui::Align::center);
    progress_ = &progress_row.emplace<ui::ProgressBar>(0.0f);
    progress_->set_flex(1);
    progress_text_ = &progress_row.emplace<ui::Label>("", ui::TextRole::value);
    progress_text_->set_fixed_size({220, 0});
}

/// Starts a job on a new worker thread, after the previous one ended.
void SacdPage::run_worker(std::function<void()> job) {
    wait_for_worker();
    cancel_ = false;
    worker_ = std::thread(std::move(job));
}

/// Joins the worker thread.
void SacdPage::wait_for_worker() {
    if (worker_.joinable()) {
        worker_.join();
    }
}

/// Reads the TOCs on the worker thread. A copy in progress keeps the image.
void SacdPage::open_image(const std::filesystem::path& image) {
    if (state_ == State::copying || state_ == State::reading) {
        return;
    }
    image_field_->set_text(path_to_utf8(image));
    set_state(State::reading);
    show_notice(ui::NoticeKind::info, "Reading the image", "The master TOC, the area TOCs and the text");
    run_worker([this, image] {
        auto disc = read_sacd_file(image);
        post_([this, image, disc = std::move(disc)]() mutable { apply_disc(image, std::move(disc)); });
    });
}

/// Keeps the image, fills the area list and the table, and chooses the stereo area when there is one.
void SacdPage::apply_disc(std::filesystem::path image, Result<fs::SacdDisc> disc) {
    report_.reset();
    track_status_.clear();
    progress_->set_progress(0.0f);
    progress_text_->set_text("");
    if (!disc.ok()) {
        disc_.reset();
        image_.clear();
        album_label_->set_text("No image is open.");
        areas_label_->set_text("");
        update_rows();
        set_state(State::empty);
        const bool parse = disc.error().code == ErrorCode::parse;
        show_notice(ui::NoticeKind::error, parse ? "This is not an SACD image" : "The image could not be read",
                    disc.error().message);
        return;
    }
    image_ = std::move(image);
    disc_ = std::move(disc).value();
    const auto& d = *disc_;
    std::vector<std::string> areas;
    std::string facts;
    if (d.stereo) {
        areas.emplace_back("Stereo area");
        facts = describe_sacd_area(*d.stereo);
    }
    if (d.multichannel) {
        areas.emplace_back("Multi-channel area");
        facts += (facts.empty() ? "" : "   ") + describe_sacd_area(*d.multichannel);
    }
    area_list_->set_options(areas);
    area_list_->set_selected(0);
    areas_label_->set_text(facts);
    const std::string title = d.album.title.empty() ? d.disc.title : d.album.title;
    const std::string artist = d.album.artist.empty() ? d.disc.artist : d.album.artist;
    std::string text = (artist.empty() ? "" : artist + " - ") + (title.empty() ? "Untitled album" : title);
    if (d.year != 0) {
        text += " (" + std::to_string(d.year) + ")";
    }
    text += d.hybrid ? ", hybrid disc" : ", single-layer disc";
    album_label_->set_text(text);
    multichannel_ = !d.stereo.has_value();
    show_notice(ui::NoticeKind::info, "", "");
    update_rows();
    set_state(State::ready);
}

/// Chooses the area when the image has it, and shows its tracks.
void SacdPage::choose_area(bool multichannel) {
    if (!disc_ || state_ == State::copying) {
        return;
    }
    const bool has = multichannel ? disc_->multichannel.has_value() : disc_->stereo.has_value();
    if (!has) {
        return;
    }
    multichannel_ = multichannel;
    settings_.sacd_multichannel = multichannel;
    const usize index = multichannel && disc_->stereo ? 1 : 0;
    if (area_list_->selected() != index) {
        area_list_->set_selected(index);
    }
    track_status_.clear();
    update_rows();
    set_state(state_);
}

/// Keeps the format in the settings and enables the rate list for FLAC.
void SacdPage::choose_output(SacdOutput output) {
    settings_.sacd_output = static_cast<int>(output);
    if (format_->selected() != static_cast<int>(output)) {
        format_->set_selected(static_cast<int>(output));
    }
    set_state(state_);
}

/// Puts the folder in the field and in the settings.
void SacdPage::set_output_folder(const std::filesystem::path& folder) {
    output_dir_->set_text(path_to_utf8(folder));
    settings_.output_dir = folder;
    relayout();
}

/// Gives the area of the open image that the area list chose.
const fs::SacdArea* SacdPage::area() const noexcept {
    if (!disc_) {
        return nullptr;
    }
    const auto& a = multichannel_ ? disc_->multichannel : disc_->stereo;
    return a ? &*a : nullptr;
}

/// Tells if a copy can start: an image is open and the format fits the area. Without a DST decoder,
/// a DST area goes only to DSDIFF.
bool SacdPage::can_copy() const noexcept {
    const auto* a = area();
    if (state_ != State::ready || a == nullptr || a->tracks.empty()) {
        return false;
    }
    return a->format != fs::SacdFrameFormat::dst || settings_.sacd_output == static_cast<int>(SacdOutput::dsdiff);
}

/// Makes the settings from the controls and copies on the worker thread, with the progress in the bar.
void SacdPage::start_copy() {
    if (!can_copy()) {
        return;
    }
    SacdCopySettings settings;
    settings.output_dir = settings_.output_dir;
    settings.output = static_cast<SacdOutput>(settings_.sacd_output);
    settings.multichannel = multichannel_;
    settings.pcm_rate = settings_.sacd_pcm_rate;
    settings.overwrite = overwrite_box_->checked();
    if (settings.output_dir.empty()) {
        show_notice(ui::NoticeKind::warning, "Choose an output folder", "The files go into this folder.");
        return;
    }
    const auto* a = area();
    track_status_.assign(a->tracks.size(), "Waiting");
    update_rows();
    report_.reset();
    set_state(State::copying);
    show_notice(ui::NoticeKind::info, "", "");
    progress_->set_progress(0.0f);
    progress_text_->set_text("Copying");
    const usize count = a->tracks.size();
    const u32 first = a->tracks.front().number;
    auto progress = [this, count, first](int track, f64 fraction) {
        post_([this, count, first, track, fraction] {
            if (state_ != State::copying) {
                return;
            }
            const auto k = static_cast<usize>(std::max<s64>(0, s64{track} - s64{first}));
            const int percent = static_cast<int>(fraction * 100.0);
            for (usize i = 0; i < track_status_.size(); ++i) {
                if (i < k) {
                    track_status_[i] = "Copied";
                } else if (i == k) {
                    track_status_[i] = "Copying " + std::to_string(percent) + "%";
                }
            }
            update_rows();
            const auto total = static_cast<f32>((static_cast<f64>(std::min(k, count)) + fraction) /
                                                static_cast<f64>(std::max<usize>(count, 1)));
            progress_->set_progress(total);
            progress_text_->set_text("Track " + std::to_string(track) + " " + std::to_string(percent) + "%");
            shell_.set_job("SACD copy", "Track " + std::to_string(track), total);
            root_.context().invalidate();
        });
    };
    shell_.set_job("SACD copy", "Starting", 0.0f);
    run_worker([this, image = image_, settings, progress] {
        auto report = copy_sacd_file(image, settings, progress, &cancel_);
        post_([this, report = std::move(report)]() mutable { apply_report(std::move(report)); });
    });
}

/// Asks the worker to stop after the next chunk.
void SacdPage::cancel() {
    if (state_ == State::copying) {
        cancel_ = true;
        progress_text_->set_text("Cancelling...");
    }
}

/// Shows the status of each track and a notice with the folder or the error.
void SacdPage::apply_report(Result<SacdCopyReport> report) {
    shell_.set_job("", "", 0.0f);
    if (!report.ok()) {
        for (auto& s : track_status_) {
            if (s != "Copied") {
                s = "Not copied";
            }
        }
        update_rows();
        set_state(State::ready);
        progress_text_->set_text("");
        const bool cancelled = cancel_ && report.error().code == ErrorCode::conflict;
        show_notice(cancelled ? ui::NoticeKind::warning : ui::NoticeKind::error,
                    cancelled ? "The copy was cancelled" : "The copy failed", report.error().message);
        return;
    }
    report_ = std::move(report).value();
    u32 missing = 0;
    track_status_.assign(area() != nullptr ? area()->tracks.size() : 0, "");
    for (usize i = 0; i < report_->tracks.size() && i < track_status_.size(); ++i) {
        const auto& t = report_->tracks[i];
        missing += t.missing_frames;
        track_status_[i] =
            t.missing_frames == 0 ? "Copied" : "Copied, " + std::to_string(t.missing_frames) + " frames missing";
    }
    update_rows();
    progress_->set_progress(1.0f);
    progress_text_->set_text("Done");
    set_state(State::ready);
    const std::string folder = report_->tracks.empty() ? path_to_utf8(settings_.output_dir)
                                                       : path_to_utf8(report_->tracks.front().output.parent_path());
    if (missing == 0) {
        show_notice(ui::NoticeKind::success,
                    std::to_string(report_->tracks.size()) + " tracks copied to " +
                        to_string(static_cast<SacdOutput>(settings_.sacd_output)),
                    folder);
    } else {
        show_notice(ui::NoticeKind::warning, "The image does not have all frames",
                    std::to_string(missing) + " frames are missing. Dub wrote silence in their place. " + folder);
    }
}

/// Makes one row for each track of the chosen area, with the status of the copy.
void SacdPage::update_rows() {
    const usize old_count = model_->row_count();
    std::vector<std::vector<std::string>> rows;
    if (const auto* a = area(); a != nullptr) {
        for (usize i = 0; i < a->tracks.size(); ++i) {
            const auto& t = a->tracks[i];
            std::vector<std::string> row(kColumnCount);
            row[kNumber] = std::to_string(t.number);
            row[kTitle] = t.text.title;
            row[kPerformer] = t.text.performer;
            row[kLength] = format_sacd_time(t.frames);
            row[kIsrc] = t.isrc;
            row[kStatus] = i < track_status_.size() ? track_status_[i] : "";
            rows.push_back(std::move(row));
        }
    }
    model_->set_rows(std::move(rows));
    if (model_->row_count() != old_count) {
        table_->rows_changed(root_.context());
    }
    root_.context().invalidate();
}

/// Keeps the state and enables the controls that fit it.
void SacdPage::set_state(State state) {
    state_ = state;
    const bool idle = state == State::empty || state == State::ready;
    image_field_->set_enabled(idle);
    browse_button_->set_enabled(idle);
    read_button_->set_enabled(idle);
    area_list_->set_enabled(state == State::ready && disc_ && disc_->stereo && disc_->multichannel);
    format_->set_enabled(idle);
    rate_->set_enabled(idle && settings_.sacd_output == static_cast<int>(SacdOutput::flac));
    overwrite_box_->set_enabled(idle);
    output_dir_->set_enabled(idle);
    output_button_->set_enabled(idle);
    cancel_button_->set_enabled(state == State::copying);
    copy_button_->set_enabled(can_copy());
    const auto* a = area();
    if (state == State::ready && a != nullptr && a->format == fs::SacdFrameFormat::dst && !can_copy()) {
        copy_button_->set_tooltip("This area has DST frames. Choose DSDIFF: it keeps the DST frames as they are.");
    } else {
        copy_button_->set_tooltip("");
    }
    relayout();
}

/// Shows the notice of the kind with the text, and hides the others.
void SacdPage::show_notice(ui::NoticeKind kind, const std::string& title, const std::string& detail) {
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
std::string SacdPage::notice_text() const {
    for (const auto* n : notices_) {
        if (n->visible()) {
            return n->accessible_name();
        }
    }
    return {};
}

/// Shows the file dialog for SACD images, then opens the chosen file.
void SacdPage::choose_image() {
    ui::FileDialogOptions options;
    options.mode = ui::FileDialogMode::open;
    options.title = "Open an SACD image";
    options.filters = {{"SACD images", {"*.iso"}}, {"All files", {"*"}}};
    if (!image_.empty()) {
        options.folder = image_.parent_path();
    }
    ui::show_file_dialog(root_.context(), std::move(options), [this](ui::FileDialogResult result) {
        if (result.status == ui::FileDialogStatus::failed) {
            show_notice(ui::NoticeKind::error, "The file dialog failed", result.message);
        }
        if (result.status != ui::FileDialogStatus::chosen || result.paths.empty()) {
            return;
        }
        open_image(result.paths.front());
    });
}

/// Shows the folder dialog at the present output folder, then puts the chosen folder in the field.
void SacdPage::choose_output_folder() {
    ui::FileDialogOptions options;
    options.mode = ui::FileDialogMode::folder;
    options.title = "Choose the output folder";
    options.accept_label = "Use this folder";
    options.folder = path_from_utf8(output_dir_->text());
    ui::show_file_dialog(root_.context(), std::move(options), [this](ui::FileDialogResult result) {
        if (result.status == ui::FileDialogStatus::failed) {
            show_notice(ui::NoticeKind::error, "The folder dialog failed", result.message);
        }
        if (result.status != ui::FileDialogStatus::chosen || result.paths.empty()) {
            return;
        }
        set_output_folder(result.paths.front());
    });
}

/// Asks for a layout and a repaint.
void SacdPage::relayout() {
    root_.context().invalidate_layout();
    root_.context().invalidate();
}

}  // namespace dc::dub::app
