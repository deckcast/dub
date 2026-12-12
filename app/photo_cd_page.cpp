// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "photo_cd_page.hpp"

#include <deckcast/base/path.hpp>

#include <algorithm>
#include <array>
#include <cstdio>
#include <utility>

namespace dc::dub::app {

namespace {

/// The columns of the picture table.
enum Col : usize { kNumber, kFile, kLargest, kTurn, kScanned, kStatus, kColumnCount };

/// Gives the table columns.
std::vector<ui::Column> picture_columns() {
    auto col = [](std::string title, f32 width, f32 flex, bool numeric) {
        ui::Column c;
        c.title = std::move(title);
        c.width = width;
        c.flex = flex;
        c.numeric = numeric;
        c.sortable = false;
        return c;
    };
    return {col("#", 44, 0, true),      col("File", 120, 1, false),    col("Largest size", 170, 0, false),
            col("Turn", 110, 0, false), col("Scanned", 100, 0, false), col("Status", 200, 1, false)};
}

/// The texts of the size list, from the smallest.
constexpr std::array<fs::PcdLevel, 5> kLevels{fs::PcdLevel::base16, fs::PcdLevel::base4, fs::PcdLevel::base,
                                              fs::PcdLevel::four_base, fs::PcdLevel::sixteen_base};

/// Gives the text of a rotation code.
const char* turn_name(u8 rotation) noexcept {
    switch (rotation & 3U) {
        case 1: return "90° left";
        case 2: return "180°";
        case 3: return "90° right";
        default: return "None";
    }
}

/// Gives a time in seconds from 1970 as "YYYY-MM-DD" (UTC), with the civil calendar.
std::string format_date(s64 seconds) {
    s64 days = seconds / 86400;
    if (seconds % 86400 < 0) {
        --days;
    }
    days += 719468;
    const s64 era = (days >= 0 ? days : days - 146096) / 146097;
    const s64 doe = days - era * 146097;
    const s64 yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const s64 doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const s64 mp = (5 * doy + 2) / 153;
    const s64 d = doy - (153 * mp + 2) / 5 + 1;
    const s64 m = mp < 10 ? mp + 3 : mp - 9;
    const s64 y = yoe + era * 400 + (m <= 2 ? 1 : 0);
    std::array<char, 64> text{};
    std::snprintf(text.data(), text.size(), "%04lld-%02lld-%02lld", static_cast<long long>(y),
                  static_cast<long long>(m), static_cast<long long>(d));
    return text.data();
}

/// Reads the disc and the thumbnail of each picture.
Result<OpenPhotoCd> read_disc(const std::filesystem::path& image) {
    auto open = PhotoCdImage::open(image);
    if (!open.ok()) {
        return open.error();
    }
    OpenPhotoCd out;
    out.disc = open.value()->disc();
    for (const auto& p : out.disc.pictures) {
        auto thumb = open.value()->thumbnail(p.number);
        out.thumbs.push_back(thumb.ok() ? std::make_shared<const ui::Image>(to_ui_image(thumb.value())) : nullptr);
    }
    return out;
}

}  // namespace

/// Names the level and gives its luma size.
std::string describe_pcd_level(fs::PcdLevel level) {
    return std::string(fs::to_string(level)) + " (" + std::to_string(fs::pcd_width(level)) + " x " +
           std::to_string(fs::pcd_height(level)) + ")";
}

/// Copies each pixel and makes it opaque.
ui::Image to_ui_image(const fs::PcdRgb& picture) {
    ui::Image image;
    image.width = static_cast<int>(picture.width);
    image.height = static_cast<int>(picture.height);
    const usize count = usize{picture.width} * picture.height;
    image.pixels.resize(count);
    for (usize i = 0; i < count && i * 3 + 2 < picture.rgb.size(); ++i) {
        image.pixels[i] = {picture.rgb[i * 3], picture.rgb[i * 3 + 1], picture.rgb[i * 3 + 2], 255};
    }
    return image;
}

/// Keeps the references, makes the widgets and shows the empty state.
PhotoCdPage::PhotoCdPage(ui::Root& root, Shell& shell, Poster post, AppSettings& settings)
    : root_(root),
      shell_(shell),
      post_(std::move(post)),
      settings_(settings),
      model_(std::make_shared<ui::StringTableModel>()) {
    build();
    set_state(State::empty);
}

/// Stops a copy and waits for the worker.
PhotoCdPage::~PhotoCdPage() {
    cancel_ = true;
    wait_for_worker();
}

/// Lays out the page from the top: header, notices, disc facts, table and preview, options, output, progress.
void PhotoCdPage::build() {
    auto& page = shell_.page(Page::copy_photo_cd);
    page.set_gap(12.0f);

    auto& header = page.emplace<ui::Stack>(ui::Axis::horizontal, 10.0f);
    header.set_align(ui::Align::center);
    header.emplace<ui::Label>("Copy a Photo CD", ui::TextRole::heading);
    image_field_ = &header.emplace<ui::TextField>("", "Photo CD image (.cue, .bin or .iso)");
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

    disc_label_ = &page.emplace<ui::Label>("No image is open.", ui::TextRole::body);

    auto& middle = page.emplace<ui::Stack>(ui::Axis::horizontal, 12.0f);
    middle.set_flex(1);
    table_ = &middle.emplace<ui::Table>(picture_columns(), model_, ui::SelectionMode::single);
    table_->set_flex(1);
    table_->set_grid_lines(ui::GridLines::both);
    table_->on_selection_change([this] {
        const auto rows = table_->selected_rows();
        if (!rows.empty()) {
            preview(rows.front());
        }
    });
    auto& side = middle.emplace<ui::Stack>(ui::Axis::vertical, 8.0f);
    preview_ = &side.emplace<ui::ImageView>(240.0f, 240.0f);
    preview_->set_placeholder(ui::Icon::disc, "No picture");
    preview_label_ = &side.emplace<ui::Label>("", ui::TextRole::caption);
    preview_label_->set_fixed_size({240, 0});

    auto& copy_row = page.emplace<ui::Stack>(ui::Axis::horizontal, 10.0f);
    copy_row.set_align(ui::Align::center);
    format_ = &copy_row.emplace<ui::SegmentedControl>(std::vector<std::string>{"PNG", "TIFF"},
                                                      std::clamp(settings_.photo_cd_format, 0, 1));
    format_->set_fixed_size({130, 0});
    format_->on_change([this](int i) { choose_format(static_cast<PictureFormat>(i)); });
    std::vector<std::string> levels;
    for (const auto l : kLevels) {
        levels.push_back(describe_pcd_level(l));
    }
    level_ = &copy_row.emplace<ui::Dropdown>(levels, static_cast<usize>(std::clamp(settings_.photo_cd_level, 0, 4)));
    level_->set_fixed_size({200, 0});
    level_->on_change([this](usize i) { choose_level(kLevels[std::min<usize>(i, kLevels.size() - 1)]); });
    color_ = &copy_row.emplace<ui::Dropdown>(std::vector<std::string>{"Kodak colours", "sRGB"},
                                             settings_.photo_cd_color == 1 ? usize{1} : usize{0});
    color_->set_fixed_size({140, 0});
    color_->on_change([this](usize i) { settings_.photo_cd_color = i == 1 ? 1 : 0; });
    upright_box_ = &copy_row.emplace<ui::CheckBox>("Turn upright", settings_.photo_cd_upright);
    upright_box_->on_change([this](bool on) { settings_.photo_cd_upright = on; });
    overwrite_box_ = &copy_row.emplace<ui::CheckBox>("Replace files", false);

    auto& output_row = page.emplace<ui::Stack>(ui::Axis::horizontal, 10.0f);
    output_row.set_align(ui::Align::center);
    output_dir_ = &output_row.emplace<ui::TextField>(path_to_utf8(settings_.output_dir), "Output folder");
    output_dir_->set_flex(1);
    output_dir_->on_change([this](const std::string& t) { settings_.output_dir = path_from_utf8(t); });
    output_button_ = &output_row.emplace<ui::Button>("Browse...");
    output_button_->on_click([this] { choose_output_folder(); });
    cancel_button_ = &output_row.emplace<ui::Button>("Cancel");
    cancel_button_->on_click([this] { cancel(); });
    copy_button_ = &output_row.emplace<ui::Button>("Copy pictures", ui::ButtonKind::primary);
    copy_button_->on_click([this] { start_copy(); });

    auto& progress_row = page.emplace<ui::Stack>(ui::Axis::horizontal, 12.0f);
    progress_row.set_align(ui::Align::center);
    progress_ = &progress_row.emplace<ui::ProgressBar>(0.0f);
    progress_->set_flex(1);
    progress_text_ = &progress_row.emplace<ui::Label>("", ui::TextRole::value);
    progress_text_->set_fixed_size({220, 0});
}

/// Starts a job on a new worker thread, after the previous one ended.
void PhotoCdPage::run_worker(std::function<void()> job) {
    wait_for_worker();
    cancel_ = false;
    worker_ = std::thread(std::move(job));
}

/// Joins the worker thread.
void PhotoCdPage::wait_for_worker() {
    if (worker_.joinable()) {
        worker_.join();
    }
}

/// Reads the disc on the worker thread. A copy in progress keeps the image.
void PhotoCdPage::open_image(const std::filesystem::path& image) {
    if (state_ == State::copying || state_ == State::reading) {
        return;
    }
    image_field_->set_text(path_to_utf8(image));
    set_state(State::reading);
    show_notice(ui::NoticeKind::info, "Reading the image", "INFO.PCD, the Image Pacs and the thumbnails");
    run_worker([this, image] {
        auto disc = read_disc(image);
        post_([this, image, disc = std::move(disc)]() mutable { apply_disc(image, std::move(disc)); });
    });
}

/// Keeps the disc, fills the table and shows the first picture.
void PhotoCdPage::apply_disc(std::filesystem::path image, Result<OpenPhotoCd> disc) {
    report_.reset();
    status_.clear();
    progress_->set_progress(0.0f);
    progress_text_->set_text("");
    if (!disc.ok()) {
        disc_.reset();
        image_.clear();
        disc_label_->set_text("No image is open.");
        preview_->clear_image();
        preview_label_->set_text("");
        update_rows();
        set_state(State::empty);
        const bool not_pcd = disc.error().code == ErrorCode::parse || disc.error().code == ErrorCode::not_found;
        show_notice(ui::NoticeKind::error, not_pcd ? "This is not a Photo CD image" : "The image could not be read",
                    disc.error().message);
        return;
    }
    image_ = std::move(image);
    disc_ = std::move(disc).value();
    const auto& d = disc_->disc;
    std::string text = "Photo CD";
    if (d.info) {
        text += " " + d.info->serial;
        if (d.info->created != 0) {
            text += ", made " + format_date(d.info->created);
        }
    }
    text += ", " + std::to_string(d.pictures.size()) + (d.pictures.size() == 1 ? " picture" : " pictures");
    disc_label_->set_text(text);
    show_notice(ui::NoticeKind::info, "", "");
    update_rows();
    set_state(State::ready);
    if (!d.pictures.empty()) {
        table_->preselect(0);
        preview(0);
    }
}

/// Shows the thumbnail and one line of facts of the picture.
void PhotoCdPage::preview(usize index) {
    if (!disc_ || index >= disc_->disc.pictures.size()) {
        return;
    }
    const auto& p = disc_->disc.pictures[index];
    if (index < disc_->thumbs.size() && disc_->thumbs[index]) {
        preview_->set_image(disc_->thumbs[index]);
    } else {
        preview_->clear_image();
    }
    preview_label_->set_text(p.name + ": up to " + describe_pcd_level(p.info.top));
    root_.context().invalidate();
}

/// Keeps the format in the settings.
void PhotoCdPage::choose_format(PictureFormat format) {
    settings_.photo_cd_format = static_cast<int>(format);
    if (format_->selected() != static_cast<int>(format)) {
        format_->set_selected(static_cast<int>(format));
    }
}

/// Keeps the size in the settings.
void PhotoCdPage::choose_level(fs::PcdLevel level) {
    settings_.photo_cd_level = static_cast<int>(level);
    if (level_->selected() != static_cast<usize>(level)) {
        level_->set_selected(static_cast<usize>(level));
    }
}

/// Puts the folder in the field and in the settings.
void PhotoCdPage::set_output_folder(const std::filesystem::path& folder) {
    output_dir_->set_text(path_to_utf8(folder));
    settings_.output_dir = folder;
    relayout();
}

/// Tells if a copy can start: an image with pictures is open.
bool PhotoCdPage::can_copy() const noexcept {
    return state_ == State::ready && disc_ && !disc_->disc.pictures.empty();
}

/// Makes the settings from the controls and copies on the worker thread, with the progress in the bar.
void PhotoCdPage::start_copy() {
    if (!can_copy()) {
        return;
    }
    PhotoCdCopySettings settings;
    settings.output_dir = settings_.output_dir;
    settings.format = static_cast<PictureFormat>(settings_.photo_cd_format);
    settings.level = kLevels[static_cast<usize>(std::clamp(settings_.photo_cd_level, 0, 4))];
    settings.color = settings_.photo_cd_color == 1 ? fs::PcdColor::srgb : fs::PcdColor::kodak;
    settings.upright = settings_.photo_cd_upright;
    settings.overwrite = overwrite_box_->checked();
    if (settings.output_dir.empty()) {
        show_notice(ui::NoticeKind::warning, "Choose an output folder", "The files go into this folder.");
        return;
    }
    const usize count = disc_->disc.pictures.size();
    status_.assign(count, "Waiting");
    update_rows();
    report_.reset();
    set_state(State::copying);
    show_notice(ui::NoticeKind::info, "", "");
    progress_->set_progress(0.0f);
    progress_text_->set_text("Copying");
    auto progress = [this, count](int picture, f64 fraction) {
        post_([this, count, picture, fraction] {
            if (state_ != State::copying) {
                return;
            }
            const auto k = static_cast<usize>(std::max(0, picture - 1));
            for (usize i = 0; i < status_.size(); ++i) {
                if (i < k) {
                    status_[i] = "Copied";
                } else if (i == k) {
                    status_[i] = fraction >= 1.0 ? "Copied" : "Copying";
                }
            }
            update_rows();
            progress_->set_progress(static_cast<f32>(fraction));
            progress_text_->set_text("Picture " + std::to_string(picture) + " of " + std::to_string(count));
            shell_.set_job("Photo CD copy", "Picture " + std::to_string(picture), static_cast<f32>(fraction));
            root_.context().invalidate();
        });
    };
    shell_.set_job("Photo CD copy", "Starting", 0.0f);
    run_worker([this, image = image_, settings, progress] {
        auto report = copy_photo_cd_file(image, settings, progress, &cancel_);
        post_([this, report = std::move(report)]() mutable { apply_report(std::move(report)); });
    });
}

/// Asks the worker to stop before the next picture.
void PhotoCdPage::cancel() {
    if (state_ == State::copying) {
        cancel_ = true;
        progress_text_->set_text("Cancelling...");
    }
}

/// Shows the status of each picture and a notice with the folder or the error.
void PhotoCdPage::apply_report(Result<PhotoCdCopyReport> report) {
    shell_.set_job("", "", 0.0f);
    if (!report.ok()) {
        for (auto& s : status_) {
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
    usize damaged = 0;
    for (const auto& p : report_->pictures) {
        const auto i = static_cast<usize>(p.number - 1);
        if (i >= status_.size()) {
            continue;
        }
        std::string status = "Copied, " + std::to_string(p.width) + " x " + std::to_string(p.height);
        if (p.bad_rows > 0) {
            status += ", " + std::to_string(p.bad_rows) + " bad rows";
            ++damaged;
        }
        status_[i] = std::move(status);
    }
    update_rows();
    progress_->set_progress(1.0f);
    progress_text_->set_text("Done");
    set_state(State::ready);
    const std::string folder = report_->pictures.empty() ? path_to_utf8(settings_.output_dir)
                                                         : path_to_utf8(report_->pictures.front().output.parent_path());
    if (damaged == 0) {
        show_notice(ui::NoticeKind::success,
                    std::to_string(report_->pictures.size()) + " pictures copied to " +
                        (settings_.photo_cd_format == 1 ? "TIFF" : "PNG"),
                    folder);
    } else {
        show_notice(ui::NoticeKind::warning, "Some pictures have damaged rows",
                    std::to_string(damaged) + " pictures. Dub used the lower resolution in their place. " + folder);
    }
}

/// Makes one row for each picture, with the status of the copy.
void PhotoCdPage::update_rows() {
    const usize old_count = model_->row_count();
    std::vector<std::vector<std::string>> rows;
    if (disc_) {
        const auto& pictures = disc_->disc.pictures;
        for (usize i = 0; i < pictures.size(); ++i) {
            const auto& p = pictures[i];
            std::vector<std::string> row(kColumnCount);
            row[kNumber] = std::to_string(p.number);
            row[kFile] = p.name;
            row[kLargest] = describe_pcd_level(p.info.top);
            row[kTurn] = turn_name(p.info.rotation);
            row[kScanned] = p.info.scanned ? format_date(*p.info.scanned) : "";
            row[kStatus] = i < status_.size() ? status_[i] : "";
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
void PhotoCdPage::set_state(State state) {
    state_ = state;
    const bool idle = state == State::empty || state == State::ready;
    image_field_->set_enabled(idle);
    browse_button_->set_enabled(idle);
    read_button_->set_enabled(idle);
    format_->set_enabled(idle);
    level_->set_enabled(idle);
    color_->set_enabled(idle);
    upright_box_->set_enabled(idle);
    overwrite_box_->set_enabled(idle);
    output_dir_->set_enabled(idle);
    output_button_->set_enabled(idle);
    cancel_button_->set_enabled(state == State::copying);
    copy_button_->set_enabled(can_copy());
    relayout();
}

/// Shows the notice of the kind with the text, and hides the others.
void PhotoCdPage::show_notice(ui::NoticeKind kind, const std::string& title, const std::string& detail) {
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
std::string PhotoCdPage::notice_text() const {
    for (const auto* n : notices_) {
        if (n->visible()) {
            return n->accessible_name();
        }
    }
    return {};
}

/// Shows the file dialog for Photo CD images, then opens the chosen file.
void PhotoCdPage::choose_image() {
    ui::FileDialogOptions options;
    options.mode = ui::FileDialogMode::open;
    options.title = "Open a Photo CD image";
    options.filters = {{"Disc images", {"*.cue", "*.bin", "*.iso"}}, {"All files", {"*"}}};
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
void PhotoCdPage::choose_output_folder() {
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
void PhotoCdPage::relayout() {
    root_.context().invalidate_layout();
    root_.context().invalidate();
}

}  // namespace dc::dub::app
