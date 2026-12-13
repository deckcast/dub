// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "convert_audio_page.hpp"

#include <deckcast/base/path.hpp>

#include <algorithm>
#include <cctype>
#include <system_error>
#include <utility>

namespace dc::dub::app {

namespace {

/// The columns of the file table.
enum Col : usize { kNumber, kFile, kFolder, kStatus, kColumnCount };

/// The extensions that a folder adds, in lower case.
constexpr std::array<std::string_view, 18> kAudioExtensions{".flac", ".wav", ".aif", ".aiff", ".mp3",    ".m4a",
                                                            ".mp4",  ".aac", ".ogg", ".oga",  ".opus",   ".wma",
                                                            ".ape",  ".wv",  ".dsf", ".dff",  ".dsdiff", ".mka"};

/// Gives the table columns.
std::vector<ui::Column> file_columns() {
    auto col = [](std::string title, f32 width, f32 flex, bool numeric) {
        ui::Column c;
        c.title = std::move(title);
        c.width = width;
        c.flex = flex;
        c.numeric = numeric;
        c.sortable = false;
        return c;
    };
    return {col("#", 44, 0, true), col("File", 220, 2, false), col("Folder", 200, 1, false),
            col("Status", 240, 0, false)};
}

/// Gives the text of a rate in kHz, for example "44.1 kHz".
std::string khz(u32 rate) {
    const u32 whole = rate / 1000;
    const u32 tenth = (rate % 1000) / 100;
    return std::to_string(whole) + (tenth != 0 ? "." + std::to_string(tenth) : "") + " kHz";
}

/// Gives the options of the rate list.
std::vector<std::string> rate_options() {
    std::vector<std::string> options{"Keep the rate"};
    for (const auto r : kConvertRates) {
        options.push_back(khz(r));
    }
    return options;
}

/// Gives the index of a rate in the rate list: 0 for "Keep the rate".
usize rate_index(u32 rate) noexcept {
    const auto it = std::find(kConvertRates.begin(), kConvertRates.end(), rate);
    return it == kConvertRates.end() ? 0 : static_cast<usize>(it - kConvertRates.begin()) + 1;
}

/// Gives the index of the bits in the bits list: Keep, 16, 24, 32.
usize bits_index(int bits) noexcept {
    return bits == 16 ? 1 : bits == 24 ? 2 : bits == 32 ? 3 : 0;
}

/// Gives the index of a DSD rate in the DSD rate list.
usize dsd_index(u32 rate) noexcept {
    const auto it = std::find(kConvertDsdRates.begin(), kConvertDsdRates.end(), rate);
    return it == kConvertDsdRates.end() ? 0 : static_cast<usize>(it - kConvertDsdRates.begin());
}

}  // namespace

/// Compares the extension, in lower case, with the list.
bool is_audio_file_name(const std::filesystem::path& file) {
    std::string ext = path_to_utf8(file.extension());
    std::transform(ext.begin(), ext.end(), ext.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return std::find(kAudioExtensions.begin(), kAudioExtensions.end(), ext) != kAudioExtensions.end();
}

/// Keeps the references, finds the formats of the build, makes the widgets and shows the empty list.
ConvertAudioPage::ConvertAudioPage(ui::Root& root, Shell& shell, Poster post, AppSettings& settings)
    : root_(root),
      shell_(shell),
      post_(std::move(post)),
      settings_(settings),
      model_(std::make_shared<ui::StringTableModel>()) {
    for (const auto o : kAudioOutputs) {
        if (can_write(o)) {
            formats_.push_back(o);
        }
    }
    build();
    update_rows();
    set_state(State::idle);
}

/// Stops a conversion and waits for the worker.
ConvertAudioPage::~ConvertAudioPage() {
    cancel_ = true;
    wait_for_worker();
}

/// Lays out the page from the top: header, notices, table, format row, output row, progress.
void ConvertAudioPage::build() {
    auto& page = shell_.page(Page::convert_audio);
    page.set_gap(12.0f);

    auto& header = page.emplace<ui::Stack>(ui::Axis::horizontal, 10.0f);
    header.set_align(ui::Align::center);
    header.emplace<ui::Label>("Convert audio files", ui::TextRole::heading);
    header.emplace<ui::Spacer>();
    add_button_ = &header.emplace<ui::Button>("Add files...");
    add_button_->on_click([this] { choose_files(); });
    clear_button_ = &header.emplace<ui::Button>("Clear list");
    clear_button_->on_click([this] { clear_files(); });

    for (const auto kind :
         {ui::NoticeKind::info, ui::NoticeKind::success, ui::NoticeKind::warning, ui::NoticeKind::error}) {
        auto& n = page.emplace<ui::Notice>(kind, "");
        n.set_visible(false);
        notices_.push_back(&n);
    }

    table_ = &page.emplace<ui::Table>(file_columns(), model_, ui::SelectionMode::single);
    table_->set_flex(1);
    table_->set_grid_lines(ui::GridLines::both);

    auto& format_row = page.emplace<ui::Stack>(ui::Axis::horizontal, 10.0f);
    format_row.set_align(ui::Align::center);
    std::vector<std::string> names;
    for (const auto o : formats_) {
        names.emplace_back(audio_output_name(o));
    }
    const auto wanted = kAudioOutputs[static_cast<usize>(std::clamp(settings_.convert_audio_format, 0, 9))];
    const auto at = std::find(formats_.begin(), formats_.end(), wanted);
    format_ = &format_row.emplace<ui::Dropdown>(
        names, at == formats_.end() ? usize{0} : static_cast<usize>(at - formats_.begin()));
    format_->set_fixed_size({200, 0});
    format_->on_change([this](usize i) {
        if (i < formats_.size()) {
            choose_output(formats_[i]);
        }
    });
    rate_ = &format_row.emplace<ui::Dropdown>(rate_options(), rate_index(settings_.convert_audio_rate));
    rate_->set_fixed_size({150, 0});
    rate_->on_change(
        [this](usize i) { choose_rate(i == 0 ? 0U : kConvertRates[std::min(i - 1, kConvertRates.size() - 1)]); });
    bits_ = &format_row.emplace<ui::Dropdown>(
        std::vector<std::string>{"Keep the bits", "16 bits", "24 bits", "32-bit float"},
        bits_index(settings_.convert_audio_bits));
    bits_->set_fixed_size({150, 0});
    bits_->on_change([this](usize i) {
        static constexpr std::array<int, 4> kBits{0, 16, 24, 32};
        choose_bits(kBits[std::min<usize>(i, 3)]);
    });
    dither_ = &format_row.emplace<ui::Dropdown>(std::vector<std::string>{"No dither", "TPDF dither", "Shaped dither"},
                                                static_cast<usize>(std::clamp(settings_.convert_audio_dither, 0, 2)));
    dither_->set_fixed_size({160, 0});
    dither_->on_change([this](usize i) { settings_.convert_audio_dither = static_cast<int>(std::min<usize>(i, 2)); });
    dsd_rate_ = &format_row.emplace<ui::Dropdown>(std::vector<std::string>{"DSD64", "DSD128", "DSD256"},
                                                  dsd_index(settings_.convert_audio_dsd_rate));
    dsd_rate_->set_fixed_size({120, 0});
    dsd_rate_->on_change([this](usize i) { choose_dsd_rate(kConvertDsdRates[std::min<usize>(i, 2)]); });

    auto& output_row = page.emplace<ui::Stack>(ui::Axis::horizontal, 10.0f);
    output_row.set_align(ui::Align::center);
    output_dir_ = &output_row.emplace<ui::TextField>(path_to_utf8(settings_.convert_audio_dir),
                                                     "Output folder (empty: next to each file)");
    output_dir_->set_flex(1);
    output_dir_->on_change([this](const std::string& t) { settings_.convert_audio_dir = path_from_utf8(t); });
    output_button_ = &output_row.emplace<ui::Button>("Browse...");
    output_button_->on_click([this] { choose_output_folder(); });
    tags_box_ = &output_row.emplace<ui::CheckBox>("Keep tags", settings_.convert_audio_tags);
    tags_box_->on_change([this](bool on) { settings_.convert_audio_tags = on; });
    overwrite_box_ = &output_row.emplace<ui::CheckBox>("Replace files", false);
    cancel_button_ = &output_row.emplace<ui::Button>("Cancel");
    cancel_button_->on_click([this] { cancel(); });
    convert_button_ = &output_row.emplace<ui::Button>("Convert", ui::ButtonKind::primary);
    convert_button_->on_click([this] { start_convert(); });

    auto& progress_row = page.emplace<ui::Stack>(ui::Axis::horizontal, 12.0f);
    progress_row.set_align(ui::Align::center);
    progress_ = &progress_row.emplace<ui::ProgressBar>(0.0f);
    progress_->set_flex(1);
    progress_text_ = &progress_row.emplace<ui::Label>("", ui::TextRole::value);
    progress_text_->set_fixed_size({220, 0});
}

/// Starts a job on a new worker thread, after the previous one ended.
void ConvertAudioPage::run_worker(std::function<void()> job) {
    wait_for_worker();
    cancel_ = false;
    worker_ = std::thread(std::move(job));
}

/// Joins the worker thread.
void ConvertAudioPage::wait_for_worker() {
    if (worker_.joinable()) {
        worker_.join();
    }
}

/// Adds each file, and the audio files of each folder in name order, when they are not in the list.
void ConvertAudioPage::add_files(const std::vector<std::filesystem::path>& paths) {
    if (state_ == State::converting) {
        return;
    }
    auto add = [this](const std::filesystem::path& f) {
        if (std::find(files_.begin(), files_.end(), f) == files_.end()) {
            files_.push_back(f);
        }
    };
    for (const auto& p : paths) {
        std::error_code ec;
        if (std::filesystem::is_directory(p, ec)) {
            std::vector<std::filesystem::path> found;
            for (std::filesystem::recursive_directory_iterator it(p, ec), end; !ec && it != end; it.increment(ec)) {
                if (it->is_regular_file(ec) && is_audio_file_name(it->path())) {
                    found.push_back(it->path());
                }
            }
            std::sort(found.begin(), found.end());
            for (const auto& f : found) {
                add(f);
            }
        } else {
            add(p);
        }
    }
    report_.reset();
    status_.assign(files_.size(), "");
    show_notice(ui::NoticeKind::info, "", "");
    update_rows();
    set_state(state_);
}

/// Empties the list.
void ConvertAudioPage::clear_files() {
    if (state_ == State::converting) {
        return;
    }
    files_.clear();
    status_.clear();
    report_.reset();
    progress_->set_progress(0.0f);
    progress_text_->set_text("");
    show_notice(ui::NoticeKind::info, "", "");
    update_rows();
    set_state(state_);
}

/// Keeps the format in the settings, and enables the controls of the format.
void ConvertAudioPage::choose_output(AudioOutput output) {
    const auto it = std::find(formats_.begin(), formats_.end(), output);
    if (it == formats_.end()) {
        return;
    }
    const auto index = static_cast<usize>(it - formats_.begin());
    if (format_->selected() != index) {
        format_->set_selected(index);
    }
    const auto all = std::find(kAudioOutputs.begin(), kAudioOutputs.end(), output);
    settings_.convert_audio_format = static_cast<int>(all - kAudioOutputs.begin());
    set_state(state_);
}

/// Keeps the rate in the settings.
void ConvertAudioPage::choose_rate(u32 rate) {
    settings_.convert_audio_rate = rate_index(rate) == 0 ? 0U : rate;
    rate_->set_selected(rate_index(settings_.convert_audio_rate));
    relayout();
}

/// Keeps the bits in the settings.
void ConvertAudioPage::choose_bits(int bits) {
    settings_.convert_audio_bits = bits_index(bits) == 0 ? 0 : bits;
    bits_->set_selected(bits_index(settings_.convert_audio_bits));
    relayout();
}

/// Keeps the DSD rate in the settings.
void ConvertAudioPage::choose_dsd_rate(u32 rate) {
    settings_.convert_audio_dsd_rate = kConvertDsdRates[dsd_index(rate)];
    dsd_rate_->set_selected(dsd_index(rate));
    relayout();
}

/// Puts the folder in the field and in the settings.
void ConvertAudioPage::set_output_folder(const std::filesystem::path& folder) {
    output_dir_->set_text(path_to_utf8(folder));
    settings_.convert_audio_dir = folder;
    relayout();
}

/// Sets the box.
void ConvertAudioPage::set_overwrite(bool overwrite) {
    overwrite_box_->set_checked(overwrite);
    relayout();
}

/// Makes the settings from the list and the controls.
AudioConvertSettings ConvertAudioPage::current_settings() const {
    AudioConvertSettings s;
    s.inputs = files_;
    s.output_dir = settings_.convert_audio_dir;
    s.format = formats_.empty() ? AudioOutput::flac : formats_[std::min(format_->selected(), formats_.size() - 1)];
    s.sample_rate = settings_.convert_audio_rate;
    s.bits = settings_.convert_audio_bits;
    s.dither = static_cast<AudioDither>(std::clamp(settings_.convert_audio_dither, 0, 2));
    s.dsd_rate = settings_.convert_audio_dsd_rate;
    s.keep_tags = tags_box_->checked();
    s.overwrite = overwrite_box_->checked();
    return s;
}

/// Tells if a conversion can start: the page is idle and the list has files.
bool ConvertAudioPage::can_convert() const noexcept {
    return state_ == State::idle && !files_.empty() && !formats_.empty();
}

/// Converts on the worker thread, with the status of each file in the table and the progress in the bar.
void ConvertAudioPage::start_convert() {
    if (!can_convert()) {
        return;
    }
    const auto settings = current_settings();
    if (settings.bits == 32 && settings.format != AudioOutput::wav && is_lossless_pcm(settings.format)) {
        show_notice(ui::NoticeKind::warning, "Only WAV takes 32-bit float samples", "Select 16 or 24 bits.");
        return;
    }
    status_.assign(files_.size(), "Waiting");
    update_rows();
    report_.reset();
    set_state(State::converting);
    show_notice(ui::NoticeKind::info, "", "");
    progress_->set_progress(0.0f);
    progress_text_->set_text("Converting");
    const usize count = files_.size();
    auto progress = [this, count](usize file, f64 fraction) {
        post_([this, count, file, fraction] {
            if (state_ != State::converting) {
                return;
            }
            if (file < status_.size()) {
                status_[file] = "Converting";
                update_rows();
            }
            progress_->set_progress(static_cast<f32>(fraction));
            progress_text_->set_text("File " + std::to_string(std::min(file + 1, count)) + " of " +
                                     std::to_string(count));
            shell_.set_job("Convert audio",
                           "File " + std::to_string(std::min(file + 1, count)) + " of " + std::to_string(count),
                           static_cast<f32>(fraction));
            root_.context().invalidate();
        });
    };
    shell_.set_job("Convert audio", "Starting", 0.0f);
    run_worker([this, settings, progress] {
        auto report = convert_audio(settings, progress, &cancel_);
        post_([this, report = std::move(report)]() mutable { apply_report(std::move(report)); });
    });
}

/// Asks the worker to stop after the next block.
void ConvertAudioPage::cancel() {
    if (state_ == State::converting) {
        cancel_ = true;
        progress_text_->set_text("Cancelling...");
    }
}

/// Shows the status of each file and a notice with the count or the error.
void ConvertAudioPage::apply_report(Result<AudioConvertReport> report) {
    shell_.set_job("", "", 0.0f);
    set_state(State::idle);
    if (!report.ok()) {
        for (auto& s : status_) {
            if (s == "Waiting" || s == "Converting") {
                s = "Not converted";
            }
        }
        update_rows();
        progress_text_->set_text("");
        const bool cancelled = cancel_ && report.error().code == ErrorCode::conflict;
        show_notice(cancelled ? ui::NoticeKind::warning : ui::NoticeKind::error,
                    cancelled ? "The conversion was cancelled" : "The conversion failed", report.error().message);
        return;
    }
    report_ = std::move(report).value();
    for (usize i = 0; i < report_->files.size() && i < status_.size(); ++i) {
        const auto& f = report_->files[i];
        status_[i] = f.ok ? "Done: " + path_to_utf8(f.output.filename()) : "Failed: " + f.error;
    }
    update_rows();
    progress_->set_progress(1.0f);
    progress_text_->set_text("Done");
    const usize failed = report_->failed();
    const usize ok = report_->files.size() - failed;
    const auto format = current_settings().format;
    if (failed == 0) {
        show_notice(ui::NoticeKind::success,
                    std::to_string(ok) + (ok == 1 ? " file" : " files") + " converted to " + audio_output_name(format),
                    settings_.convert_audio_dir.empty() ? std::string("Next to each input file")
                                                        : path_to_utf8(settings_.convert_audio_dir));
    } else {
        show_notice(ui::NoticeKind::warning,
                    std::to_string(failed) + (failed == 1 ? " file" : " files") + " did not convert",
                    "The Status column tells why. " + std::to_string(ok) + " converted.");
    }
}

/// Makes one row for each file, with its status.
void ConvertAudioPage::update_rows() {
    const usize old_count = model_->row_count();
    std::vector<std::vector<std::string>> rows;
    for (usize i = 0; i < files_.size(); ++i) {
        std::vector<std::string> row(kColumnCount);
        row[kNumber] = std::to_string(i + 1);
        row[kFile] = path_to_utf8(files_[i].filename());
        row[kFolder] = path_to_utf8(files_[i].parent_path());
        row[kStatus] = i < status_.size() ? status_[i] : "";
        rows.push_back(std::move(row));
    }
    model_->set_rows(std::move(rows));
    if (model_->row_count() != old_count) {
        table_->rows_changed(root_.context());
    }
    root_.context().invalidate();
}

/// Keeps the state and enables the controls that fit it and the format.
void ConvertAudioPage::set_state(State state) {
    state_ = state;
    const bool idle = state == State::idle;
    const auto format = current_settings().format;
    const bool pcm = !is_dsd_output(format);
    add_button_->set_enabled(idle);
    clear_button_->set_enabled(idle && !files_.empty());
    format_->set_enabled(idle);
    rate_->set_enabled(idle && pcm);
    bits_->set_enabled(idle && is_lossless_pcm(format));
    dither_->set_enabled(idle && is_lossless_pcm(format));
    dsd_rate_->set_enabled(idle && !pcm);
    tags_box_->set_enabled(idle);
    overwrite_box_->set_enabled(idle);
    output_dir_->set_enabled(idle);
    output_button_->set_enabled(idle);
    cancel_button_->set_enabled(state == State::converting);
    convert_button_->set_enabled(can_convert());
    relayout();
}

/// Shows the notice of the kind with the text, and hides the others.
void ConvertAudioPage::show_notice(ui::NoticeKind kind, const std::string& title, const std::string& detail) {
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
std::string ConvertAudioPage::notice_text() const {
    for (const auto* n : notices_) {
        if (n->visible()) {
            return n->accessible_name();
        }
    }
    return {};
}

/// Shows the file dialog for audio files, then adds the chosen files.
void ConvertAudioPage::choose_files() {
    ui::FileDialogOptions options;
    options.mode = ui::FileDialogMode::open;
    options.title = "Add audio files";
    options.multiple = true;
    std::vector<std::string> patterns;
    for (const auto e : kAudioExtensions) {
        patterns.push_back("*" + std::string(e));
    }
    options.filters = {{"Audio files", patterns}, {"All files", {"*"}}};
    if (!files_.empty()) {
        options.folder = files_.back().parent_path();
    }
    ui::show_file_dialog(root_.context(), std::move(options), [this](ui::FileDialogResult result) {
        if (result.status == ui::FileDialogStatus::failed) {
            show_notice(ui::NoticeKind::error, "The file dialog failed", result.message);
        }
        if (result.status != ui::FileDialogStatus::chosen || result.paths.empty()) {
            return;
        }
        add_files(result.paths);
    });
}

/// Shows the folder dialog at the present output folder, then puts the chosen folder in the field.
void ConvertAudioPage::choose_output_folder() {
    ui::FileDialogOptions options;
    options.mode = ui::FileDialogMode::folder;
    options.title = "Choose the output folder";
    options.accept_label = "Use this folder";
    options.folder = settings_.convert_audio_dir.empty() && !files_.empty() ? files_.front().parent_path()
                                                                            : settings_.convert_audio_dir;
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
void ConvertAudioPage::relayout() {
    root_.context().invalidate_layout();
    root_.context().invalidate();
}

}  // namespace dc::dub::app
