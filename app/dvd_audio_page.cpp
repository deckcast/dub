// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "dvd_audio_page.hpp"

#include <deckcast/dvd/dvd_audio_channels.hpp>

#include <deckcast/base/path.hpp>

#include <algorithm>
#include <array>
#include <utility>

namespace dc::dub::app {

namespace {

/// The columns of the track table.
enum Col : usize { kNumber, kGroup, kFile, kFolder, kStatus, kColumnCount };

/// Gives the table columns.
std::vector<ui::Column> track_columns() {
    return {table_column("#", 44, 0, true), table_column("Group", 60, 0, true), table_column("File", 200, 1, false),
            table_column("Folder", 160, 1, false), table_column("Status", 140, 0, false)};
}

/// The most groups of a disc.
constexpr usize kMaxGroups = 9;

/// Gives the index of a rate in kDvdAudioRates, or the index of 48 kHz.
usize rate_index(u32 rate) {
    const auto it = std::find(kDvdAudioRates.begin(), kDvdAudioRates.end(), rate);
    return it == kDvdAudioRates.end() ? 1 : static_cast<usize>(it - kDvdAudioRates.begin());
}

/// The choices of the channel group 2 list: the rate (0: as group 1, 1: half) and the bits (0: as group 1).
constexpr std::array<std::pair<u32, u32>, 4> kGroup2{{{0, 0}, {0, 16}, {1, 0}, {1, 16}}};

/// Gives the name of a channel assignment: a short name for the usual ones, then the speakers of each group.
std::string layout_name(u8 code) {
    const auto a = dvd::channel_assignment(code);
    std::string speakers;
    for (const auto* group : {&a->group1, &a->group2}) {
        if (group == &a->group2) {
            if (group->empty()) {
                break;
            }
            speakers += " |";
        }
        for (const auto s : *group) {
            speakers += std::string(speakers.empty() ? "" : " ") + dvd::speaker_name(s);
        }
    }
    constexpr std::array<std::pair<u32, const char*>, 8> kNames{
        {{0, "Mono"}, {1, "Stereo"}, {3, "Quad"}, {4, "2.1"}, {6, "4.1"}, {7, "3.0"}, {14, "5.0"}, {17, "5.1"}}};
    for (const auto& [c, name] : kNames) {
        if (c == code) {
            return std::string(name) + " (" + speakers + ")";
        }
    }
    return speakers;
}

}  // namespace

/// Gives the rate in kHz, the bits and mono or stereo.
std::string describe_dvd_audio_format(const dvd::DvdAudioFormat& format) {
    const u32 tenths = format.sample_rate / 100;
    std::string rate = std::to_string(tenths / 10);
    if (tenths % 10 != 0) {
        rate += "." + std::to_string(tenths % 10);
    }
    std::string text = rate + " kHz, " + std::to_string(format.bits) + " bits, ";
    if (!format.assignment) {
        return text + (format.channels == 1 ? "mono" : "stereo");
    }
    text += layout_name(*format.assignment);
    if (format.sample_rate2 != 0 || format.bits2 != 0) {
        const u32 r2 = format.sample_rate2 != 0 ? format.sample_rate2 : format.sample_rate;
        text += ", group 2 at " + std::to_string(r2 / 1000) +
                (r2 % 1000 != 0 ? "." + std::to_string(r2 % 1000 / 100) : "") + " kHz " +
                std::to_string(format.bits2 != 0 ? format.bits2 : format.bits) + " bits";
    }
    return text;
}

/// Keeps the references, makes the widgets and shows one empty group.
DvdAudioPage::DvdAudioPage(ui::Root& root, Shell& shell, Poster post, AppSettings& settings)
    : PageBase(root, shell, std::move(post)), settings_(settings), model_(std::make_shared<ui::StringTableModel>()) {
    groups_.emplace_back();
    build();
    update_rows();
    show_group_format();
    set_state(State::idle);
}

/// Stops a make and waits for the worker.
DvdAudioPage::~DvdAudioPage() {
    stop_worker();
}

/// Lays out the page from the top: header, notices, summary, table, group format, output, progress.
void DvdAudioPage::build() {
    auto& page = shell_.page(Page::create_dvd_audio);
    page.set_gap(12.0f);

    auto& header = page.emplace<ui::Stack>(ui::Axis::horizontal, 10.0f);
    header.set_align(ui::Align::center);
    auto& title = header.emplace<ui::Label>("Make a DVD-Audio disc", ui::TextRole::heading);
    title.set_flex(1);
    add_button_ = &header.emplace<ui::Button>("Add audio files...");
    add_button_->on_click([this] { choose_files(); });
    group_button_ = &header.emplace<ui::Button>("New group");
    group_button_->on_click([this] { new_group(); });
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

    table_ = &page.emplace<ui::Table>(track_columns(), model_, ui::SelectionMode::single);
    table_->set_flex(1);
    table_->set_grid_lines(ui::GridLines::both);
    table_->on_selection_change([this] {
        const auto rows = table_->selected_rows();
        if (!rows.empty() && rows.front() < rows_.size()) {
            current_ = rows_[rows.front()].group;
            show_group_format();
        }
    });

    auto& format_row = page.emplace<ui::Stack>(ui::Axis::horizontal, 10.0f);
    format_row.set_align(ui::Align::center);
    group_label_ = &format_row.emplace<ui::Label>("", ui::TextRole::body);
    group_label_->set_fixed_size({90, 0});
    std::vector<std::string> rates;
    for (const u32 r : kDvdAudioRates) {
        const std::string text = describe_dvd_audio_format({r, 16, 2});
        rates.push_back(text.substr(0, text.find(',')));
    }
    rate_ = &format_row.emplace<ui::Dropdown>(rates, usize{1});
    rate_->set_fixed_size({120, 0});
    rate_->on_change([this](usize) { format_from_lists(); });
    bits_ = &format_row.emplace<ui::Dropdown>(std::vector<std::string>{"16 bits", "24 bits"}, usize{1});
    bits_->set_fixed_size({100, 0});
    bits_->on_change([this](usize) { format_from_lists(); });
    std::vector<std::string> layouts;
    for (const auto& a : dvd::channel_assignments()) {
        layouts.push_back(layout_name(a.code));
    }
    channels_ = &format_row.emplace<ui::Dropdown>(layouts, usize{1});
    channels_->set_fixed_size({190, 0});
    channels_->on_change([this](usize) { format_from_lists(); });
    group2_ = &format_row.emplace<ui::Dropdown>(
        std::vector<std::string>{"Group 2: same", "Group 2: 16 bits", "Group 2: half rate", "Group 2: half, 16 bits"},
        usize{0});
    group2_->set_fixed_size({170, 0});
    group2_->on_change([this](usize) { format_from_lists(); });
    order_ = &format_row.emplace<ui::Dropdown>(std::vector<std::string>{"Order: dvda-author", "Order: channel groups"},
                                               usize{0});
    order_->set_fixed_size({170, 0});
    order_->on_change([this](usize) { format_from_lists(); });
    overwrite_box_ = &format_row.emplace<ui::CheckBox>("Replace files", false);

    auto& output_row = page.emplace<ui::Stack>(ui::Axis::horizontal, 10.0f);
    output_row.set_align(ui::Align::center);
    output_folder_ =
        &output_row.emplace<ui::TextField>(path_to_utf8(settings_.output_dir / "DVD_AUDIO"), "Folder for AUDIO_TS");
    output_folder_->set_flex(1);
    output_button_ = &output_row.emplace<ui::Button>("Browse...");
    output_button_->on_click([this] { choose_output_folder(); });

    auto& image_row = page.emplace<ui::Stack>(ui::Axis::horizontal, 10.0f);
    image_row.set_align(ui::Align::center);
    image_box_ = &image_row.emplace<ui::CheckBox>("Disc image", true);
    image_box_->on_change([this](bool) { set_state(state_); });
    image_file_ =
        &image_row.emplace<ui::TextField>(path_to_utf8(settings_.output_dir / "DVD_AUDIO.iso"), "Disc image (.iso)");
    image_file_->set_flex(1);
    cancel_button_ = &image_row.emplace<ui::Button>("Cancel");
    cancel_button_->on_click([this] { cancel(); });
    make_button_ = &image_row.emplace<ui::Button>("Make DVD-Audio", ui::ButtonKind::primary);
    make_button_->on_click([this] { start_make(); });

    auto& progress_row = page.emplace<ui::Stack>(ui::Axis::horizontal, 12.0f);
    progress_row.set_align(ui::Align::center);
    progress_ = &progress_row.emplace<ui::ProgressBar>(0.0f);
    progress_->set_flex(1);
    progress_text_ = &progress_row.emplace<ui::Label>("", ui::TextRole::value);
    progress_text_->set_fixed_size({220, 0});
}

/// Reads the format of the first file on the worker thread when the current group is empty.
void DvdAudioPage::add_files(const std::vector<std::filesystem::path>& files) {
    if (state_ != State::idle || files.empty()) {
        return;
    }
    if (!groups_[current_].tracks.empty()) {
        apply_files(files, groups_[current_].format);
        return;
    }
    set_state(State::reading);
    run_worker([this, files] {
        auto format = suggest_dvd_audio_format(files.front());
        post_([this, files, format = std::move(format)]() mutable { apply_files(files, std::move(format)); });
    });
}

/// Appends the files to the current group, with the file name as the title.
void DvdAudioPage::apply_files(std::vector<std::filesystem::path> files, Result<dvd::DvdAudioFormat> format) {
    set_state(State::idle);
    if (!format.ok()) {
        show_notice(ui::NoticeKind::error, "The file could not be read",
                    path_to_utf8(files.front().filename()) + ": " + format.error().message);
        return;
    }
    auto& group = groups_[current_];
    if (group.tracks.empty()) {
        group.format = format.value();
    }
    for (auto& f : files) {
        group.tracks.push_back({f, path_to_utf8(f.stem())});
    }
    report_.reset();
    status_.clear();
    show_notice(ui::NoticeKind::info, "", "");
    update_rows();
    show_group_format();
    set_state(State::idle);
}

/// Appends an empty group when the last group has tracks.
void DvdAudioPage::new_group() {
    if (state_ != State::idle || groups_.size() >= kMaxGroups || groups_.back().tracks.empty()) {
        return;
    }
    groups_.emplace_back();
    current_ = groups_.size() - 1;
    update_rows();
    show_group_format();
    set_state(State::idle);
}

/// Removes the selected track, and its group when the group is then empty.
void DvdAudioPage::remove_selected() {
    if (state_ != State::idle) {
        return;
    }
    const auto rows = table_->selected_rows();
    if (rows.empty() || rows.front() >= rows_.size()) {
        return;
    }
    const RowRef ref = rows_[rows.front()];
    auto& tracks = groups_[ref.group].tracks;
    tracks.erase(tracks.begin() + static_cast<std::ptrdiff_t>(ref.track));
    if (tracks.empty() && groups_.size() > 1) {
        groups_.erase(groups_.begin() + static_cast<std::ptrdiff_t>(ref.group));
    }
    current_ = std::min(current_, groups_.size() - 1);
    status_.clear();
    update_rows();
    show_group_format();
    set_state(State::idle);
}

/// Goes back to one empty group.
void DvdAudioPage::clear() {
    if (state_ != State::idle) {
        return;
    }
    groups_.assign(1, DvdAudioGroupInput{});
    current_ = 0;
    status_.clear();
    report_.reset();
    show_notice(ui::NoticeKind::info, "", "");
    update_rows();
    show_group_format();
    set_state(State::idle);
}

/// Keeps the format and shows it.
void DvdAudioPage::set_group_format(const dvd::DvdAudioFormat& format) {
    groups_[current_].format = format;
    update_rows();
    show_group_format();
    set_state(state_);
}

/// Puts the folder in the field.
void DvdAudioPage::set_output_folder(const std::filesystem::path& folder) {
    output_folder_->set_text(path_to_utf8(folder));
    relayout();
}

/// Sets the box and the field of the image.
void DvdAudioPage::set_image_file(const std::optional<std::filesystem::path>& file) {
    image_box_->set_checked(file.has_value());
    if (file) {
        image_file_->set_text(path_to_utf8(*file));
    }
    set_state(state_);
}

/// Tells if a make can start: each group has tracks and a valid format.
bool DvdAudioPage::can_make() const noexcept {
    return state_ == State::idle && std::all_of(groups_.begin(), groups_.end(), [](const DvdAudioGroupInput& g) {
               return !g.tracks.empty() && dvd::is_valid_dvd_audio_format(g.format);
           });
}

/// Makes the settings from the fields and makes the disc on the worker thread.
void DvdAudioPage::start_make() {
    if (!can_make()) {
        return;
    }
    DvdAudioSettings settings;
    settings.output_dir = path_from_utf8(output_folder_->text());
    settings.overwrite = overwrite_box_->checked();
    if (image_box_->checked()) {
        settings.iso = path_from_utf8(image_file_->text());
        settings.label = path_to_utf8(settings.iso->stem());
    }
    if (settings.output_dir.empty() || (settings.iso && settings.iso->filename().empty())) {
        show_notice(ui::NoticeKind::warning, "Choose the folder and the image file",
                    "Dub writes AUDIO_TS into the folder, and the disc image into the file.");
        return;
    }
    usize count = 0;
    for (const auto& g : groups_) {
        count += g.tracks.size();
    }
    status_.assign(count, "Waiting");
    update_rows();
    report_.reset();
    set_state(State::making);
    show_notice(ui::NoticeKind::info, "", "");
    auto progress = job_progress(
        *progress_, "DVD-Audio", "Decoding", [this] { return state_ == State::making; },
        [this](f64 fraction) {
            progress_text_->set_text(fraction < 0.25   ? "Counting the samples"
                                     : fraction < 0.85 ? "Writing AUDIO_TS"
                                                       : "Writing the disc image");
        });
    progress_text_->set_text("Counting the samples");
    run_worker([this, groups = groups_, settings = std::move(settings), progress] {
        auto report = make_dvd_audio(groups, settings, progress, &cancel_);
        post_([this, report = std::move(report)]() mutable { apply_report(std::move(report)); });
    });
}

/// Asks the worker to stop at the next read.
void DvdAudioPage::cancel() {
    if (state_ == State::making) {
        cancel_ = true;
        progress_text_->set_text("Cancelling...");
    }
}

/// Shows the status of each track and a notice with the folder and the image, or the error.
void DvdAudioPage::apply_report(Result<DvdAudioReport> report) {
    shell_.set_job("", "", 0.0f);
    if (!report.ok()) {
        status_.clear();
        update_rows();
        set_state(State::idle);
        progress_->set_progress(0.0f);
        progress_text_->set_text("");
        const bool cancelled = cancel_ && report.error().code == ErrorCode::conflict;
        show_notice(cancelled ? ui::NoticeKind::warning : ui::NoticeKind::error,
                    cancelled ? "The DVD-Audio disc was cancelled" : "The DVD-Audio disc could not be made",
                    report.error().message);
        return;
    }
    report_ = std::move(report).value();
    status_.assign(rows_.size(), "On the disc");
    update_rows();
    progress_->set_progress(1.0f);
    progress_text_->set_text("Done");
    set_state(State::idle);
    const u64 mb = report_->folder.sectors * 2048 / 1'000'000;
    std::string detail = path_to_utf8(report_->audio_ts);
    if (report_->iso) {
        detail = path_to_utf8(*report_->iso) +
                 ". Burn the image, not the folder: AUDIO_PP.IFO holds the sectors of "
                 "the image.";
    }
    if (report_->clipped > 0) {
        detail += " " + std::to_string(report_->clipped) + " samples were clipped.";
    }
    show_notice(ui::NoticeKind::success,
                "DVD-Audio disc made: " + std::to_string(groups_.size()) +
                    (groups_.size() == 1 ? " group, " : " groups, ") + std::to_string(mb) + " MB",
                detail);
}

/// Makes one row for each track of each group, and the summary line.
void DvdAudioPage::update_rows() {
    const usize old_count = model_->row_count();
    std::vector<std::vector<std::string>> rows;
    rows_.clear();
    usize tracks = 0;
    for (usize g = 0; g < groups_.size(); ++g) {
        for (usize t = 0; t < groups_[g].tracks.size(); ++t) {
            const auto& f = groups_[g].tracks[t].file;
            std::vector<std::string> row(kColumnCount);
            row[kNumber] = std::to_string(rows.size() + 1);
            row[kGroup] = std::to_string(g + 1);
            row[kFile] = path_to_utf8(f.filename());
            row[kFolder] = path_to_utf8(f.parent_path().filename());
            row[kStatus] = rows.size() < status_.size() ? status_[rows.size()] : "";
            rows.push_back(std::move(row));
            rows_.push_back({g, t});
            ++tracks;
        }
    }
    model_->set_rows(std::move(rows));
    if (model_->row_count() != old_count) {
        table_->rows_changed(root_.context());
    }
    if (tracks == 0) {
        summary_label_->set_text("Add audio files. Each group is one title whose tracks play without gaps.");
    } else {
        summary_label_->set_text(std::to_string(tracks) + (tracks == 1 ? " track in " : " tracks in ") +
                                 std::to_string(groups_.size()) + (groups_.size() == 1 ? " group" : " groups") +
                                 (tracks > 99 ? ", more than the 99 that a disc holds" : ""));
    }
    root_.context().invalidate();
}

/// Puts the format of the current group into the lists.
void DvdAudioPage::show_group_format() {
    const auto& f = groups_[current_].format;
    group_label_->set_text("Group " + std::to_string(current_ + 1));
    rate_->set_selected(rate_index(f.sample_rate));
    bits_->set_selected(f.bits == 16 ? 0 : 1);
    channels_->set_selected(f.assignment.value_or(f.channels == 1 ? 0 : 1));
    usize g2 = 0;
    for (usize i = 0; i < kGroup2.size(); ++i) {
        if ((kGroup2[i].first != 0) == (f.sample_rate2 != 0) && kGroup2[i].second == f.bits2) {
            g2 = i;
        }
    }
    group2_->set_selected(g2);
    order_->set_selected(f.sample_order == dvd::DvdAudioSampleOrder::channel_groups ? 1 : 0);
    order_->set_enabled(state_ == State::idle && f.assignment.has_value());
    group2_->set_enabled(state_ == State::idle && f.assignment.has_value() &&
                         !dvd::channel_assignment(*f.assignment)->group2.empty());
    root_.context().invalidate();
}

/// Reads the lists into the format of the current group.
void DvdAudioPage::format_from_lists() {
    dvd::DvdAudioFormat f;
    f.sample_rate = kDvdAudioRates[std::min(rate_->selected(), kDvdAudioRates.size() - 1)];
    f.bits = bits_->selected() == 0 ? 16 : 24;
    const auto code = static_cast<u8>(std::min(channels_->selected(), dvd::channel_assignments().size() - 1));
    if (code <= 1) {
        f.channels = code + 1U;
    } else {
        const auto a = dvd::channel_assignment(code);
        f.channels = static_cast<u32>(a->group1.size() + a->group2.size());
        f.assignment = code;
        const auto& [half, bits2] = kGroup2[std::min(group2_->selected(), kGroup2.size() - 1)];
        f.sample_rate2 = half != 0 ? f.sample_rate / 2 : 0;
        f.bits2 = bits2;
        f.sample_order =
            order_->selected() == 1 ? dvd::DvdAudioSampleOrder::channel_groups : dvd::DvdAudioSampleOrder::dvda_author;
    }
    set_group_format(f);
}

/// Keeps the state and enables the controls that fit it.
void DvdAudioPage::set_state(State state) {
    state_ = state;
    const bool idle = state == State::idle;
    const bool any = !rows_.empty();
    add_button_->set_enabled(idle && (any ? rows_.size() < 99 : true));
    group_button_->set_enabled(idle && groups_.size() < kMaxGroups && !groups_.back().tracks.empty());
    remove_button_->set_enabled(idle && any);
    clear_button_->set_enabled(idle && any);
    rate_->set_enabled(idle);
    bits_->set_enabled(idle);
    channels_->set_enabled(idle);
    const auto& f = groups_[current_].format;
    group2_->set_enabled(idle && f.assignment.has_value() && !dvd::channel_assignment(*f.assignment)->group2.empty());
    order_->set_enabled(idle && f.assignment.has_value());
    overwrite_box_->set_enabled(idle);
    output_folder_->set_enabled(idle);
    output_button_->set_enabled(idle);
    image_box_->set_enabled(idle);
    image_file_->set_enabled(idle && image_box_->checked());
    cancel_button_->set_enabled(state == State::making);
    make_button_->set_enabled(can_make());
    relayout();
}

/// Shows the file dialog for audio files (more than one), then adds them.
void DvdAudioPage::choose_files() {
    ui::FileDialogOptions options;
    options.mode = ui::FileDialogMode::open;
    options.multiple = true;
    options.title = "Add audio files";
    options.filters = {{"Audio files", {"*.flac", "*.wav", "*.aif", "*.aiff", "*.m4a", "*.dsf", "*.dff", "*.mp3"}},
                       {"All files", {"*"}}};
    ui::show_file_dialog(root_.context(), std::move(options), [this](ui::FileDialogResult result) {
        if (result.status == ui::FileDialogStatus::failed) {
            show_notice(ui::NoticeKind::error, "The file dialog failed", result.message);
        }
        if (result.status == ui::FileDialogStatus::chosen) {
            add_files(result.paths);
        }
    });
}

/// Shows the folder dialog, then puts the folder in the field.
void DvdAudioPage::choose_output_folder() {
    ui::FileDialogOptions options;
    options.mode = ui::FileDialogMode::folder;
    options.title = "Choose the folder for AUDIO_TS";
    options.accept_label = "Use this folder";
    ui::show_file_dialog(root_.context(), std::move(options), [this](ui::FileDialogResult result) {
        if (result.status == ui::FileDialogStatus::failed) {
            show_notice(ui::NoticeKind::error, "The folder dialog failed", result.message);
        }
        if (result.status == ui::FileDialogStatus::chosen && !result.paths.empty()) {
            set_output_folder(result.paths.front());
        }
    });
}

}  // namespace dc::dub::app
