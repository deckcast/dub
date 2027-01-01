// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "capture_page.hpp"

#include <deckcast/base/path.hpp>

#include "photo_cd_page.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <string_view>
#include <utility>

namespace dc::dub::app {

namespace {

/// The size of the picture on the page. The shape is 4:3.
constexpr f32 kPictureWidth = 520.0F;
constexpr f32 kPictureHeight = 390.0F;

/// Reads a whole number, or gives no value.
std::optional<u64> to_number(std::string_view text) {
    u64 n = 0;
    const auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), n);
    if (ec != std::errc{} || end != text.data() + text.size()) {
        return std::nullopt;
    }
    return n;
}

/// Gives the base name of a capture: the file name without all its extensions, for example "disc" for "disc.tbc.db".
std::string base_name(const std::filesystem::path& file) {
    std::string name = path_to_utf8(file.filename());
    for (const std::string_view suffix :
         {"_chroma.tbc", ".tbc.db", ".tbc.json", ".tbc", ".cvbs", ".cvbsy", ".cvbsc", ".meta"}) {
        if (name.size() > suffix.size() && name.ends_with(suffix)) {
            return name.substr(0, name.size() - suffix.size());
        }
    }
    return path_to_utf8(file.stem());
}

}  // namespace

/// Starts with the exports that each capture has. The sounds and the disc image depend on the files of the capture.
std::vector<CaptureExportChoice> capture_export_choices(const CaptureViewer& capture) {
    std::vector<CaptureExportChoice> out{
        {CaptureOutput::video, ".mkv", "Video, lossless (MKV, FFV1)"},
        {CaptureOutput::video, ".mov", "Video for editors (MOV, ProRes)"},
        {CaptureOutput::frame, ".png", "This frame (PNG)"},
        {CaptureOutput::frame, ".tiff", "This frame (TIFF)"},
    };
    const usize sounds = capture.files().sound.size();
    for (usize i = 0; i < sounds; ++i) {
        const std::string name = sounds == 1 ? "Analogue sound" : "Analogue sound " + std::to_string(i + 1);
        out.push_back({CaptureOutput::analogue_sound, ".wav", name + " (WAV)", i});
        out.push_back({CaptureOutput::analogue_sound, ".flac", name + " (FLAC)", i});
    }
    if (capture.digital().present) {
        if (!capture.digital().data) {
            out.push_back({CaptureOutput::digital_sound, ".wav", "Digital sound (WAV)"});
            out.push_back({CaptureOutput::digital_sound, ".flac", "Digital sound (FLAC)"});
        }
        out.push_back({CaptureOutput::disc_image, ".cue", "Digital track (BIN and CUE)"});
    }
    return out;
}

/// Keeps the references, makes the widgets and shows the empty state.
CapturePage::CapturePage(ui::Root& root, Shell& shell, Post post, AppSettings& settings)
    : PageBase(root, shell, std::move(post)), settings_(settings), model_(std::make_shared<ui::StringTableModel>()) {
    build();
    set_state(State::empty);
}

/// Stops an export and waits for the worker.
CapturePage::~CapturePage() {
    stop_worker();
}

/// Lays out the page from the top: file, notices, picture and facts, export.
void CapturePage::build() {
    auto& page = shell_.page(PageId::copy_capture);
    page.set_gap(12.0F);
    build_header(page);
    add_notices(page);
    build_viewer(page);
    build_export(page);
}

/// Adds the heading, the file field and its buttons.
void CapturePage::build_header(ui::Stack& page) {
    auto& header = page.emplace<ui::Stack>(ui::Axis::horizontal, 10.0F);
    header.set_align(ui::Align::center);
    header.emplace<ui::Label>("Copy a LaserDisc or tape", ui::TextRole::heading);
    file_field_ =
        &header.emplace<ui::TextField>("", "Decoded capture (.tbc or .cvbs) or raw capture (.ldf, .lds or .flac)");
    file_field_->set_flex(1);
    browse_button_ = &header.emplace<ui::Button>("Browse...");
    browse_button_->on_click([this] { choose_file(); });
    open_button_ = &header.emplace<ui::Button>("Open");
    open_button_->on_click([this] {
        if (!file_field_->text().empty()) {
            open_capture(path_from_utf8(file_field_->text()));
        }
    });
}

/// Adds the picture with its slider on the left, and the facts with the chapters above them on the right.
void CapturePage::build_viewer(ui::Stack& page) {
    auto& middle = page.emplace<ui::Stack>(ui::Axis::horizontal, 16.0F);
    middle.set_flex(1);
    auto& viewer = middle.emplace<ui::Stack>(ui::Axis::vertical, 8.0F);
    picture_ = &viewer.emplace<ui::ImageView>(kPictureWidth, kPictureHeight);
    picture_->set_placeholder(ui::Icon::disc, "No picture");
    auto& controls = viewer.emplace<ui::Stack>(ui::Axis::horizontal, 8.0F);
    controls.set_align(ui::Align::center);
    controls.set_fixed_size({kPictureWidth, 0});
    back_button_ = &controls.emplace<ui::IconButton>(ui::Icon::chevron_left);
    back_button_->set_accessible_name("Previous frame");
    back_button_->on_click([this] {
        if (wanted_ > 0) {
            show_frame(wanted_ - 1);
        }
    });
    position_ = &controls.emplace<ui::Slider>(0.0F);
    position_->set_flex(1);
    position_->set_accessible_name("Position");
    position_->on_change([this](f32 value) {
        if (capture_) {
            show_frame(static_cast<u64>(
                std::llround(static_cast<f64>(value) * static_cast<f64>(capture_->info().frames - 1))));
        }
    });
    next_button_ = &controls.emplace<ui::IconButton>(ui::Icon::chevron_right);
    next_button_->set_accessible_name("Next frame");
    next_button_->on_click([this] { show_frame(wanted_ + 1); });
    frame_label_ = &viewer.emplace<ui::Label>("", ui::TextRole::caption);
    frame_label_->set_fixed_size({kPictureWidth, 0});

    auto& side = middle.emplace<ui::Stack>(ui::Axis::vertical, 10.0F);
    side.set_flex(1);
    chapter_list_ = &side.emplace<ui::Dropdown>(std::vector<std::string>{"No chapters"});
    chapter_list_->on_change([this](usize index) { show_chapter(index); });
    table_ =
        &side.emplace<ui::Table>(std::vector<ui::Column>{table_column("Capture", 150, 0), table_column("", 160, 1)},
                                 model_, ui::SelectionMode::single);
    table_->set_flex(1);
    table_->set_grid_lines(ui::GridLines::both);
}

/// Adds the list of the exports with their options, the output folder and the progress.
void CapturePage::build_export(ui::Stack& page) {
    auto& options = page.emplace<ui::Stack>(ui::Axis::horizontal, 10.0F);
    options.set_align(ui::Align::center);
    export_list_ = &options.emplace<ui::Dropdown>(std::vector<std::string>{"No capture is open"});
    export_list_->set_fixed_size({260, 0});
    export_list_->on_change([this](usize index) { choose_export(index); });
    range_label_ = &options.emplace<ui::Label>("Frames", ui::TextRole::body);
    first_field_ = &options.emplace<ui::TextField>("", "First");
    first_field_->set_fixed_size({90, 0});
    options.emplace<ui::Label>("to", ui::TextRole::body);
    last_field_ = &options.emplace<ui::TextField>("", "Last");
    last_field_->set_fixed_size({90, 0});
    colour_box_ = &options.emplace<ui::CheckBox>("Colour", true);
    overwrite_box_ = &options.emplace<ui::CheckBox>("Replace files", false);

    auto& output_row = page.emplace<ui::Stack>(ui::Axis::horizontal, 10.0F);
    output_row.set_align(ui::Align::center);
    output_dir_ = &output_row.emplace<ui::TextField>(path_to_utf8(settings_.output_dir), "Output folder");
    output_dir_->set_flex(1);
    output_dir_->on_change([this](const std::string& t) { settings_.output_dir = path_from_utf8(t); });
    output_button_ = &output_row.emplace<ui::Button>("Browse...");
    output_button_->on_click([this] { choose_output_folder(); });
    cancel_button_ = &output_row.emplace<ui::Button>("Cancel");
    cancel_button_->on_click([this] { cancel(); });
    export_button_ = &output_row.emplace<ui::Button>("Export", ui::ButtonKind::primary);
    export_button_->on_click([this] { start_export(); });

    auto& progress_row = page.emplace<ui::Stack>(ui::Axis::horizontal, 12.0F);
    progress_row.set_align(ui::Align::center);
    progress_ = &progress_row.emplace<ui::ProgressBar>(0.0F);
    progress_->set_flex(1);
    progress_text_ = &progress_row.emplace<ui::Label>("", ui::TextRole::value);
    progress_text_->set_fixed_size({220, 0});
}

/// Opens the set, then reads the codes of all frames for the chapters.
Result<CapturePage::Opened> CapturePage::read_capture(const std::filesystem::path& file, const JobControl& control) {
    if (is_raw_capture(file)) {
        auto raw = examine_raw_capture(file);
        if (!raw.ok()) {
            return raw.error();
        }
        Opened out;
        out.raw = raw.value();
        return out;
    }
    auto open = CaptureViewer::open(file);
    if (!open.ok()) {
        return open.error();
    }
    Opened out;
    out.capture = std::move(open).value();
    auto chapters = out.capture->chapters(control);
    if (!chapters.ok()) {
        return chapters.error();
    }
    out.chapters = std::move(chapters).value();
    return out;
}

/// Starts the worker. A job in progress keeps the capture.
void CapturePage::open_capture(const std::filesystem::path& file) {
    if (state_ == State::exporting || state_ == State::reading || state_ == State::decoding) {
        return;
    }
    file_field_->set_text(path_to_utf8(file));
    set_state(State::reading);
    show_notice(ui::NoticeKind::info, "Opening the capture", "The metadata, the chapters and the digital track");
    auto progress = job_progress(*progress_, "Open a capture", "Chapters", [this] { return state_ == State::reading; });
    run_worker([this, file, progress] {
        auto opened = read_capture(file, fraction_control(progress, &cancel_));
        post_([this, file, opened = std::move(opened)]() mutable { apply_capture(file, std::move(opened)); });
    });
}

/// Keeps the capture, fills the lists and shows the first frame. After an error, the page is empty.
void CapturePage::apply_capture(const std::filesystem::path& file, Result<Opened> opened) {
    clear_job();
    progress_->set_progress(0.0F);
    progress_text_->set_text("");
    exported_.clear();
    shown_.reset();
    loading_ = false;
    wanted_ = 0;
    picture_->clear_image();
    frame_label_->set_text("");
    position_->set_value(0.0F);
    capture_.reset();
    raw_.reset();
    chapters_.clear();
    choices_.clear();
    std::vector<std::vector<std::string>> rows;
    std::vector<std::string> chapter_names;
    std::vector<std::string> export_names;
    if (opened.ok()) {
        file_ = file;
        raw_ = opened.value().raw;
        capture_ = std::move(opened.value().capture);
        chapters_ = std::move(opened.value().chapters);
        if (capture_) {
            choices_ = capture_export_choices(*capture_);
        }
        for (auto& [name, text] : raw_ ? describe_raw_capture(*raw_) : describe_capture(*capture_)) {
            rows.push_back({std::move(name), std::move(text)});
        }
        for (const CaptureChapter& chapter : chapters_) {
            chapter_names.push_back("Chapter " + std::to_string(chapter.number) + ", frame " +
                                    std::to_string(chapter.frame + 1));
        }
        for (const CaptureExportChoice& choice : choices_) {
            export_names.push_back(choice.name);
        }
        if (raw_) {
            export_names.emplace_back("Decode to a video set (TBC)");
        }
    }
    model_->set_rows(std::move(rows));
    table_->rows_changed(root_.context());
    chapter_list_->set_options(chapter_names.empty() ? std::vector<std::string>{"No chapters"} : chapter_names);
    chapter_list_->set_selected(0);
    export_list_->set_options(export_names.empty() ? std::vector<std::string>{"No capture is open"} : export_names);
    export_list_->set_selected(0);
    range_label_->set_text(raw_ ? "Seconds" : "Frames");
    export_button_->set_text(raw_ ? "Decode" : "Export");
    picture_->set_placeholder(ui::Icon::disc, raw_ ? "Decode the capture to see its picture" : "No picture");
    if (raw_) {
        show_raw_capture();
        return;
    }
    if (!capture_) {
        set_range(0, 0);
        set_state(State::empty);
        const bool cancelled = cancel_ && opened.error().code == ErrorCode::conflict;
        show_notice(cancelled ? ui::NoticeKind::warning : ui::NoticeKind::error,
                    cancelled ? "The open was cancelled" : "The capture could not be opened", opened.error().message);
        return;
    }
    position_->set_step(1.0F / static_cast<f32>(std::max<u64>(capture_->info().frames - 1, 1)));
    set_range(1, capture_->info().frames);
    show_notice(ui::NoticeKind::info, "");
    set_state(State::ready);
    show_frame(0);
}

/// The times start as the full capture. The controls stay off when the capture has no known signal.
void CapturePage::show_raw_capture() {
    set_state(State::raw);
    set_range(0, static_cast<u64>(std::ceil(raw_->seconds)));
    if (raw_->decodable()) {
        first_field_->set_text("0");
        show_notice(
            ui::NoticeKind::info, "This is a raw capture",
            "Decode it to see its picture and to export it. The decode writes a video set to the output folder. "
            "For a quick look, decode only a few seconds.");
    } else {
        show_notice(
            ui::NoticeKind::warning, "Dub does not know the signal of this raw capture",
            "Dub decodes the raw captures of LaserDiscs, VHS tapes and S-VHS tapes. For other tapes, use vhs-decode, "
            "then open the .tbc file.");
    }
}

/// Keeps the number, moves the slider, and starts the worker when it is free.
void CapturePage::show_frame(u64 frame) {
    if (state_ != State::ready || capture_->info().frames == 0) {
        return;
    }
    const u64 last = capture_->info().frames - 1;
    wanted_ = std::min(frame, last);
    position_->set_value(last == 0 ? 0.0F : static_cast<f32>(static_cast<f64>(wanted_) / static_cast<f64>(last)));
    if (!loading_) {
        load_frame();
    }
}

/// The worker has its own reference to the capture, and the UI thread reads only the facts, which do not change.
void CapturePage::load_frame() {
    loading_ = true;
    run_worker([this, capture = capture_, frame = wanted_] {
        auto decoded = capture->frame(frame);
        post_([this, decoded = std::move(decoded)]() mutable { apply_frame(std::move(decoded)); });
    });
}

/// Shows the picture and one line with the frame, the time, the codes and the dropouts.
void CapturePage::apply_frame(Result<CaptureFrame> frame) {
    if (!loading_ || !capture_) {
        return;
    }
    loading_ = false;
    if (!frame.ok()) {
        show_notice(ui::NoticeKind::error, "The frame could not be read", frame.error().message);
        return;
    }
    const CaptureFrame& f = frame.value();
    shown_ = f.number;
    picture_->set_image(to_ui_image(f.picture));
    const f64 time = capture_->seconds() * static_cast<f64>(f.number) / static_cast<f64>(capture_->info().frames);
    std::string text = "Frame " + std::to_string(f.number + 1) + " of " + std::to_string(capture_->info().frames) +
                       ", " + capture_time(time);
    if (const std::string codes = describe_disc_codes(f.codes); !codes.empty()) {
        text += "  \u00b7  " + codes;
    }
    if (f.dropouts > 0) {
        text += "  \u00b7  " + std::to_string(f.dropouts) + (f.dropouts == 1 ? " dropout" : " dropouts");
    }
    frame_label_->set_text(text);
    relayout();
    if (state_ == State::ready && wanted_ != f.number) {
        load_frame();
    }
}

/// Goes to the frame of the chapter.
void CapturePage::show_chapter(usize index) {
    if (index < chapters_.size()) {
        chapter_list_->set_selected(index);
        show_frame(chapters_[index].frame);
    }
}

/// Selects the entry and enables the fields that the export uses.
void CapturePage::choose_export(usize index) {
    if (index < choices_.size()) {
        export_list_->set_selected(index);
        set_state(state_);
    }
}

/// Writes the numbers in the fields. A 0 empties the field.
void CapturePage::set_range(u64 first, u64 last) {
    first_field_->set_text(first == 0 ? "" : std::to_string(first));
    last_field_->set_text(last == 0 ? "" : std::to_string(last));
}

/// Puts the folder in the field and in the settings.
void CapturePage::set_output_folder(const std::filesystem::path& folder) {
    output_dir_->set_text(path_to_utf8(folder));
    settings_.output_dir = folder;
    relayout();
}

/// Sets the box.
void CapturePage::set_overwrite(bool overwrite) {
    overwrite_box_->set_checked(overwrite);
}

/// An empty field is the start or the end of the capture.
std::optional<analog::FrameRange> CapturePage::range() const {
    const u64 frames = capture_->info().frames;
    const auto first = first_field_->text().empty() ? std::optional<u64>(1) : to_number(first_field_->text());
    const auto last = last_field_->text().empty() ? std::optional<u64>(frames) : to_number(last_field_->text());
    if (!first || !last || *first == 0 || *first > *last || *last > frames) {
        return std::nullopt;
    }
    return analog::FrameRange{*first - 1, *last - *first + 1};
}

/// A picture gets the number of its frame, and a second sound gets the number of the sound.
std::filesystem::path CapturePage::export_file(const CaptureExportChoice& choice, u64 first) const {
    std::string name = base_name(file_);
    if (choice.output == CaptureOutput::frame) {
        std::array<char, 32> number{};
        std::snprintf(number.data(), number.size(), "-%06llu", static_cast<unsigned long long>(first + 1));
        name += number.data();
    } else if (choice.output == CaptureOutput::digital_sound) {
        name += "-digital";
    } else if (choice.sound_index > 0) {
        name += "-" + std::to_string(choice.sound_index + 1);
    }
    return settings_.output_dir / path_from_utf8(name + choice.extension);
}

/// The files have no other place to go.
bool CapturePage::has_output_folder() {
    if (settings_.output_dir.empty()) {
        show_notice(ui::NoticeKind::warning, "Choose an output folder", "The files go into this folder.");
        return false;
    }
    return true;
}

/// Reads the times, then decodes the capture and opens the result in one job.
void CapturePage::start_decode() {
    const auto first = first_field_->text().empty() ? std::optional<u64>(0) : to_number(first_field_->text());
    const auto last = to_number(last_field_->text());
    if (!first || (!last && !last_field_->text().empty()) || (last && *first >= *last)) {
        show_notice(ui::NoticeKind::warning, "The times are not correct",
                    "Type the seconds of the start and of the end of the part to decode.");
        return;
    }
    RawDecodeSettings settings;
    settings.video = settings_.output_dir / path_from_utf8(base_name(file_) + ".tbc");
    settings.disc.system = raw_->facts.system;
    settings.disc.start = static_cast<f64>(*first);
    if (last) {
        settings.disc.length = static_cast<f64>(*last - *first);
    }
    settings.disc.overwrite = overwrite_box_->checked();
    exported_.clear();
    set_state(State::decoding);
    show_notice(ui::NoticeKind::info, "");
    progress_text_->set_text("Decoding");
    auto progress =
        job_progress(*progress_, "Decode a capture", "LaserDisc or tape", [this] { return state_ == State::decoding; });
    run_worker([this, raw = file_, settings, progress] {
        std::error_code ec;
        std::filesystem::create_directories(settings.video.parent_path(), ec);
        // The decode fails with a clear error when the folder could not be made.
        const JobControl control = fraction_control(progress, &cancel_);
        auto decoded = [&]() -> Result<Decoded> {
            auto report = decode_raw_capture(raw, settings, control.part(0.0, 0.98));
            if (!report.ok()) {
                return report.error();
            }
            auto opened = read_capture(report.value().video, control.part(0.98, 1.0));
            if (!opened.ok()) {
                return opened.error();
            }
            return Decoded{std::move(report).value(), std::move(opened).value()};
        }();
        post_([this, decoded = std::move(decoded)]() mutable { apply_decode(std::move(decoded)); });
    });
}

/// After an error, the raw capture stays open.
void CapturePage::apply_decode(Result<Decoded> decoded) {
    if (!decoded.ok()) {
        clear_job();
        set_state(State::raw);
        show_failure("decode", decoded.error());
        return;
    }
    const RawDecodeReport report = std::move(decoded.value().report);
    apply_capture(report.video, std::move(decoded.value().opened));
    show_success("decode", report.video, report.summary, report.warnings);
}

/// Makes the settings from the controls and writes the export on the worker thread.
void CapturePage::start_export() {
    if (!can_export() || !has_output_folder()) {
        return;
    }
    if (state_ == State::raw) {
        start_decode();
        return;
    }
    const CaptureExportChoice& choice = choices_[std::min(export_list_->selected(), choices_.size() - 1)];
    CaptureExportSettings settings;
    settings.output = choice.output;
    settings.sound_index = choice.sound_index;
    settings.colour = colour_box_->checked();
    settings.overwrite = overwrite_box_->checked();
    if (choice.output == CaptureOutput::frame) {
        settings.range = {wanted_, 1};
    } else if (const auto frames = range()) {
        settings.range = *frames;
    } else {
        show_notice(ui::NoticeKind::warning, "The frames are not correct",
                    "Type a first and a last frame from 1 to " + std::to_string(capture_->info().frames) + ".");
        return;
    }
    settings.file = export_file(choice, settings.range.first);
    exported_.clear();
    set_state(State::exporting);
    show_notice(ui::NoticeKind::info, "");
    progress_text_->set_text("Exporting");
    auto progress =
        job_progress(*progress_, "Export a capture", choice.name, [this] { return state_ == State::exporting; });
    run_worker([this, capture = file_, settings, progress] {
        std::error_code ec;
        std::filesystem::create_directories(settings.file.parent_path(), ec);
        // The export fails with a clear error when the folder could not be made.
        auto report = export_capture(capture, settings, fraction_control(progress, &cancel_));
        post_([this, file = settings.file, report = std::move(report)]() mutable {
            apply_export(file, std::move(report));
        });
    });
}

/// Sets the cancel flag. The worker stops before the next frame.
void CapturePage::cancel() {
    if (state_ == State::exporting || state_ == State::reading || state_ == State::decoding) {
        cancel_job();
        progress_text_->set_text("Cancelling...");
    }
}

/// Shows a notice with the file, the warnings or the error.
void CapturePage::apply_export(const std::filesystem::path& file, Result<CaptureExportReport> report) {
    clear_job();
    set_state(State::ready);
    if (shown_ != wanted_) {
        show_frame(wanted_);  // The user asked for a frame just before the export.
    }
    if (!report.ok()) {
        show_failure("export", report.error());
        return;
    }
    show_success("export", file, report.value().summary, report.value().warnings);
}

/// A conflict without a cancel is a file that exists.
void CapturePage::show_failure(const std::string& job, const Error& error) {
    progress_->set_progress(0.0F);
    progress_text_->set_text("");
    const bool cancelled = cancel_ && error.code == ErrorCode::conflict;
    show_notice(cancelled ? ui::NoticeKind::warning : ui::NoticeKind::error,
                "The " + job + (cancelled ? " was cancelled" : " failed"), error.message);
}

/// Keeps the file and shows one notice for all.
void CapturePage::show_success(const std::string& job, const std::filesystem::path& file, const std::string& summary,
                               const std::vector<std::string>& warnings) {
    exported_ = file;
    progress_->set_progress(1.0F);
    progress_text_->set_text("Done");
    std::string detail = path_to_utf8(file) + ". " + summary + ".";
    for (const std::string& warning : warnings) {
        detail += " " + warning;
    }
    show_notice(warnings.empty() ? ui::NoticeKind::success : ui::NoticeKind::warning,
                "The " + job + (warnings.empty() ? " is complete" : " is complete, with warnings"), detail);
}

/// Keeps the state and enables the controls that fit it.
void CapturePage::set_state(State state) {
    state_ = state;
    const bool idle = state == State::empty || state == State::ready || state == State::raw;
    const bool ready = state == State::ready;
    const bool decodable = state == State::raw && raw_->decodable();
    const usize selected = export_list_->selected();
    const CaptureOutput output = selected < choices_.size() ? choices_[selected].output : CaptureOutput::video;
    const bool frame = output == CaptureOutput::frame;
    for (ui::Widget* widget : std::initializer_list<ui::Widget*>{file_field_, browse_button_, open_button_, output_dir_,
                                                                 output_button_, overwrite_box_}) {
        widget->set_enabled(idle);
    }
    for (ui::Widget* widget : std::initializer_list<ui::Widget*>{back_button_, position_, next_button_, export_list_}) {
        widget->set_enabled(ready);
    }
    chapter_list_->set_enabled(ready && !chapters_.empty());
    first_field_->set_enabled((ready && !frame) || decodable);
    last_field_->set_enabled((ready && !frame) || decodable);
    colour_box_->set_enabled(ready && (frame || output == CaptureOutput::video));
    cancel_button_->set_enabled(state == State::exporting || state == State::reading || state == State::decoding);
    export_button_->set_enabled(can_export());
    relayout();
}

/// Shows the file dialog for captures, then opens the chosen file.
void CapturePage::choose_file() {
    ui::FileDialogOptions options;
    options.mode = ui::FileDialogMode::open;
    options.title = "Open a LaserDisc or tape capture";
    options.filters = {{"Captures", {"*.tbc", "*.cvbs", "*.cvbsy", "*.tbc.json", "*.tbc.db", "*.ldf", "*.lds"}},
                       {"Raw captures of other forms", {"*.flac", "*.s16", "*.u16", "*.s8", "*.u8"}},
                       {"All files", {"*"}}};
    if (!file_.empty()) {
        options.folder = file_.parent_path();
    }
    ui::show_file_dialog(root_.context(), std::move(options), [this](ui::FileDialogResult result) {
        if (result.status == ui::FileDialogStatus::failed) {
            show_notice(ui::NoticeKind::error, "The file dialog failed", result.message);
        }
        if (result.status == ui::FileDialogStatus::chosen && !result.paths.empty()) {
            open_capture(result.paths.front());
        }
    });
}

/// Shows the folder dialog at the present output folder, then puts the chosen folder in the field.
void CapturePage::choose_output_folder() {
    ui::FileDialogOptions options;
    options.mode = ui::FileDialogMode::folder;
    options.title = "Choose the output folder";
    options.accept_label = "Use this folder";
    options.folder = path_from_utf8(output_dir_->text());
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
