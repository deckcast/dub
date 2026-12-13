// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "checksum_page.hpp"

#include <deckcast/base/path.hpp>

#include <algorithm>
#include <cstdio>
#include <utility>

namespace dc::dub::app {

namespace {

/// The columns of the file table.
enum Col : usize { kNumber, kName, kSize, kStatus, kDigest, kColumnCount };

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
    return {col("#", 44, 0, true), col("File", 260, 2, false), col("Size", 96, 0, true), col("Status", 110, 0, false),
            col("Digest", 300, 2, false)};
}

/// Gives a size in bytes as a short text, for example "1.5 MB".
std::string size_text(u64 bytes) {
    constexpr std::array<const char*, 5> kUnits{"bytes", "KB", "MB", "GB", "TB"};
    if (bytes < 1024) {
        return std::to_string(bytes) + " bytes";
    }
    auto value = static_cast<f64>(bytes);
    usize unit = 0;
    while (value >= 1024.0 && unit + 1 < kUnits.size()) {
        value /= 1024.0;
        ++unit;
    }
    std::array<char, 32> text{};
    std::snprintf(text.data(), text.size(), "%.1f %s", value, kUnits[unit]);
    return text.data();
}

/// Gives the first selected kind, in the order of the boxes, or SHA-256.
ChecksumKind first_kind(const ChecksumKinds& kinds) noexcept {
    for (const auto k : kChecksumKinds) {
        if (kinds.has(k)) {
            return k;
        }
    }
    return ChecksumKind::sha256;
}

/// Gives "1 file" or "N files".
std::string files_text(usize n) {
    return std::to_string(n) + (n == 1 ? " file" : " files");
}

}  // namespace

/// Keeps the references, makes the widgets and shows the empty list.
ChecksumPage::ChecksumPage(ui::Root& root, Shell& shell, Poster post, AppSettings& settings)
    : root_(root),
      shell_(shell),
      post_(std::move(post)),
      settings_(settings),
      model_(std::make_shared<ui::StringTableModel>()) {
    build();
    update_rows();
    set_state(State::idle);
}

/// Stops the job and waits for the worker.
ChecksumPage::~ChecksumPage() {
    cancel_ = true;
    wait_for_worker();
}

/// Lays out the page from the top: header, notices, table, checksum boxes, output row, progress.
void ChecksumPage::build() {
    auto& page = shell_.page(Page::explore_checksums);
    page.set_gap(12.0f);

    auto& header = page.emplace<ui::Stack>(ui::Axis::horizontal, 10.0f);
    header.set_align(ui::Align::center);
    header.emplace<ui::Label>("Checksums", ui::TextRole::heading);
    header.emplace<ui::Spacer>();
    add_files_button_ = &header.emplace<ui::Button>("Add files...");
    add_files_button_->set_tooltip("Add files, or checksum files to check");
    add_files_button_->on_click([this] { choose_files(); });
    add_folder_button_ = &header.emplace<ui::Button>("Add folder...");
    add_folder_button_->on_click([this] { choose_folder(); });
    clear_button_ = &header.emplace<ui::Button>("Clear list");
    clear_button_->on_click([this] { clear(); });

    for (const auto kind :
         {ui::NoticeKind::info, ui::NoticeKind::success, ui::NoticeKind::warning, ui::NoticeKind::error}) {
        auto& n = page.emplace<ui::Notice>(kind, "");
        n.set_visible(false);
        notices_.push_back(&n);
    }

    table_ = &page.emplace<ui::Table>(file_columns(), model_, ui::SelectionMode::single);
    table_->set_flex(1);
    table_->set_grid_lines(ui::GridLines::both);

    // Three rows of boxes, as on Convert › Disc image.
    const ChecksumKinds saved{settings_.checksum_kinds};
    constexpr usize kPerRow = 7;
    ui::Stack* row = nullptr;
    for (usize i = 0; i < kChecksumKinds.size(); ++i) {
        if (i % kPerRow == 0) {
            row = &page.emplace<ui::Stack>(ui::Axis::horizontal, 10.0f);
            row->set_align(ui::Align::center);
            auto& caption = row->emplace<ui::Label>(i == 0 ? "Checksum files" : "", ui::TextRole::caption);
            caption.set_fixed_size({96, 0});
        }
        const auto kind = kChecksumKinds[i];
        auto& box = row->emplace<ui::CheckBox>(checksum_name(kind), saved.has(kind));
        box.set_tooltip(std::string("Write a ") + checksum_extension(kind) + " file");
        box.on_change([this](bool) {
            settings_.checksum_kinds = kinds().mask;
            set_state(state_);
        });
        kind_boxes_[i] = &box;
    }

    auto& output_row = page.emplace<ui::Stack>(ui::Axis::horizontal, 10.0f);
    output_row.set_align(ui::Align::center);
    output_field_ = &output_row.emplace<ui::TextField>("", "Checksum files (empty: next to the files)");
    output_field_->set_flex(1);
    output_field_->set_tooltip("The path of the checksum files without the extension");
    output_field_->on_change([this](const std::string& t) {
        output_ = path_from_utf8(t);
        if (mode_ == Mode::create && !items_.empty() && state_ == State::idle) {
            start_plan();
        }
    });
    cancel_button_ = &output_row.emplace<ui::Button>("Cancel");
    cancel_button_->on_click([this] { cancel(); });
    start_button_ = &output_row.emplace<ui::Button>("Write checksum files", ui::ButtonKind::primary);
    start_button_->on_click([this] { start(); });

    auto& progress_row = page.emplace<ui::Stack>(ui::Axis::horizontal, 12.0f);
    progress_row.set_align(ui::Align::center);
    progress_ = &progress_row.emplace<ui::ProgressBar>(0.0f);
    progress_->set_flex(1);
    progress_text_ = &progress_row.emplace<ui::Label>("", ui::TextRole::value);
    progress_text_->set_fixed_size({220, 0});
}

/// Starts a job on a new worker thread, after the previous one ended.
void ChecksumPage::run_worker(std::function<void()> job) {
    wait_for_worker();
    cancel_ = false;
    worker_ = std::thread(std::move(job));
}

/// Joins the worker thread.
void ChecksumPage::wait_for_worker() {
    if (worker_.joinable()) {
        worker_.join();
    }
}

/// Adds the items that are not in the list, picks the mode, and lists the files or reads the checksum files.
void ChecksumPage::add_items(const std::vector<std::filesystem::path>& items) {
    if (state_ == State::working || items.empty()) {
        return;
    }
    const bool lists = std::all_of(items.begin(), items.end(), [](const auto& p) {
        std::error_code ec;
        return is_checksum_file_name(p) && std::filesystem::is_regular_file(p, ec);
    });
    const Mode mode = lists && (items_.empty() || mode_ == Mode::check) ? Mode::check : Mode::create;
    if (mode != mode_) {
        items_.clear();
    }
    mode_ = mode;
    for (const auto& p : items) {
        if (std::find(items_.begin(), items_.end(), p) == items_.end()) {
            items_.push_back(p);
        }
    }
    run_.reset();
    checks_.clear();
    plan_.reset();
    progress_->set_progress(0.0f);
    progress_text_->set_text("");
    show_notice(ui::NoticeKind::info, "", "");
    if (mode_ == Mode::check) {
        read_lists();
        set_state(State::idle);
    } else {
        start_plan();
    }
}

/// Empties the list.
void ChecksumPage::clear() {
    if (state_ == State::working) {
        return;
    }
    ++plan_request_;
    items_.clear();
    plan_.reset();
    run_.reset();
    checks_.clear();
    rows_.clear();
    mode_ = Mode::create;
    progress_->set_progress(0.0f);
    progress_text_->set_text("");
    show_notice(ui::NoticeKind::info, "", "");
    update_rows();
    set_state(State::idle);
}

/// Lists the files of the items on the worker thread. A newer request drops the result of an older one.
void ChecksumPage::start_plan() {
    const int request = ++plan_request_;
    rows_.clear();
    update_rows();
    set_state(State::listing);
    progress_text_->set_text("Listing the files");
    run_worker([this, request, items = items_, output = output_] {
        auto plan = plan_checksums(items, output);
        post_([this, request, plan = std::move(plan)]() mutable {
            if (request == plan_request_) {
                apply_plan(std::move(plan));
            }
        });
    });
}

/// Keeps the plan and shows a row for each file, or shows the error.
void ChecksumPage::apply_plan(Result<ChecksumPlan> plan) {
    progress_text_->set_text("");
    if (!plan.ok()) {
        plan_.reset();
        rows_.clear();
        update_rows();
        set_state(State::idle);
        show_notice(ui::NoticeKind::error, "Cannot list the files", plan.error().message);
        return;
    }
    plan_ = std::move(plan).value();
    rows_.clear();
    for (const auto& f : plan_->files) {
        rows_.push_back({f.name, size_text(f.size), "", ""});
    }
    if (output_.empty()) {
        output_field_->set_placeholder(path_to_utf8(plan_->main) + " (and the extensions)");
    }
    update_rows();
    set_state(State::idle);
    show_notice(ui::NoticeKind::info, files_text(plan_->files.size()) + ", " + size_text(plan_->total_bytes()),
                "The checksum files go to " + path_to_utf8(plan_->main.parent_path()) + ".");
}

/// Reads each checksum file and shows one row for each line. A file that cannot be read shows one row with its error.
void ChecksumPage::read_lists() {
    rows_.clear();
    for (const auto& list : items_) {
        auto entries = read_checksum_file(list);
        const std::string prefix = items_.size() > 1 ? path_to_utf8(list.filename()) + ": " : "";
        if (!entries.ok()) {
            rows_.push_back({path_to_utf8(list.filename()), "", "UNREADABLE", entries.error().message});
            continue;
        }
        for (const auto& e : entries.value()) {
            rows_.push_back({prefix + e.name, "", "", std::string(checksum_name(e.kind)) + " " + e.expected});
        }
    }
    update_rows();
}

/// Selects the boxes of the kinds and keeps them in the settings.
void ChecksumPage::set_kinds(const ChecksumKinds& kinds) {
    for (usize i = 0; i < kind_boxes_.size(); ++i) {
        kind_boxes_[i]->set_checked(kinds.has(kChecksumKinds[i]));
    }
    settings_.checksum_kinds = kinds.mask;
    set_state(state_);
}

/// Reads the boxes.
ChecksumKinds ChecksumPage::kinds() const noexcept {
    ChecksumKinds kinds;
    for (usize i = 0; i < kind_boxes_.size(); ++i) {
        kinds.set(kChecksumKinds[i], kind_boxes_[i]->checked());
    }
    return kinds;
}

/// Puts the path in the field; the change lists the files again.
void ChecksumPage::set_output(const std::filesystem::path& output) {
    output_field_->set_text(path_to_utf8(output));
    output_ = output;
    if (mode_ == Mode::create && !items_.empty() && state_ == State::idle) {
        start_plan();
    }
    relayout();
}

/// Tells if the page is idle with work to do: a plan and a kind, or checksum files.
bool ChecksumPage::can_start() const noexcept {
    if (state_ != State::idle || items_.empty()) {
        return false;
    }
    return mode_ == Mode::check || (plan_.has_value() && kinds().any());
}

/// Writes the checksum files or checks the files on the worker thread, with the progress in the bar and the table.
void ChecksumPage::start() {
    if (!can_start()) {
        return;
    }
    run_.reset();
    checks_.clear();
    for (auto& r : rows_) {
        r.status = "Waiting";
    }
    update_rows();
    set_state(State::working);
    show_notice(ui::NoticeKind::info, "", "");
    progress_->set_progress(0.0f);
    const char* job = mode_ == Mode::create ? "Checksums" : "Check checksums";
    shell_.set_job(job, "Starting", 0.0f);
    auto progress = [this, job](usize list, const ChecksumProgress& p) {
        post_([this, job, list, p] {
            if (state_ != State::working) {
                return;
            }
            const f32 fraction =
                p.total == 0 ? 1.0f : static_cast<f32>(static_cast<f64>(p.done) / static_cast<f64>(p.total));
            if (mode_ == Mode::create && p.file < rows_.size()) {
                for (usize i = 0; i < p.file; ++i) {
                    rows_[i].status = "Done";
                }
                rows_[p.file].status = "Reading";
                update_rows();
            }
            const std::string text =
                "File " + std::to_string(std::min(p.file + 1, p.files)) + " of " + std::to_string(p.files) +
                (items_.size() > 1 && mode_ == Mode::check
                     ? ", list " + std::to_string(list + 1) + " of " + std::to_string(items_.size())
                     : "");
            progress_->set_progress(fraction);
            progress_text_->set_text(text);
            shell_.set_job(job, text, fraction);
            root_.context().invalidate();
        });
    };
    if (mode_ == Mode::create) {
        run_worker([this, plan = *plan_, kinds = kinds(), progress] {
            auto run = make_checksums(plan, kinds, [&](const ChecksumProgress& p) { progress(0, p); }, &cancel_);
            post_([this, run = std::move(run)]() mutable { apply_run(std::move(run)); });
        });
        return;
    }
    run_worker([this, lists = items_, progress] {
        std::vector<Result<ChecksumCheck>> results;
        for (usize i = 0; i < lists.size() && !cancel_; ++i) {
            results.push_back(
                check_checksum_file(lists[i], [&](const ChecksumProgress& p) { progress(i, p); }, &cancel_));
        }
        post_([this, results = std::move(results)]() mutable { apply_checks(std::move(results)); });
    });
}

/// Asks the worker to stop after the next block.
void ChecksumPage::cancel() {
    if (state_ == State::working) {
        cancel_ = true;
        progress_text_->set_text("Cancelling...");
    }
}

/// Fills the digest column with the first selected kind, and shows the files that were written.
void ChecksumPage::apply_run(Result<ChecksumRun> run) {
    shell_.set_job("", "", 0.0f);
    set_state(State::idle);
    if (!run.ok()) {
        for (auto& r : rows_) {
            if (r.status == "Waiting" || r.status == "Reading") {
                r.status = "";
            }
        }
        update_rows();
        progress_text_->set_text("");
        const bool cancelled = cancel_ && run.error().code == ErrorCode::conflict;
        show_notice(cancelled ? ui::NoticeKind::warning : ui::NoticeKind::error,
                    cancelled ? "The checksums were cancelled" : "The checksum files were not written",
                    run.error().message);
        return;
    }
    run_ = std::move(run).value();
    const auto kind = first_kind(kinds());
    for (usize i = 0; i < run_->digests.size() && i < rows_.size(); ++i) {
        rows_[i].status = "Done";
        rows_[i].digest = std::string(checksum_name(kind)) + " " + run_->digests[i].of(kind);
    }
    update_rows();
    progress_->set_progress(1.0f);
    progress_text_->set_text("Done");
    std::string names;
    for (const auto& f : run_->written) {
        names += (names.empty() ? "" : ", ") + path_to_utf8(f.filename());
    }
    show_notice(ui::NoticeKind::success,
                std::to_string(run_->written.size()) +
                    (run_->written.size() == 1 ? " checksum file" : " checksum files") + " for " +
                    files_text(run_->digests.size()),
                names + " in " + path_to_utf8(plan_->main.parent_path()));
}

/// Shows the status of each line, and a notice with the counts.
void ChecksumPage::apply_checks(std::vector<Result<ChecksumCheck>> checks) {
    shell_.set_job("", "", 0.0f);
    set_state(State::idle);
    rows_.clear();
    usize good = 0;
    usize bad = 0;
    std::string error;
    bool cancelled = cancel_.load();
    for (usize i = 0; i < checks.size(); ++i) {
        const auto& list = items_[i];
        const std::string prefix = items_.size() > 1 ? path_to_utf8(list.filename()) + ": " : "";
        if (!checks[i].ok()) {
            cancelled = cancelled || checks[i].error().code == ErrorCode::conflict;
            error = checks[i].error().message;
            rows_.push_back({path_to_utf8(list.filename()), "", "UNREADABLE", error});
            ++bad;
            continue;
        }
        auto check = std::move(checks[i]).value();
        for (const auto& e : check.entries) {
            std::error_code ec;
            const auto size = std::filesystem::file_size(e.file, ec);
            std::string digest = std::string(checksum_name(e.entry.kind)) + " " + e.entry.expected;
            if (e.status == EntryStatus::mismatch) {
                digest += " (the file has " + e.actual + ")";
            }
            rows_.push_back({prefix + e.entry.name, ec ? "" : size_text(static_cast<u64>(size)),
                             entry_status_text(e.status), digest});
            (e.status == EntryStatus::ok ? good : bad) += 1;
        }
        checks_.push_back(std::move(check));
    }
    update_rows();
    progress_->set_progress(cancelled ? 0.0f : 1.0f);
    progress_text_->set_text(cancelled ? "" : "Done");
    if (cancelled) {
        show_notice(ui::NoticeKind::warning, "The check was cancelled", error);
    } else if (bad == 0) {
        show_notice(ui::NoticeKind::success, "All " + files_text(good) + " match",
                    "The files are the same as when the checksum files were made.");
    } else {
        show_notice(ui::NoticeKind::error, std::to_string(bad) + " of " + files_text(good + bad) + " do not match",
                    "The Status column tells which files changed, are missing or cannot be read.");
    }
}

/// Makes one row for each file, with its size, status and digest.
void ChecksumPage::update_rows() {
    const usize old_count = model_->row_count();
    std::vector<std::vector<std::string>> rows;
    for (usize i = 0; i < rows_.size(); ++i) {
        std::vector<std::string> row(kColumnCount);
        row[kNumber] = std::to_string(i + 1);
        row[kName] = rows_[i].name;
        row[kSize] = rows_[i].size;
        row[kStatus] = rows_[i].status;
        row[kDigest] = rows_[i].digest;
        rows.push_back(std::move(row));
    }
    model_->set_rows(std::move(rows));
    if (model_->row_count() != old_count) {
        table_->rows_changed(root_.context());
    }
    root_.context().invalidate();
}

/// Keeps the state and enables the controls that fit it and the mode.
void ChecksumPage::set_state(State state) {
    state_ = state;
    const bool idle = state == State::idle;
    const bool create = mode_ == Mode::create;
    add_files_button_->set_enabled(state != State::working);
    add_folder_button_->set_enabled(state != State::working);
    clear_button_->set_enabled(idle && !items_.empty());
    for (auto* box : kind_boxes_) {
        box->set_enabled(idle && create);
    }
    output_field_->set_enabled(idle && create);
    cancel_button_->set_enabled(state == State::working);
    start_button_->set_text(create ? "Write checksum files" : "Check files");
    start_button_->set_enabled(can_start());
    relayout();
}

/// Shows the notice of the kind with the text, and hides the others.
void ChecksumPage::show_notice(ui::NoticeKind kind, const std::string& title, const std::string& detail) {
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
std::string ChecksumPage::notice_text() const {
    for (const auto* n : notices_) {
        if (n->visible()) {
            return n->accessible_name();
        }
    }
    return {};
}

/// Shows the file dialog for any files, then adds the chosen files.
void ChecksumPage::choose_files() {
    ui::FileDialogOptions options;
    options.mode = ui::FileDialogMode::open;
    options.title = "Add files";
    options.multiple = true;
    std::vector<std::string> patterns;
    for (const auto k : kChecksumKinds) {
        patterns.push_back(std::string("*") + checksum_extension(k));
    }
    options.filters = {{"All files", {"*"}}, {"Checksum files", patterns}};
    if (!items_.empty()) {
        options.folder = items_.back().parent_path();
    }
    ui::show_file_dialog(root_.context(), std::move(options), [this](ui::FileDialogResult result) {
        if (result.status == ui::FileDialogStatus::failed) {
            show_notice(ui::NoticeKind::error, "The file dialog failed", result.message);
        }
        if (result.status != ui::FileDialogStatus::chosen || result.paths.empty()) {
            return;
        }
        add_items(result.paths);
    });
}

/// Shows the folder dialog, then adds the chosen folder.
void ChecksumPage::choose_folder() {
    ui::FileDialogOptions options;
    options.mode = ui::FileDialogMode::folder;
    options.title = "Add a folder";
    options.accept_label = "Add this folder";
    if (!items_.empty()) {
        options.folder = items_.back().parent_path();
    }
    ui::show_file_dialog(root_.context(), std::move(options), [this](ui::FileDialogResult result) {
        if (result.status == ui::FileDialogStatus::failed) {
            show_notice(ui::NoticeKind::error, "The folder dialog failed", result.message);
        }
        if (result.status != ui::FileDialogStatus::chosen || result.paths.empty()) {
            return;
        }
        add_items(result.paths);
    });
}

/// Asks for a layout and a repaint.
void ChecksumPage::relayout() {
    root_.context().invalidate_layout();
    root_.context().invalidate();
}

}  // namespace dc::dub::app
