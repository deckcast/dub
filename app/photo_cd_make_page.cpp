// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "photo_cd_make_page.hpp"

#include <deckcast/base/path.hpp>
#include <deckcast/dub/photo_cd_copy.hpp>
#include <deckcast/fs/photo_cd_writer.hpp>

#include "photo_cd_page.hpp"

#include <algorithm>
#include <array>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <set>
#include <utility>

namespace dc::dub::app {

namespace {

/// The columns of the picture table.
enum Col : usize { kNumber, kFile, kSize, kFolder, kStatus, kColumnCount };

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
    return {col("#", 44, 0, true), col("File", 160, 1, false), col("Size", 120, 0, false), col("Folder", 160, 1, false),
            col("Status", 160, 1, false)};
}

/// The levels of the size list, from the smallest.
constexpr std::array<fs::PcdLevel, 3> kLevels{fs::PcdLevel::base, fs::PcdLevel::four_base, fs::PcdLevel::sixteen_base};

/// The largest side of a preview.
constexpr u32 kThumbSide = 240;

/// Gives the default BIN file: PHOTO_CD.BIN in the output folder.
std::filesystem::path default_output(const AppSettings& settings) {
    return settings.output_dir / "PHOTO_CD.BIN";
}

/// Gives the level of the settings.
fs::PcdLevel make_level(const AppSettings& settings) {
    return kLevels[static_cast<usize>(std::clamp(settings.photo_cd_make_level, 0, 2))];
}

}  // namespace

/// Maps the choice to the two settings of the make.
void apply_cdi_choice(int choice, PhotoCdMakeSettings& settings) {
    constexpr std::array<u16, 5> kHold{0, 0, 5, 8, 15};
    settings.cdi_viewer = choice != 0;
    settings.cdi_hold_seconds = choice >= 0 && choice <= 4 ? kHold[static_cast<usize>(choice)] : u16{8};
}

/// Reads the picture with the reader of the make (or the Base/16 level of an Image Pac), then
/// scales it down to fit the preview.
MakeSource read_make_source(const std::filesystem::path& file) {
    MakeSource out;
    out.file = file;
    std::string ext = file.extension().string();
    std::transform(ext.begin(), ext.end(), ext.begin(), [](char c) { return static_cast<char>(std::tolower(c)); });
    Result<fs::PcdRgb> picture = fail(ErrorCode::parse, "");
    if (ext == ".pcd") {
        std::ifstream in(file, std::ios::binary);
        std::vector<u8> pac((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        auto info = fs::read_image_pac_info(pac);
        if (!info.ok()) {
            out.error = info.error().message;
            return out;
        }
        out.width = fs::pcd_width(info.value().top);
        out.height = fs::pcd_height(info.value().top);
        if ((info.value().rotation & 1U) != 0) {
            std::swap(out.width, out.height);
        }
        picture = decode_picture(pac, fs::PcdLevel::base16, fs::PcdColor::kodak, true);
    } else {
        picture = read_picture_file(file);
        if (picture.ok()) {
            out.width = picture.value().width;
            out.height = picture.value().height;
        }
    }
    if (!picture.ok()) {
        out.error = picture.error().message;
        out.width = 0;
        out.height = 0;
        return out;
    }
    const auto& p = picture.value();
    const f64 scale = std::min(1.0, static_cast<f64>(kThumbSide) / static_cast<f64>(std::max(p.width, p.height)));
    const auto w = std::max<u32>(1, static_cast<u32>(static_cast<f64>(p.width) * scale + 0.5));
    const auto h = std::max<u32>(1, static_cast<u32>(static_cast<f64>(p.height) * scale + 0.5));
    out.thumb = std::make_shared<const ui::Image>(to_ui_image(fs::resize_rgb(p, w, h)));
    return out;
}

/// Keeps the references, makes the widgets and shows the empty list.
PhotoCdMakePage::PhotoCdMakePage(ui::Root& root, Shell& shell, Poster post, AppSettings& settings)
    : root_(root),
      shell_(shell),
      post_(std::move(post)),
      settings_(settings),
      model_(std::make_shared<ui::StringTableModel>()) {
    build();
    update_rows();
    set_state(State::idle);
}

/// Stops a make and waits for the worker.
PhotoCdMakePage::~PhotoCdMakePage() {
    cancel_ = true;
    wait_for_worker();
}

/// Lays out the page from the top: header, notices, summary, table and preview, options, output, progress.
void PhotoCdMakePage::build() {
    auto& page = shell_.page(Page::create_photo_cd);
    page.set_gap(12.0f);

    auto& header = page.emplace<ui::Stack>(ui::Axis::horizontal, 10.0f);
    header.set_align(ui::Align::center);
    auto& title = header.emplace<ui::Label>("Make a Photo CD", ui::TextRole::heading);
    title.set_flex(1);
    add_button_ = &header.emplace<ui::Button>("Add pictures...");
    add_button_->on_click([this] { choose_pictures(); });
    folder_button_ = &header.emplace<ui::Button>("Add folder...");
    folder_button_->on_click([this] { choose_folder(); });
    remove_button_ = &header.emplace<ui::Button>("Remove");
    remove_button_->on_click([this] { remove_selected(); });
    clear_button_ = &header.emplace<ui::Button>("Clear");
    clear_button_->on_click([this] { clear(); });

    for (const auto kind :
         {ui::NoticeKind::info, ui::NoticeKind::success, ui::NoticeKind::warning, ui::NoticeKind::error}) {
        auto& n = page.emplace<ui::Notice>(kind, "");
        n.set_visible(false);
        notices_.push_back(&n);
    }

    summary_label_ = &page.emplace<ui::Label>("", ui::TextRole::body);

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

    auto& options_row = page.emplace<ui::Stack>(ui::Axis::horizontal, 10.0f);
    options_row.set_align(ui::Align::center);
    std::vector<std::string> levels;
    for (const auto l : kLevels) {
        levels.push_back("Up to " + describe_pcd_level(l));
    }
    level_ =
        &options_row.emplace<ui::Dropdown>(levels, static_cast<usize>(std::clamp(settings_.photo_cd_make_level, 0, 2)));
    level_->set_fixed_size({240, 0});
    level_->on_change([this](usize i) {
        settings_.photo_cd_make_level = static_cast<int>(std::min<usize>(i, kLevels.size() - 1));
        update_rows();
    });
    color_ = &options_row.emplace<ui::Dropdown>(std::vector<std::string>{"Kodak colours", "sRGB"},
                                                settings_.photo_cd_make_color == 1 ? usize{1} : usize{0});
    color_->set_fixed_size({140, 0});
    color_->on_change([this](usize i) { settings_.photo_cd_make_color = i == 1 ? 1 : 0; });
    cdi_ = &options_row.emplace<ui::Dropdown>(
        std::vector<std::string>{"No CD-i viewer", "CD-i: click to go on", "CD-i: 5 s each", "CD-i: 8 s each",
                                 "CD-i: 15 s each"},
        static_cast<usize>(std::clamp(settings_.photo_cd_make_cdi, 0, 4)));
    cdi_->set_fixed_size({190, 0});
    cdi_->on_change([this](usize i) { settings_.photo_cd_make_cdi = static_cast<int>(std::min<usize>(i, 4)); });
    overwrite_box_ = &options_row.emplace<ui::CheckBox>("Replace files", false);

    auto& output_row = page.emplace<ui::Stack>(ui::Axis::horizontal, 10.0f);
    output_row.set_align(ui::Align::center);
    output_file_ = &output_row.emplace<ui::TextField>(path_to_utf8(default_output(settings_)), "Disc image (.bin)");
    output_file_->set_flex(1);
    output_button_ = &output_row.emplace<ui::Button>("Browse...");
    output_button_->on_click([this] { choose_output_file(); });
    cancel_button_ = &output_row.emplace<ui::Button>("Cancel");
    cancel_button_->on_click([this] { cancel(); });
    make_button_ = &output_row.emplace<ui::Button>("Make Photo CD", ui::ButtonKind::primary);
    make_button_->on_click([this] { start_make(); });

    auto& progress_row = page.emplace<ui::Stack>(ui::Axis::horizontal, 12.0f);
    progress_row.set_align(ui::Align::center);
    progress_ = &progress_row.emplace<ui::ProgressBar>(0.0f);
    progress_->set_flex(1);
    progress_text_ = &progress_row.emplace<ui::Label>("", ui::TextRole::value);
    progress_text_->set_fixed_size({220, 0});
}

/// Starts a job on a new worker thread, after the previous one ended.
void PhotoCdMakePage::run_worker(std::function<void()> job) {
    wait_for_worker();
    cancel_ = false;
    worker_ = std::thread(std::move(job));
}

/// Joins the worker thread.
void PhotoCdMakePage::wait_for_worker() {
    if (worker_.joinable()) {
        worker_.join();
    }
}

/// Lists the folders and reads each new picture on the worker thread.
void PhotoCdMakePage::add_pictures(const std::vector<std::filesystem::path>& paths) {
    if (state_ != State::idle || paths.empty()) {
        return;
    }
    std::set<std::filesystem::path> known;
    for (const auto& s : sources_) {
        known.insert(s.file);
    }
    set_state(State::reading);
    show_notice(ui::NoticeKind::info, "Reading the pictures", "Dub reads each picture for its size and a preview.");
    run_worker([this, paths, known = std::move(known)]() mutable {
        std::vector<MakeSource> sources;
        std::vector<std::string> errors;
        const auto add = [&](const std::filesystem::path& file) {
            if (known.insert(file).second) {
                sources.push_back(read_make_source(file));
            }
        };
        for (const auto& p : paths) {
            std::error_code ec;
            if (std::filesystem::is_directory(p, ec)) {
                auto files = list_photo_cd_sources(p);
                if (!files.ok()) {
                    errors.push_back(files.error().message);
                    continue;
                }
                for (const auto& f : files.value()) {
                    add(f);
                }
            } else {
                add(p);
            }
        }
        post_([this, sources = std::move(sources), errors = std::move(errors)]() mutable {
            apply_sources(std::move(sources), std::move(errors));
        });
    });
}

/// Appends the pictures, and tells about the pictures that did not read.
void PhotoCdMakePage::apply_sources(std::vector<MakeSource> sources, std::vector<std::string> errors) {
    const usize first = sources_.size();
    usize bad = 0;
    for (auto& s : sources) {
        bad += s.error.empty() ? usize{0} : usize{1};
        sources_.push_back(std::move(s));
    }
    report_.reset();
    status_.clear();
    update_rows();
    set_state(State::idle);
    if (!errors.empty()) {
        show_notice(ui::NoticeKind::error, "A folder could not be read", errors.front());
    } else if (bad > 0) {
        show_notice(ui::NoticeKind::warning, std::to_string(bad) + " pictures could not be read",
                    "Remove them before you make the disc. The Status column gives the reason.");
    } else if (sources_.size() == first) {
        show_notice(ui::NoticeKind::warning, "No new pictures",
                    "Dub takes JPEG, PNG, BMP, GIF and TGA files, and Image Pacs (.PCD).");
    } else {
        show_notice(ui::NoticeKind::info, "", "");
    }
    if (first < sources_.size()) {
        table_->preselect(first);
        preview(first);
    }
}

/// Removes the selected row and shows the next one.
void PhotoCdMakePage::remove_selected() {
    if (state_ != State::idle) {
        return;
    }
    const auto rows = table_->selected_rows();
    if (rows.empty() || rows.front() >= sources_.size()) {
        return;
    }
    const usize index = rows.front();
    sources_.erase(sources_.begin() + static_cast<std::ptrdiff_t>(index));
    status_.clear();
    update_rows();
    if (!sources_.empty()) {
        const usize next = std::min(index, sources_.size() - 1);
        table_->preselect(next);
        preview(next);
    } else {
        preview_->clear_image();
        preview_label_->set_text("");
    }
    set_state(State::idle);
}

/// Empties the list and the preview.
void PhotoCdMakePage::clear() {
    if (state_ != State::idle) {
        return;
    }
    sources_.clear();
    status_.clear();
    report_.reset();
    preview_->clear_image();
    preview_label_->set_text("");
    show_notice(ui::NoticeKind::info, "", "");
    update_rows();
    set_state(State::idle);
}

/// Puts the file in the field.
void PhotoCdMakePage::set_output_file(const std::filesystem::path& file) {
    output_file_->set_text(path_to_utf8(file));
    relayout();
}

/// Shows the preview and the size of the picture, or why it did not read.
void PhotoCdMakePage::preview(usize index) {
    if (index >= sources_.size()) {
        return;
    }
    const auto& s = sources_[index];
    if (s.thumb) {
        preview_->set_image(s.thumb);
    } else {
        preview_->clear_image();
    }
    preview_label_->set_text(
        path_to_utf8(s.file.filename()) +
        (s.error.empty() ? ": " + std::to_string(s.width) + " x " + std::to_string(s.height) : ": " + s.error));
    root_.context().invalidate();
}

/// Tells if a make can start: the list has pictures and each one read.
bool PhotoCdMakePage::can_make() const noexcept {
    return state_ == State::idle && !sources_.empty() &&
           std::all_of(sources_.begin(), sources_.end(), [](const MakeSource& s) { return s.error.empty(); });
}

/// Makes the settings from the controls and makes the disc image on the worker thread.
void PhotoCdMakePage::start_make() {
    if (!can_make()) {
        return;
    }
    PhotoCdMakeSettings settings;
    for (const auto& s : sources_) {
        settings.pictures.push_back(s.file);
    }
    settings.output = path_from_utf8(output_file_->text());
    settings.level = make_level(settings_);
    settings.color = settings_.photo_cd_make_color == 1 ? fs::PcdColor::srgb : fs::PcdColor::kodak;
    settings.overwrite = overwrite_box_->checked();
    apply_cdi_choice(settings_.photo_cd_make_cdi, settings);
    if (settings.output.empty() || settings.output.filename().empty()) {
        show_notice(ui::NoticeKind::warning, "Choose the disc image file",
                    "Dub writes the BIN file and a CUE sheet with the same name.");
        return;
    }
    const usize count = sources_.size();
    status_.assign(count, "Waiting");
    update_rows();
    report_.reset();
    set_state(State::making);
    show_notice(ui::NoticeKind::info, "", "");
    progress_->set_progress(0.0f);
    progress_text_->set_text("Encoding");
    auto progress = [this, count](int picture, f64 fraction) {
        post_([this, count, picture, fraction] {
            if (state_ != State::making) {
                return;
            }
            const auto done = picture > 0 ? static_cast<usize>(picture) : count;
            for (usize i = 0; i < status_.size() && i < done; ++i) {
                status_[i] = "Encoded";
            }
            update_rows();
            progress_->set_progress(static_cast<f32>(fraction));
            const std::string text = picture > 0 ? "Picture " + std::to_string(picture) + " of " + std::to_string(count)
                                                 : std::string("Writing the disc image");
            progress_text_->set_text(text);
            shell_.set_job("Photo CD", text, static_cast<f32>(fraction));
            root_.context().invalidate();
        });
    };
    shell_.set_job("Photo CD", "Starting", 0.0f);
    run_worker([this, settings = std::move(settings), progress] {
        auto report = make_photo_cd(settings, progress, &cancel_);
        post_([this, report = std::move(report)]() mutable { apply_report(std::move(report)); });
    });
}

/// Asks the worker to stop at the next picture or the next read.
void PhotoCdMakePage::cancel() {
    if (state_ == State::making) {
        cancel_ = true;
        progress_text_->set_text("Cancelling...");
    }
}

/// Shows the status of each picture and a notice with the files or the error.
void PhotoCdMakePage::apply_report(Result<PhotoCdMakeReport> report) {
    shell_.set_job("", "", 0.0f);
    if (!report.ok()) {
        status_.assign(sources_.size(), "");
        update_rows();
        set_state(State::idle);
        progress_->set_progress(0.0f);
        progress_text_->set_text("");
        const bool cancelled = cancel_ && report.error().code == ErrorCode::conflict;
        show_notice(cancelled ? ui::NoticeKind::warning : ui::NoticeKind::error,
                    cancelled ? "The Photo CD was cancelled" : "The Photo CD could not be made",
                    report.error().message);
        return;
    }
    report_ = std::move(report).value();
    status_.assign(sources_.size(), "On the disc");
    update_rows();
    progress_->set_progress(1.0f);
    progress_text_->set_text("Done");
    set_state(State::idle);
    const u64 mb = report_->sectors * 2352 / 1'000'000;
    show_notice(ui::NoticeKind::success,
                "Photo CD " + report_->serial + " made: " + std::to_string(report_->pictures) + " pictures, " +
                    std::to_string(mb) + " MB",
                path_to_utf8(report_->cue) + ". Burn it as a CD-ROM XA disc. A CD-i player cannot show it.");
}

/// Makes one row for each picture, and the summary line.
void PhotoCdMakePage::update_rows() {
    const usize old_count = model_->row_count();
    std::vector<std::vector<std::string>> rows;
    usize bad = 0;
    for (usize i = 0; i < sources_.size(); ++i) {
        const auto& s = sources_[i];
        std::vector<std::string> row(kColumnCount);
        row[kNumber] = std::to_string(i + 1);
        row[kFile] = path_to_utf8(s.file.filename());
        row[kSize] = s.error.empty() ? std::to_string(s.width) + " x " + std::to_string(s.height) : "";
        row[kFolder] = path_to_utf8(s.file.parent_path().filename());
        if (!s.error.empty()) {
            row[kStatus] = "Cannot read";
            ++bad;
        } else {
            row[kStatus] = i < status_.size() ? status_[i] : "";
        }
        rows.push_back(std::move(row));
    }
    model_->set_rows(std::move(rows));
    if (model_->row_count() != old_count) {
        table_->rows_changed(root_.context());
    }
    if (sources_.empty()) {
        summary_label_->set_text("Add pictures or a folder of pictures. Each picture becomes an Image Pac.");
    } else {
        std::string text = std::to_string(sources_.size()) + (sources_.size() == 1 ? " picture" : " pictures") +
                           ", stored up to " + describe_pcd_level(make_level(settings_));
        if (bad > 0) {
            text += ", " + std::to_string(bad) + " cannot be read";
        }
        summary_label_->set_text(text);
    }
    root_.context().invalidate();
}

/// Keeps the state and enables the controls that fit it.
void PhotoCdMakePage::set_state(State state) {
    state_ = state;
    const bool idle = state == State::idle;
    add_button_->set_enabled(idle);
    folder_button_->set_enabled(idle);
    remove_button_->set_enabled(idle && !sources_.empty());
    clear_button_->set_enabled(idle && !sources_.empty());
    level_->set_enabled(idle);
    color_->set_enabled(idle);
    overwrite_box_->set_enabled(idle);
    output_file_->set_enabled(idle);
    output_button_->set_enabled(idle);
    cancel_button_->set_enabled(state == State::making);
    make_button_->set_enabled(can_make());
    relayout();
}

/// Shows the notice of the kind with the text, and hides the others.
void PhotoCdMakePage::show_notice(ui::NoticeKind kind, const std::string& title, const std::string& detail) {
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
std::string PhotoCdMakePage::notice_text() const {
    for (const auto* n : notices_) {
        if (n->visible()) {
            return n->accessible_name();
        }
    }
    return {};
}

/// Shows the file dialog for pictures (more than one), then adds them.
void PhotoCdMakePage::choose_pictures() {
    ui::FileDialogOptions options;
    options.mode = ui::FileDialogMode::open;
    options.multiple = true;
    options.title = "Add pictures";
    options.filters = {{"Pictures", {"*.jpg", "*.jpeg", "*.png", "*.bmp", "*.gif", "*.tga", "*.pcd"}},
                       {"All files", {"*"}}};
    ui::show_file_dialog(root_.context(), std::move(options), [this](ui::FileDialogResult result) {
        if (result.status == ui::FileDialogStatus::failed) {
            show_notice(ui::NoticeKind::error, "The file dialog failed", result.message);
        }
        if (result.status == ui::FileDialogStatus::chosen) {
            add_pictures(result.paths);
        }
    });
}

/// Shows the folder dialog, then adds the pictures of the folder.
void PhotoCdMakePage::choose_folder() {
    ui::FileDialogOptions options;
    options.mode = ui::FileDialogMode::folder;
    options.title = "Add a folder of pictures";
    options.accept_label = "Add this folder";
    ui::show_file_dialog(root_.context(), std::move(options), [this](ui::FileDialogResult result) {
        if (result.status == ui::FileDialogStatus::failed) {
            show_notice(ui::NoticeKind::error, "The folder dialog failed", result.message);
        }
        if (result.status == ui::FileDialogStatus::chosen) {
            add_pictures(result.paths);
        }
    });
}

/// Shows the save dialog for the BIN file, then puts it in the field.
void PhotoCdMakePage::choose_output_file() {
    ui::FileDialogOptions options;
    options.mode = ui::FileDialogMode::save;
    options.title = "Save the Photo CD image";
    options.filters = {{"Disc images", {"*.bin"}}};
    const auto current = path_from_utf8(output_file_->text());
    options.folder = current.parent_path();
    options.file_name = path_to_utf8(current.filename());
    ui::show_file_dialog(root_.context(), std::move(options), [this](ui::FileDialogResult result) {
        if (result.status == ui::FileDialogStatus::failed) {
            show_notice(ui::NoticeKind::error, "The file dialog failed", result.message);
        }
        if (result.status != ui::FileDialogStatus::chosen || result.paths.empty()) {
            return;
        }
        set_output_file(result.paths.front());
    });
}

/// Asks for a layout and a repaint.
void PhotoCdMakePage::relayout() {
    root_.context().invalidate_layout();
    root_.context().invalidate();
}

}  // namespace dc::dub::app
