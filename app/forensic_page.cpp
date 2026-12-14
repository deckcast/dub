// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "forensic_page.hpp"

#include <deckcast/base/path.hpp>
#include <deckcast/dub/image_formats.hpp>

#include <algorithm>
#include <array>
#include <cstdio>
#include <initializer_list>
#include <system_error>
#include <utility>

namespace dc::dub::app {

namespace {

/// The formats of the format list, in its order.
constexpr std::array<ForensicFormat, 3> kFormats{ForensicFormat::e01, ForensicFormat::ex01, ForensicFormat::l01};

/// The compressions of the compression list, in its order.
constexpr std::array<fs::EwfCompression, 3> kCompressions{fs::EwfCompression::fast, fs::EwfCompression::best,
                                                          fs::EwfCompression::none};

/// The columns of the facts table.
enum Col : usize { kFact, kValue, kColumnCount };

/// Gives the table columns.
std::vector<ui::Column> fact_columns() {
    ui::Column fact;
    fact.title = "Fact";
    fact.width = 160;
    fact.sortable = false;
    ui::Column value;
    value.title = "Value";
    value.width = 300;
    value.flex = 1;
    value.sortable = false;
    return {fact, value};
}

/// Gives the list text of a format.
std::string format_label(ForensicFormat format) {
    switch (format) {
        case ForensicFormat::e01: return "E01 (EnCase 6) of a disc image";
        case ForensicFormat::ex01: return "Ex01 (EnCase 7) of a disc image";
        case ForensicFormat::l01: return "L01 of a folder or file";
    }
    return "E01";
}

/// Gives the text of a digest check: "matches", "DOES NOT MATCH" or "not stored".
std::string verdict(const std::optional<bool>& match) {
    if (!match.has_value()) {
        return "not stored";
    }
    return *match ? "matches" : "DOES NOT MATCH";
}

/// Gives a number of bytes with the binary unit, for example "1.5 MiB (1572864 bytes)".
std::string bytes_text(u64 bytes) {
    constexpr std::array<const char*, 5> kUnits{"bytes", "KiB", "MiB", "GiB", "TiB"};
    auto value = static_cast<f64>(bytes);
    usize unit = 0;
    while (value >= 1024.0 && unit + 1 < kUnits.size()) {
        value /= 1024.0;
        ++unit;
    }
    if (unit == 0) {
        return std::to_string(bytes) + " bytes";
    }
    std::array<char, 64> text{};
    std::snprintf(text.data(), text.size(), "%.1f %s (%llu bytes)", value, kUnits[unit],
                  static_cast<unsigned long long>(bytes));
    return text.data();
}

/// Gives the names of the files, separated by commas.
std::string names_text(const std::vector<std::filesystem::path>& files) {
    std::string names;
    for (const auto& f : files) {
        names += (names.empty() ? "" : ", ") + path_to_utf8(f.filename());
    }
    return names;
}

/// Gives "E01", "Ex01", "L01" or "Lx01" for the facts of an image.
std::string image_kind(const fs::EwfInfo& info) {
    return std::string(info.logical ? "L" : "E") + (info.version == 2 ? "x01" : "01");
}

}  // namespace

/// Keeps the references, makes the widgets and shows the empty page.
ForensicPage::ForensicPage(ui::Root& root, Shell& shell, Poster post)
    : root_(root), shell_(shell), post_(std::move(post)), model_(std::make_shared<ui::StringTableModel>()) {
    build();
    set_state(State::idle);
}

/// Stops the job and waits for the worker.
ForensicPage::~ForensicPage() {
    cancel_ = true;
    wait_for_worker();
}

/// Lays out the page from the top: the source, the format, the case facts, the output, the image to verify, the
/// notices, the facts table and the progress.
void ForensicPage::build() {
    auto& page = shell_.page(Page::explore_forensic);
    page.set_gap(12.0f);

    auto& header = page.emplace<ui::Stack>(ui::Axis::horizontal, 10.0f);
    header.set_align(ui::Align::center);
    header.emplace<ui::Label>("Forensic image", ui::TextRole::heading);
    source_field_ =
        &header.emplace<ui::TextField>("", "Source: a disc image for E01 and Ex01, a folder or file for L01");
    source_field_->set_flex(1);
    source_field_->on_submit([this](const std::string& text) { set_source(path_from_utf8(text)); });
    source_file_button_ = &header.emplace<ui::Button>("Browse...");
    source_file_button_->set_tooltip("Select a disc image, or a file for L01");
    source_file_button_->on_click([this] { choose_source_file(); });
    source_folder_button_ = &header.emplace<ui::Button>("Folder...");
    source_folder_button_->set_tooltip("Select a folder for L01");
    source_folder_button_->on_click([this] { choose_source_folder(); });

    auto& format_row = page.emplace<ui::Stack>(ui::Axis::horizontal, 10.0f);
    format_row.set_align(ui::Align::center);
    auto& format_caption = format_row.emplace<ui::Label>("Format", ui::TextRole::caption);
    format_caption.set_fixed_size({96, 0});
    std::vector<std::string> formats;
    for (const auto f : kFormats) {
        formats.push_back(format_label(f));
    }
    format_list_ = &format_row.emplace<ui::Dropdown>(std::move(formats));
    format_list_->set_fixed_size({260, 0});
    format_list_->on_change([this](usize) {
        update_output_extension();
        set_state(state_);
    });
    format_row.emplace<ui::Label>("Compression", ui::TextRole::caption);
    compression_list_ = &format_row.emplace<ui::Dropdown>(std::vector<std::string>{"Fast", "Best", "None"});
    compression_list_->set_fixed_size({120, 0});

    // The case facts, two fields in each row.
    auto field_row = [&](const char* first, ui::TextField*& a, const char* second, ui::TextField*& b) {
        auto& row = page.emplace<ui::Stack>(ui::Axis::horizontal, 10.0f);
        row.set_align(ui::Align::center);
        auto& c1 = row.emplace<ui::Label>(first, ui::TextRole::caption);
        c1.set_fixed_size({96, 0});
        a = &row.emplace<ui::TextField>("", "");
        a->set_flex(1);
        if (second != nullptr) {
            auto& c2 = row.emplace<ui::Label>(second, ui::TextRole::caption);
            c2.set_fixed_size({96, 0});
            b = &row.emplace<ui::TextField>("", "");
            b->set_flex(1);
        }
    };
    ui::TextField* unused = nullptr;
    field_row("Case number", case_field_, "Evidence", evidence_field_);
    field_row("Examiner", examiner_field_, "Description", description_field_);
    field_row("Notes", notes_field_, nullptr, unused);

    auto& output_row = page.emplace<ui::Stack>(ui::Axis::horizontal, 10.0f);
    output_row.set_align(ui::Align::center);
    auto& output_caption = output_row.emplace<ui::Label>("Image file", ui::TextRole::caption);
    output_caption.set_fixed_size({96, 0});
    output_field_ = &output_row.emplace<ui::TextField>("", "The first segment file (.E01, .Ex01 or .L01)");
    output_field_->set_flex(1);
    output_field_->on_change([this](const std::string&) { set_state(state_); });
    output_button_ = &output_row.emplace<ui::Button>("Browse...");
    output_button_->on_click([this] { choose_output(); });
    make_button_ = &output_row.emplace<ui::Button>("Make image", ui::ButtonKind::primary);
    make_button_->on_click([this] { start_make(); });

    auto& verify_row = page.emplace<ui::Stack>(ui::Axis::horizontal, 10.0f);
    verify_row.set_align(ui::Align::center);
    auto& verify_caption = verify_row.emplace<ui::Label>("Verify", ui::TextRole::caption);
    verify_caption.set_fixed_size({96, 0});
    verify_field_ = &verify_row.emplace<ui::TextField>("", "An E01, Ex01, L01 or Lx01 image to check");
    verify_field_->set_flex(1);
    verify_field_->on_change([this](const std::string&) { set_state(state_); });
    verify_browse_button_ = &verify_row.emplace<ui::Button>("Browse...");
    verify_browse_button_->on_click([this] { choose_verify_image(); });
    verify_button_ = &verify_row.emplace<ui::Button>("Verify image");
    verify_button_->set_tooltip("Read each chunk and compare the MD5 and SHA-1 digests with the stored ones");
    verify_button_->on_click([this] { start_verify(); });

    for (const auto kind :
         {ui::NoticeKind::info, ui::NoticeKind::success, ui::NoticeKind::warning, ui::NoticeKind::error}) {
        auto& n = page.emplace<ui::Notice>(kind, "");
        n.set_visible(false);
        notices_.push_back(&n);
    }

    table_ = &page.emplace<ui::Table>(fact_columns(), model_, ui::SelectionMode::single);
    table_->set_flex(1);
    table_->set_grid_lines(ui::GridLines::horizontal);

    auto& progress_row = page.emplace<ui::Stack>(ui::Axis::horizontal, 12.0f);
    progress_row.set_align(ui::Align::center);
    progress_ = &progress_row.emplace<ui::ProgressBar>(0.0f);
    progress_->set_flex(1);
    progress_text_ = &progress_row.emplace<ui::Label>("", ui::TextRole::value);
    progress_text_->set_fixed_size({220, 0});
    cancel_button_ = &progress_row.emplace<ui::Button>("Cancel");
    cancel_button_->on_click([this] { cancel(); });
}

/// Starts a job on a new worker thread, after the previous one ended.
void ForensicPage::run_worker(std::function<void()> job) {
    wait_for_worker();
    cancel_ = false;
    worker_ = std::thread(std::move(job));
}

/// Joins the worker thread.
void ForensicPage::wait_for_worker() {
    if (worker_.joinable()) {
        worker_.join();
    }
}

/// Puts the source in the field, selects the format that fits it, and suggests the output next to it.
void ForensicPage::set_source(const std::filesystem::path& source) {
    if (state_ != State::idle) {
        return;
    }
    source_field_->set_text(path_to_utf8(source));
    std::error_code ec;
    const bool folder = std::filesystem::is_directory(source, ec);
    if (folder) {
        set_format(ForensicFormat::l01);
    } else if (format() == ForensicFormat::l01 && is_disc_image_file(source)) {
        set_format(ForensicFormat::e01);
    }
    auto out = source;
    const std::string ext = std::string(".") + to_string(format());
    if (folder) {
        // A folder name can have a dot ("Case.2026"), so the extension is added and does not replace a part.
        if (out.filename().empty()) {
            out = out.parent_path();
        }
        out += ext;
    } else {
        out.replace_extension(ext);
    }
    output_field_->set_text(path_to_utf8(out));
    set_state(state_);
}

/// Selects the format in the list and puts its extension on the output.
void ForensicPage::set_format(ForensicFormat format) {
    for (usize i = 0; i < kFormats.size(); ++i) {
        if (kFormats[i] == format) {
            format_list_->set_selected(i);
        }
    }
    update_output_extension();
    set_state(state_);
}

/// Selects the compression in the list.
void ForensicPage::set_compression(fs::EwfCompression compression) {
    for (usize i = 0; i < kCompressions.size(); ++i) {
        if (kCompressions[i] == compression) {
            compression_list_->set_selected(i);
        }
    }
}

/// Puts the case facts in the fields.
void ForensicPage::set_case(const fs::EwfCase& info) {
    case_field_->set_text(info.case_number);
    evidence_field_->set_text(info.evidence_number);
    examiner_field_->set_text(info.examiner);
    description_field_->set_text(info.description);
    notes_field_->set_text(info.notes);
}

/// Puts the path in the output field.
void ForensicPage::set_output(const std::filesystem::path& output) {
    output_field_->set_text(path_to_utf8(output));
    set_state(state_);
}

/// Puts the path in the verify field.
void ForensicPage::set_verify_image(const std::filesystem::path& image) {
    verify_field_->set_text(path_to_utf8(image));
    set_state(state_);
}

/// Reads the format list.
ForensicFormat ForensicPage::format() const noexcept {
    return kFormats[std::min(format_list_->selected(), kFormats.size() - 1)];
}

/// Reads the compression list.
fs::EwfCompression ForensicPage::compression() const noexcept {
    return kCompressions[std::min(compression_list_->selected(), kCompressions.size() - 1)];
}

/// Reads the case fields.
fs::EwfCase ForensicPage::case_facts() const {
    fs::EwfCase info;
    info.case_number = case_field_->text();
    info.evidence_number = evidence_field_->text();
    info.examiner = examiner_field_->text();
    info.description = description_field_->text();
    info.notes = notes_field_->text();
    return info;
}

/// Reads the output field.
std::filesystem::path ForensicPage::output() const {
    return path_from_utf8(output_field_->text());
}

/// Replaces the extension of the output with the extension of the format.
void ForensicPage::update_output_extension() {
    if (output_field_ == nullptr || output_field_->text().empty()) {
        return;
    }
    auto out = output();
    out.replace_extension(std::string(".") + to_string(format()));
    output_field_->set_text(path_to_utf8(out));
}

/// Tells if the page is idle with a source and an output.
bool ForensicPage::can_make() const noexcept {
    return state_ == State::idle && !source_field_->text().empty() && !output_field_->text().empty();
}

/// Tells if the page is idle with an image to verify.
bool ForensicPage::can_verify() const noexcept {
    return state_ == State::idle && !verify_field_->text().empty();
}

/// Gives a function that posts the fraction of the job to the bar and the Jobs rail.
std::function<void(f64)> ForensicPage::progress_function(const std::string& job) {
    return [this, job](f64 fraction) {
        /// Shows the fraction on the UI thread, while the job runs.
        post_([this, job, fraction] {
            if (state_ == State::idle) {
                return;
            }
            const int percent = static_cast<int>(fraction * 100.0);
            progress_->set_progress(static_cast<f32>(fraction));
            progress_text_->set_text(std::to_string(percent) + "%");
            shell_.set_job(job, std::to_string(percent) + "%", static_cast<f32>(fraction));
            root_.context().invalidate();
        });
    };
}

/// Writes the forensic image on the worker thread.
void ForensicPage::start_make() {
    if (!can_make()) {
        return;
    }
    ForensicMakeOptions options;
    options.format = format();
    options.compression = compression();
    options.info = case_facts();
    const auto source = path_from_utf8(source_field_->text());
    const auto out = output();
    made_.reset();
    verified_.reset();
    set_facts({});
    set_state(State::making);
    show_notice(ui::NoticeKind::info, "", "");
    progress_->set_progress(0.0f);
    progress_text_->set_text("Writing");
    const std::string job = std::string(to_string(options.format)) + " · " + path_to_utf8(source.filename());
    shell_.set_job(job, "Starting", 0.0f);
    run_worker([this, source, out, options, progress = progress_function(job)] {
        auto report = make_forensic_image(source, out, options, progress, &cancel_);
        post_([this, report = std::move(report)]() mutable { apply_make(std::move(report)); });
    });
}

/// Verifies the image on the worker thread.
void ForensicPage::start_verify() {
    if (!can_verify()) {
        return;
    }
    const auto image = path_from_utf8(verify_field_->text());
    made_.reset();
    verified_.reset();
    set_facts({});
    set_state(State::verifying);
    show_notice(ui::NoticeKind::info, "", "");
    progress_->set_progress(0.0f);
    progress_text_->set_text("Reading");
    const std::string job = "Verify · " + path_to_utf8(image.filename());
    shell_.set_job(job, "Starting", 0.0f);
    run_worker([this, image, progress = progress_function(job)] {
        auto report = verify_forensic_image(image, progress, &cancel_);
        post_([this, report = std::move(report)]() mutable { apply_verify(std::move(report)); });
    });
}

/// Asks the worker to stop after the next chunk.
void ForensicPage::cancel() {
    if (state_ != State::idle) {
        cancel_ = true;
        progress_text_->set_text("Cancelling...");
    }
}

/// Clears the Jobs rail and the state, and shows the error of a failed job.
bool ForensicPage::end_job(const Error* error, const char* failed_title, const char* cancelled_title) {
    shell_.set_job("", "", 0.0f);
    set_state(State::idle);
    if (error == nullptr) {
        progress_->set_progress(1.0f);
        progress_text_->set_text("Done");
        return false;
    }
    progress_->set_progress(0.0f);
    progress_text_->set_text("");
    const bool cancelled = cancel_ && error->code == ErrorCode::conflict;
    show_notice(cancelled ? ui::NoticeKind::warning : ui::NoticeKind::error, cancelled ? cancelled_title : failed_title,
                error->message);
    return true;
}

/// Shows the files and the digests of the new image, and puts the image in the verify field.
void ForensicPage::apply_make(Result<ForensicMakeReport> report) {
    if (end_job(report.ok() ? nullptr : &report.error(), "The forensic image was not written",
                "The forensic image was cancelled")) {
        return;
    }
    made_ = std::move(report).value();
    std::vector<std::pair<std::string, std::string>> facts{
        {"Format", to_string(made_->format)},
        {"Segment files", names_text(made_->files)},
        {"Media data", bytes_text(made_->media_bytes)},
    };
    if (made_->format == ForensicFormat::l01) {
        facts.emplace_back("Files and folders", std::to_string(made_->entries));
    }
    facts.emplace_back("MD5", made_->md5);
    facts.emplace_back("SHA-1", made_->sha1);
    set_facts(std::move(facts));
    if (!made_->files.empty()) {
        verify_field_->set_text(path_to_utf8(made_->files.front()));
    }
    set_state(State::idle);
    show_notice(ui::NoticeKind::success, std::string(to_string(made_->format)) + " image written",
                std::to_string(made_->files.size()) +
                    (made_->files.size() == 1 ? " segment file in " : " segment files in ") +
                    (made_->files.empty() ? std::string() : path_to_utf8(made_->files.front().parent_path())) +
                    ". Select Verify image to read it again.");
}

/// Shows the facts of the image and the result of each check.
void ForensicPage::apply_verify(Result<ForensicVerifyReport> report) {
    if (end_job(report.ok() ? nullptr : &report.error(), "The image could not be verified",
                "The check was cancelled")) {
        return;
    }
    verified_ = std::move(report).value();
    const auto& r = *verified_;
    const auto& info = r.info;
    std::vector<std::pair<std::string, std::string>> facts{
        {"Format", image_kind(info)},
        {"Segment files", std::to_string(info.segments)},
        {"Media data", bytes_text(info.media_bytes)},
    };
    const std::pair<const char*, const std::string*> texts[] = {
        {"Case number", &info.info.case_number},
        {"Evidence", &info.info.evidence_number},
        {"Examiner", &info.info.examiner},
        {"Description", &info.info.description},
        {"Notes", &info.info.notes},
        {"Acquired", &info.info.acquired},
    };
    for (const auto& [name, text] : texts) {
        if (!text->empty()) {
            facts.emplace_back(name, *text);
        }
    }
    facts.emplace_back("Chunks", std::to_string(r.chunks) + ", " + std::to_string(r.bad_chunks) + " bad");
    if (r.bad_chunks != 0) {
        facts.emplace_back("First bad chunk", std::to_string(r.first_bad_chunk));
    }
    facts.emplace_back("MD5", r.md5 + " (" + verdict(r.md5_match) + ")");
    facts.emplace_back("SHA-1", r.sha1 + " (" + verdict(r.sha1_match) + ")");
    if (info.logical) {
        facts.emplace_back("Files", std::to_string(r.files) + ", " + std::to_string(r.files_checked) + " checked");
        for (const auto& path : r.mismatch) {
            facts.emplace_back("DOES NOT MATCH", path);
        }
        for (const auto& path : r.failed) {
            facts.emplace_back("NOT READ", path);
        }
    }
    set_facts(std::move(facts));
    if (!r.ok()) {
        show_notice(ui::NoticeKind::error, "Not verified",
                    "A chunk, a digest or a file does not agree with the image. The table tells which.");
    } else if (!r.has_stored_digest()) {
        show_notice(ui::NoticeKind::warning, "No stored digest",
                    "The image keeps no digest of its data: only the chunk checksums were checked.");
    } else {
        show_notice(ui::NoticeKind::success, "Verified",
                    "Each chunk is good, and the stored digests agree with the data.");
    }
}

/// Puts one row for each fact in the table.
void ForensicPage::set_facts(std::vector<std::pair<std::string, std::string>> facts) {
    const usize old_count = model_->row_count();
    std::vector<std::vector<std::string>> rows;
    for (auto& [fact, value] : facts) {
        std::vector<std::string> row(kColumnCount);
        row[kFact] = std::move(fact);
        row[kValue] = std::move(value);
        rows.push_back(std::move(row));
    }
    model_->set_rows(std::move(rows));
    if (model_->row_count() != old_count) {
        table_->rows_changed(root_.context());
    }
    root_.context().invalidate();
}

/// Keeps the state and enables the controls that fit it.
void ForensicPage::set_state(State state) {
    state_ = state;
    const bool idle = state == State::idle;
    for (auto* w : std::initializer_list<ui::Widget*>{source_field_, source_file_button_, source_folder_button_,
                                                      format_list_, compression_list_, case_field_, evidence_field_,
                                                      examiner_field_, description_field_, notes_field_, output_field_,
                                                      output_button_, verify_field_, verify_browse_button_}) {
        w->set_enabled(idle);
    }
    make_button_->set_enabled(can_make());
    verify_button_->set_enabled(can_verify());
    cancel_button_->set_enabled(!idle);
    relayout();
}

/// Shows the notice of the kind with the text, and hides the others.
void ForensicPage::show_notice(ui::NoticeKind kind, const std::string& title, const std::string& detail) {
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
std::string ForensicPage::notice_text() const {
    for (const auto* n : notices_) {
        if (n->visible()) {
            return n->accessible_name();
        }
    }
    return {};
}

/// Shows the file dialog for a disc image or any file, then sets the source.
void ForensicPage::choose_source_file() {
    ui::FileDialogOptions options;
    options.mode = ui::FileDialogMode::open;
    options.title = "Select the source";
    options.filters = {{"Disc images", disc_image_patterns()}, {"All files", {"*"}}};
    ui::show_file_dialog(root_.context(), std::move(options), [this](ui::FileDialogResult result) {
        if (result.status == ui::FileDialogStatus::failed) {
            show_notice(ui::NoticeKind::error, "The file dialog failed", result.message);
        }
        if (result.status == ui::FileDialogStatus::chosen && !result.paths.empty()) {
            set_source(result.paths.front());
        }
    });
}

/// Shows the folder dialog, then sets the folder as the source of an L01 image.
void ForensicPage::choose_source_folder() {
    ui::FileDialogOptions options;
    options.mode = ui::FileDialogMode::folder;
    options.title = "Select the folder";
    options.accept_label = "Use this folder";
    ui::show_file_dialog(root_.context(), std::move(options), [this](ui::FileDialogResult result) {
        if (result.status == ui::FileDialogStatus::failed) {
            show_notice(ui::NoticeKind::error, "The folder dialog failed", result.message);
        }
        if (result.status == ui::FileDialogStatus::chosen && !result.paths.empty()) {
            set_source(result.paths.front());
        }
    });
}

/// Shows the save dialog for the first segment file.
void ForensicPage::choose_output() {
    const std::string ext = std::string(".") + to_string(format());
    ui::FileDialogOptions options;
    options.mode = ui::FileDialogMode::save;
    options.title = "Save the forensic image";
    options.filters = {{std::string(to_string(format())) + " images", {"*" + ext}}, {"All files", {"*"}}};
    const auto current = output();
    if (!current.empty()) {
        options.folder = current.parent_path();
        options.file_name = path_to_utf8(current.filename());
    }
    ui::show_file_dialog(root_.context(), std::move(options), [this](ui::FileDialogResult result) {
        if (result.status == ui::FileDialogStatus::failed) {
            show_notice(ui::NoticeKind::error, "The file dialog failed", result.message);
        }
        if (result.status == ui::FileDialogStatus::chosen && !result.paths.empty()) {
            set_output(result.paths.front());
            update_output_extension();
        }
    });
}

/// Shows the file dialog for a forensic image, then puts it in the verify field.
void ForensicPage::choose_verify_image() {
    ui::FileDialogOptions options;
    options.mode = ui::FileDialogMode::open;
    options.title = "Select the image to verify";
    options.filters = {
        {"Forensic images", {"*.E01", "*.e01", "*.Ex01", "*.ex01", "*.L01", "*.l01", "*.Lx01", "*.lx01"}},
        {"All files", {"*"}}};
    ui::show_file_dialog(root_.context(), std::move(options), [this](ui::FileDialogResult result) {
        if (result.status == ui::FileDialogStatus::failed) {
            show_notice(ui::NoticeKind::error, "The file dialog failed", result.message);
        }
        if (result.status == ui::FileDialogStatus::chosen && !result.paths.empty()) {
            set_verify_image(result.paths.front());
        }
    });
}

/// Asks for a layout and a repaint.
void ForensicPage::relayout() {
    root_.context().invalidate_layout();
    root_.context().invalidate();
}

}  // namespace dc::dub::app
