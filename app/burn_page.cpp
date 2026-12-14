// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "burn_page.hpp"

#include <deckcast/base/path.hpp>
#include <deckcast/dub/image_formats.hpp>
#include <deckcast/dub/time_format.hpp>

#include <algorithm>
#include <charconv>
#include <cstdlib>
#include <iterator>
#include <utility>

namespace dc::dub::app {

namespace {

/// The columns of the track table.
enum Col : usize { kNumber, kTitle, kPerformer, kLength, kPregap, kIsrc, kFlags, kColumnCount };

/// The largest number of copies in the copies list.
constexpr int kMaxCopies = 20;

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
    return {col("#", 44, 0, true),      col("Title", 180, 1, false), col("Performer", 150, 1, false),
            col("Length", 90, 0, true), col("Pregap", 80, 0, true),  col("ISRC", 130, 0, false),
            col("Flags", 110, 0, false)};
}

/// Gives the texts of the speed list.
std::vector<std::string> speed_names() {
    std::vector<std::string> names{"Fastest"};
    for (const int x : kBurnSpeeds) {
        names.push_back(std::to_string(x) + "x");
    }
    return names;
}

/// Joins lines with line breaks.
std::string join_lines(const std::vector<std::string>& lines) {
    std::string text;
    for (const auto& line : lines) {
        text += (text.empty() ? "" : "\n") + line;
    }
    return text;
}

/// Gives the texts of the copies list.
std::vector<std::string> copies_names() {
    std::vector<std::string> names;
    for (int n = 1; n <= kMaxCopies; ++n) {
        names.push_back(n == 1 ? "1 copy" : std::to_string(n) + " copies");
    }
    return names;
}

}  // namespace

/// Gives 0xFFFF for 0, and the speed of the list times 176 kB/s for the others.
u16 burn_speed_kbps(int choice) noexcept {
    if (choice <= 0 || choice > static_cast<int>(kBurnSpeeds.size())) {
        return 0xFFFF;
    }
    return static_cast<u16>(kBurnSpeeds[static_cast<usize>(choice - 1)] * 176);
}

/// Keeps the references, makes the widgets and lists the drives.
BurnPage::BurnPage(ui::Root& root, Shell& shell, Poster post, DiscSource& source, AppSettings& settings)
    : root_(root),
      shell_(shell),
      post_(std::move(post)),
      source_(source),
      settings_(settings),
      model_(std::make_shared<ui::StringTableModel>()) {
    build();
    refresh_drives();
    update_rows();
    set_state(State::idle);
}

/// Stops a write and waits for the worker.
BurnPage::~BurnPage() {
    cancel_ = true;
    wait_for_worker();
}

/// Lays out the page from the top: header, notices, summary, tracks, notes, options, actions, progress.
void BurnPage::build() {
    auto& page = shell_.page(Page::burn_disc);
    page.set_gap(12.0f);

    auto& header = page.emplace<ui::Stack>(ui::Axis::horizontal, 10.0f);
    header.set_align(ui::Align::center);
    auto& title = header.emplace<ui::Label>("Write a disc", ui::TextRole::heading);
    title.set_flex(1);
    mode_ = &header.emplace<ui::SegmentedControl>(std::vector<std::string>{"CUE sheet", "Copy a disc"}, 0);
    mode_->set_fixed_size({240, 0});
    mode_->on_change([this](int i) { set_copy_mode(i == 1); });
    open_button_ = &header.emplace<ui::Button>("Open CUE sheet or image...");
    open_button_->on_click([this] { choose_cue(); });

    for (const auto kind :
         {ui::NoticeKind::info, ui::NoticeKind::success, ui::NoticeKind::warning, ui::NoticeKind::error}) {
        auto& n = page.emplace<ui::Notice>(kind, "");
        n.set_visible(false);
        notices_.push_back(&n);
    }

    copy_row_ = &page.emplace<ui::Stack>(ui::Axis::horizontal, 10.0f);
    copy_row_->set_align(ui::Align::center);
    copy_row_->emplace<ui::Label>("Read from", ui::TextRole::body);
    source_list_ = &copy_row_->emplace<ui::Dropdown>(std::vector<std::string>{"No CD drive"});
    source_list_->set_fixed_size({220, 0});
    copy_row_->emplace<ui::Label>("Image folder", ui::TextRole::body);
    std::error_code ec;
    temp_field_ = &copy_row_->emplace<ui::TextField>(path_to_utf8(std::filesystem::temp_directory_path(ec)), "Folder");
    temp_field_->set_flex(1);
    keep_box_ = &copy_row_->emplace<ui::CheckBox>("Keep the image", false);
    copy_row_->set_visible(false);

    summary_label_ = &page.emplace<ui::Label>("", ui::TextRole::body);
    table_ = &page.emplace<ui::Table>(track_columns(), model_, ui::SelectionMode::single);
    table_->set_flex(1);
    table_->set_grid_lines(ui::GridLines::both);
    notes_label_ = &page.emplace<ui::Label>("", ui::TextRole::caption);
    notes_label_->set_wrap(true);

    auto& options_row = page.emplace<ui::Stack>(ui::Axis::horizontal, 10.0f);
    options_row.set_align(ui::Align::center);
    drive_list_ = &options_row.emplace<ui::Dropdown>(std::vector<std::string>{"No CD drive"});
    drive_list_->set_fixed_size({220, 0});
    drive_list_->on_change([this](usize) {
        media_.reset();
        media_text_.clear();
        media_label_->set_text("Click Check disc to see the disc in the drive.");
        set_state(state_);
    });
    speed_ = &options_row.emplace<ui::Dropdown>(
        speed_names(), static_cast<usize>(std::clamp(settings_.burn_speed, 0, static_cast<int>(kBurnSpeeds.size()))));
    speed_->set_fixed_size({110, 0});
    speed_->on_change([this](usize i) { settings_.burn_speed = static_cast<int>(i); });
    copies_list_ = &options_row.emplace<ui::Dropdown>(copies_names(), 0);
    copies_list_->set_fixed_size({110, 0});
    copies_list_->on_change([this](usize i) { copies_ = static_cast<int>(i) + 1; });
    test_box_ = &options_row.emplace<ui::CheckBox>("Test write", false);
    cd_text_box_ = &options_row.emplace<ui::CheckBox>("CD-TEXT", settings_.burn_cd_text);
    cd_text_box_->on_change([this](bool on) { settings_.burn_cd_text = on; });
    verify_box_ = &options_row.emplace<ui::CheckBox>("Verify", settings_.burn_verify);
    verify_box_->on_change([this](bool on) { settings_.burn_verify = on; });
    keep_open_box_ = &options_row.emplace<ui::CheckBox>("Leave the disc open", false);
    layer_list_ =
        &options_row.emplace<ui::Dropdown>(std::vector<std::string>{"Layer break: drive", "Layer break: half"}, 0);
    layer_list_->set_fixed_size({160, 0});
    options_row.emplace<ui::Label>("Write offset", ui::TextRole::body);
    offset_field_ = &options_row.emplace<ui::TextField>(std::to_string(settings_.burn_write_offset), "Samples");
    offset_field_->set_fixed_size({80, 0});

    auto& media_row = page.emplace<ui::Stack>(ui::Axis::horizontal, 10.0f);
    media_row.set_align(ui::Align::center);
    media_label_ = &media_row.emplace<ui::Label>("Click Check disc to see the disc in the drive.", ui::TextRole::body);
    media_label_->set_flex(1);
    check_button_ = &media_row.emplace<ui::Button>("Check disc");
    check_button_->on_click([this] { check_disc(); });
    verify_button_ = &media_row.emplace<ui::Button>("Verify disc");
    verify_button_->on_click([this] { verify_disc(); });
    erase_button_ = &media_row.emplace<ui::Button>("Erase disc...");
    erase_button_->on_click([this] { ask_erase(); });
    tools_button_ = &media_row.emplace<ui::Button>("Drive tools...");
    tools_button_->on_click([this] { show_drive_tools(); });

    auto& action_row = page.emplace<ui::Stack>(ui::Axis::horizontal, 10.0f);
    action_row.set_align(ui::Align::center);
    progress_ = &action_row.emplace<ui::ProgressBar>(0.0f);
    progress_->set_flex(1);
    progress_text_ = &action_row.emplace<ui::Label>("", ui::TextRole::value);
    progress_text_->set_fixed_size({200, 0});
    log_button_ = &action_row.emplace<ui::Button>("Log...");
    log_button_->on_click([this] { show_log(); });
    when_done_list_ = &action_row.emplace<ui::Dropdown>(
        std::vector<std::string>{"When done: nothing", "When done: eject", "When done: close Dub"},
        static_cast<usize>(std::clamp(settings_.burn_when_done, 0, 2)));
    when_done_list_->set_fixed_size({200, 0});
    when_done_list_->on_change([this](usize i) { settings_.burn_when_done = static_cast<int>(i); });
    cancel_button_ = &action_row.emplace<ui::Button>("Cancel");
    cancel_button_->on_click([this] { cancel(); });
    next_button_ = &action_row.emplace<ui::Button>("Write next copy");
    next_button_->on_click([this] { next_copy(); });
    burn_button_ = &action_row.emplace<ui::Button>("Write disc", ui::ButtonKind::primary);
    burn_button_->on_click([this] { start_burn(); });
}

/// Starts a job on a new worker thread, after the previous one ended.
void BurnPage::run_worker(std::function<void()> job) {
    wait_for_worker();
    cancel_ = false;
    worker_ = std::thread(std::move(job));
}

/// Joins the worker thread.
void BurnPage::wait_for_worker() {
    if (worker_.joinable()) {
        worker_.join();
    }
}

/// Puts the drives of the source in the drive list.
void BurnPage::refresh_drives() {
    drives_ = source_.drives();
    drive_list_->set_options(drives_.empty() ? std::vector<std::string>{"No CD drive"} : drives_);
    source_list_->set_options(drives_.empty() ? std::vector<std::string>{"No CD drive"} : drives_);
    set_state(state_);
}

/// Gives the drive of the list, or an empty text when the list has no drive.
std::string BurnPage::selected_drive() const {
    const auto i = drive_list_->selected();
    return i < drives_.size() ? drives_[i] : std::string{};
}

/// Selects the entry of the copies list.
void BurnPage::set_copies(int copies) {
    copies_ = std::clamp(copies, 1, kMaxCopies);
    copies_list_->set_selected(static_cast<usize>(copies_ - 1));
}

/// Checks or clears the Verify box.
void BurnPage::set_verify(bool verify) {
    verify_box_->set_checked(verify);
    settings_.burn_verify = verify;
}

/// Checks or clears the test write box.
void BurnPage::set_test_write(bool test) {
    test_box_->set_checked(test);
}

/// Plans the sheet on the worker thread. The plan always has the CD-TEXT, so that the table shows the titles.
void BurnPage::open_cue(const std::filesystem::path& cue) {
    if (state_ != State::idle) {
        return;
    }
    session_.reset();
    auto route = burn_route(cue);
    if (route.ok() && route.value() == BurnRoute::data) {
        set_state(State::reading);
        show_notice(ui::NoticeKind::info, "", "");
        run_worker([this, cue] {
            auto image = read_data_image(cue);
            post_([this, cue, image = std::move(image)]() mutable { apply_data(cue, std::move(image)); });
        });
        return;
    }
    if (!route.ok() || route.value() == BurnRoute::image) {
        set_state(State::reading);
        show_notice(ui::NoticeKind::info, "", "");
        run_worker([this, cue, route = std::move(route)] {
            auto image = route.ok() ? read_burn_image(cue) : Result<ImageBurnInfo>(route.error());
            post_([this, image = std::move(image)]() mutable { apply_disc_image(std::move(image)); });
        });
        return;
    }
    set_state(State::reading);
    show_notice(ui::NoticeKind::info, "Checking the files",
                "Dub decodes each file of the CUE sheet one time, to find its length and errors.");
    progress_->set_progress(0.0f);
    progress_text_->set_text("Checking");
    run_worker([this, cue] {
        auto plan = read_cue_burn(
            cue, CueBurnPlanOptions{},
            [this](f64 p) {
                post_([this, p] {
                    progress_->set_progress(static_cast<f32>(p));
                    root_.context().invalidate();
                });
            },
            &cancel_);
        post_([this, cue, plan = std::move(plan)]() mutable { apply_plan(cue, std::move(plan)); });
    });
}

/// Keeps the plan and shows its tracks, or the error.
void BurnPage::apply_plan(std::filesystem::path cue, Result<CueBurnPlan> plan) {
    progress_->set_progress(0.0f);
    progress_text_->set_text("");
    written_ = 0;
    if (!plan.ok()) {
        cue_.clear();
        plan_.reset();
        update_rows();
        set_state(State::idle);
        show_notice(ui::NoticeKind::error, "Dub cannot write this CUE sheet", plan.error().message);
        return;
    }
    cue_ = std::move(cue);
    plan_ = std::move(plan).value();
    data_.reset();
    disc_.reset();
    add_log("Opened " + path_to_utf8(cue_) + ": " + std::to_string(plan_->layout.tracks.size()) + " tracks, " +
            format_sector_time(cd::layout_sectors(plan_->layout)));
    for (const auto& note : plan_->notes) {
        add_log("Note: " + note);
    }
    update_rows();
    set_state(State::idle);
    if (plan_->notes.empty()) {
        show_notice(ui::NoticeKind::info, "", "");
    } else {
        show_notice(ui::NoticeKind::warning, "Dub changes some things in this sheet",
                    "The notes below the tracks tell what.");
    }
}

/// Keeps the data image and shows it, or the error.
void BurnPage::apply_data(std::filesystem::path file, Result<DataImage> image) {
    written_ = 0;
    if (!image.ok()) {
        cue_.clear();
        plan_.reset();
        data_.reset();
        disc_.reset();
        update_rows();
        set_state(State::idle);
        show_notice(ui::NoticeKind::error, "Dub cannot write this image", image.error().message);
        return;
    }
    cue_ = std::move(file);
    plan_.reset();
    disc_.reset();
    data_ = std::move(image).value();
    add_log("Opened " + path_to_utf8(cue_) + ": " + format_size(static_cast<u64>(data_->sectors) * 2048U) +
            (data_->label.empty() ? std::string() : ", volume " + data_->label));
    update_rows();
    set_state(State::idle);
    show_notice(ui::NoticeKind::info, "", "");
}

/// Keeps the disc image and shows its tracks, or the error.
void BurnPage::apply_disc_image(Result<ImageBurnInfo> image) {
    written_ = 0;
    cue_.clear();
    plan_.reset();
    data_.reset();
    disc_.reset();
    if (!image.ok()) {
        update_rows();
        set_state(State::idle);
        show_notice(ui::NoticeKind::error, "Dub cannot write this image", image.error().message);
        return;
    }
    cue_ = image.value().file;
    disc_ = std::move(image).value();
    add_log("Opened " + path_to_utf8(cue_) + ": " + disc_->format + ", " +
            std::to_string(disc_->layout.sessions.size()) +
            (disc_->layout.sessions.size() == 1 ? " session, " : " sessions, ") +
            std::to_string(disc_->layout.tracks.size()) + (disc_->layout.tracks.size() == 1 ? " track" : " tracks"));
    for (const auto& note : disc_->notes) {
        add_log("Note: " + note);
    }
    update_rows();
    set_state(State::idle);
    if (disc_->notes.empty()) {
        show_notice(ui::NoticeKind::info, "", "");
    } else {
        show_notice(ui::NoticeKind::warning, "Dub does not write all of this image",
                    "The notes below the tracks tell what.");
    }
}

/// Forgets the sheet and the image, and keeps the files of the session.
void BurnPage::open_session(DataBuildSettings build) {
    if (state_ != State::idle) {
        return;
    }
    if (copy_mode_) {
        set_copy_mode(false);
    }
    cue_.clear();
    plan_.reset();
    data_.reset();
    disc_.reset();
    written_ = 0;
    add_log("New session from Create \u203a Data disc: " + std::to_string(build.sources.size()) +
            (build.sources.size() == 1 ? " item" : " items"));
    session_ = std::move(build);
    update_rows();
    set_state(State::idle);
    show_notice(ui::NoticeKind::info, "Add a session to a disc",
                "Put the disc that you left open in the drive, then click Burn. The new session keeps the files of the "
                "earlier sessions.");
}

/// Selects the layer break of a data image.
void BurnPage::set_layer_break_half(bool half) {
    layer_list_->set_selected(half ? 1 : 0);
}

/// Checks or clears the box "Leave the disc open".
void BurnPage::set_keep_open(bool keep) {
    keep_open_box_->set_checked(keep);
}

/// Tells if a write can start: a plan, a data image (or the copy mode) and a drive.
bool BurnPage::can_burn() const noexcept {
    return state_ == State::idle &&
           (plan_.has_value() || data_.has_value() || disc_.has_value() || session_.has_value() || copy_mode_) &&
           !drives_.empty();
}

/// Switches the mode and forgets the sheet or the image of the other mode.
void BurnPage::set_copy_mode(bool copy) {
    if (state_ != State::idle) {
        mode_->set_selected(copy_mode_ ? 1 : 0);
        return;
    }
    if (copy != copy_mode_) {
        copy_mode_ = copy;
        mode_->set_selected(copy ? 1 : 0);
        cue_.clear();
        plan_.reset();
        image_.reset();
        data_.reset();
        disc_.reset();
        session_.reset();
        written_ = 0;
        update_rows();
        show_notice(ui::NoticeKind::info, "", "");
    }
    copy_row_->set_visible(copy_mode_);
    set_state(state_);
}

/// Selects the drive that reads the original.
void BurnPage::set_copy_source(usize index) {
    if (index < drives_.size()) {
        source_list_->set_selected(index);
    }
}

/// Sets the image folder and the keep box.
void BurnPage::set_copy_folder(const std::filesystem::path& folder, bool keep_image) {
    temp_field_->set_text(path_to_utf8(folder));
    keep_box_->set_checked(keep_image);
}

/// Gives the drive of the Read from list.
std::string BurnPage::source_drive() const {
    const auto i = source_list_->selected();
    return i < drives_.size() ? drives_[i] : std::string{};
}

/// Reads the original to an image in the folder on the worker thread.
void BurnPage::start_copy() {
    CopySettings settings;
    settings.temp_dir = path_from_utf8(temp_field_->text());
    settings.rip.read_offset = settings_.read_offset;
    settings.cd_text = cd_text_box_->checked();
    image_.reset();
    cue_.clear();
    plan_.reset();
    update_rows();
    set_state(State::copying);
    show_notice(ui::NoticeKind::info, "Reading the original",
                "Dub reads each sector until two reads agree, and writes the image to " + temp_field_->text() + ".");
    progress_->set_progress(0.0f);
    progress_text_->set_text("Reading the original");
    shell_.set_job("Copy CD", "Reading the original", 0.0f);
    auto progress = [this](f64 p) {
        post_([this, p] {
            if (state_ != State::copying) {
                return;
            }
            progress_->set_progress(static_cast<f32>(p));
            shell_.set_job("Copy CD", "Reading the original", static_cast<f32>(p));
            root_.context().invalidate();
        });
    };
    run_worker([this, drive = source_drive(), settings, progress] {
        auto image = source_.read_copy(drive, settings, progress, &cancel_);
        post_([this, image = std::move(image)]() mutable { apply_image(std::move(image)); });
    });
}

/// Shows the tracks of the image, then writes or waits for a blank disc.
void BurnPage::apply_image(Result<CopyImage> image) {
    shell_.set_job("", "", 0.0f);
    progress_text_->set_text("");
    progress_->set_progress(0.0f);
    if (!image.ok()) {
        set_state(State::idle);
        const bool cancelled = cancel_ && image.error().code == ErrorCode::conflict;
        show_notice(cancelled ? ui::NoticeKind::warning : ui::NoticeKind::error,
                    cancelled ? "The copy was cancelled" : "The original could not be read", image.error().message);
        return;
    }
    image_ = std::move(image).value();
    cue_ = image_->cue;
    CueBurnPlan plan;
    plan.layout = image_->layout;
    usize suspicious = 0;
    for (const auto& t : image_->rip.tracks) {
        suspicious += t.suspicious.size();
    }
    if (suspicious > 0) {
        plan.notes.push_back("The read has " + std::to_string(suspicious) +
                             " suspicious sectors: the copies can have clicks where the original is damaged.");
    }
    plan_ = std::move(plan);
    update_rows();
    copy_ = 0;
    if (source_drive() == selected_drive()) {
        (void)source_.eject(selected_drive());
        set_state(State::waiting);
        show_notice(ui::NoticeKind::info, "The original is in the image",
                    "Put a blank disc in " + selected_drive() + ", then click Write next copy. Cancel stops the copy.");
        return;
    }
    copy_ = 1;
    burn_one();
}

/// Removes the image files, unless the user keeps them.
void BurnPage::finish_copy() {
    if (!copy_mode_ || !image_) {
        return;
    }
    if (!keep_box_->checked()) {
        remove_copy_image(*image_);
        image_.reset();
        cue_.clear();
    }
    set_state(state_);
}

/// Reads the controls into the settings of one copy.
Result<BurnSettings> BurnPage::burn_settings() const {
    BurnSettings settings;
    settings.write_kbps = burn_speed_kbps(static_cast<int>(speed_->selected()));
    settings.test_write = test_box_->checked();
    settings.plan.cd_text = cd_text_box_->checked();
    settings.verify = verify_box_->checked();
    settings.verify_with.read_offset = settings_.read_offset;
    const std::string& text = offset_field_->text();
    int offset = 0;
    const auto* end = text.data() + text.size();
    const auto [ptr, ec] = std::from_chars(text.data(), end, offset);
    if (text.empty() || ec != std::errc{} || ptr != end || offset < -cd::max_write_offset ||
        offset > cd::max_write_offset) {
        return fail(ErrorCode::invalid_argument, "The write offset must be a number of samples from -5880 to 5880");
    }
    settings.write_offset = offset;
    return settings;
}

/// Checks the settings and writes the first copy.
void BurnPage::start_burn() {
    if (!can_burn()) {
        return;
    }
    auto settings = burn_settings();
    if (!settings.ok()) {
        show_notice(ui::NoticeKind::warning, "Check the write offset", settings.error().message);
        return;
    }
    settings_.burn_write_offset = settings.value().write_offset;
    written_ = 0;
    if (copy_mode_) {
        start_copy();
        return;
    }
    copy_ = 1;
    burn_one();
}

/// Writes the next copy after the wait.
void BurnPage::next_copy() {
    if (state_ != State::waiting) {
        return;
    }
    ++copy_;
    burn_one();
}

/// Writes copy copy_ of copies_ on the worker thread.
void BurnPage::burn_one() {
    if (session_) {
        burn_session();
        return;
    }
    if (data_) {
        burn_data_one();
        return;
    }
    if (disc_) {
        burn_image_one();
        return;
    }
    auto settings = burn_settings();
    if (!settings.ok()) {
        show_notice(ui::NoticeKind::warning, "Check the write offset", settings.error().message);
        return;
    }
    const std::string verb = settings.value().test_write ? "Simulating" : "Writing";
    const std::string what =
        copies_ > 1 ? verb + " copy " + std::to_string(copy_) + " of " + std::to_string(copies_) : verb;
    set_state(State::writing);
    show_notice(ui::NoticeKind::info, "", "");
    add_log(what + " in " + selected_drive() + " at " + speed_->options()[speed_->selected()] + ", write offset " +
            std::to_string(settings.value().write_offset));
    progress_->set_progress(0.0f);
    progress_text_->set_text(what);
    shell_.set_job("Audio CD", what, 0.0f);
    auto progress = [this, what](f64 p) {
        post_([this, what, p] {
            if (state_ != State::writing) {
                return;
            }
            progress_->set_progress(static_cast<f32>(p));
            shell_.set_job("Audio CD", what, static_cast<f32>(p));
            root_.context().invalidate();
        });
    };
    run_worker([this, drive = selected_drive(), cue = cue_, settings = settings.value(), progress] {
        auto report = source_.burn(drive, cue, settings, progress, &cancel_);
        post_([this, report = std::move(report)]() mutable { apply_burn(std::move(report)); });
    });
}

/// Shows the result of one copy. After a good copy that is not the last, it opens the tray and waits.
void BurnPage::apply_burn(Result<BurnReport> report) {
    shell_.set_job("", "", 0.0f);
    progress_text_->set_text("");
    if (!report.ok()) {
        set_state(State::idle);
        progress_->set_progress(0.0f);
        const bool cancelled = cancel_ && report.error().code == ErrorCode::conflict;
        show_notice(cancelled ? ui::NoticeKind::warning : ui::NoticeKind::error,
                    cancelled ? "The write was cancelled" : "The disc could not be written",
                    report.error().message +
                        (written_ > 0 ? ". " + std::to_string(written_) + " copies were written before." : ""));
        finish_copy();
        return;
    }
    ++written_;
    progress_->set_progress(1.0f);
    const auto& r = report.value();
    const bool test = test_box_->checked();
    if (!r.verified.empty()) {
        const std::string what = copies_ > 1 ? "Copy " + std::to_string(copy_) : "The disc";
        if (!r.verified.back().ok()) {
            show_verify(r.verified.back(), what);
            set_state(copy_ < copies_ ? State::waiting : State::idle);
            if (copy_ < copies_) {
                (void)source_.eject(selected_drive());
            } else {
                finish_copy();
            }
            return;
        }
        verify_lines_ = verify_log(r.verified.back());
        notes_label_->set_text(join_lines(verify_lines_));
        for (const auto& line : verify_lines_) {
            add_log(line);
        }
    }
    if (copy_ < copies_) {
        (void)source_.eject(selected_drive());
        set_state(State::waiting);
        show_notice(ui::NoticeKind::info,
                    "Copy " + std::to_string(copy_) + " of " + std::to_string(copies_) + " is done",
                    "Put a blank disc in the drive, then click Write next copy. Cancel stops the copies.");
        return;
    }
    set_state(State::idle);
    progress_text_->set_text("Done");
    finish_copy();
    if (media_) {
        check_disc();
    }
    show_notice(
        ui::NoticeKind::success,
        std::string(test ? "Simulated " : "Wrote ") + std::to_string(written_) + (written_ == 1 ? " disc" : " discs"),
        std::to_string(r.tracks) + " tracks, " + format_sector_time(r.sectors) + (r.cd_text ? ", with CD-TEXT" : "") +
            (r.cdg ? ", with CD+G graphics." : ".") + (r.verified.empty() ? "" : " The verify found no difference.") +
            (test ? " The disc is still blank: a test write leaves it as it was." : ""));
    when_done();
}

/// Writes one copy of the data image on the worker thread.
void BurnPage::burn_data_one() {
    DataBurnSettings settings;
    settings.write_kbps = burn_speed_kbps(static_cast<int>(speed_->selected()));
    settings.test_write = test_box_->checked();
    settings.verify = verify_box_->checked();
    settings.keep_appendable = keep_open_box_->checked();
    settings.layer_break = layer_list_->selected() == 1 ? kBalancedLayerBreak : 0;
    const std::string verb = settings.test_write ? "Simulating" : "Writing";
    const std::string what =
        copies_ > 1 ? verb + " copy " + std::to_string(copy_) + " of " + std::to_string(copies_) : verb;
    set_state(State::writing);
    show_notice(ui::NoticeKind::info, "", "");
    add_log(what + " " + path_to_utf8(cue_.filename()) + " in " + selected_drive() +
            (settings.keep_appendable ? ", the disc stays open" : ""));
    progress_->set_progress(0.0f);
    progress_text_->set_text(what);
    shell_.set_job("Data disc", what, 0.0f);
    auto progress = [this, what](f64 p) {
        post_([this, what, p] {
            if (state_ != State::writing) {
                return;
            }
            progress_->set_progress(static_cast<f32>(p));
            shell_.set_job("Data disc", what, static_cast<f32>(p));
            root_.context().invalidate();
        });
    };
    run_worker([this, drive = selected_drive(), file = cue_, settings, progress] {
        auto result = source_.burn_data(drive, file, settings, progress, &cancel_);
        post_([this, result = std::move(result)]() mutable { apply_data_burn(std::move(result)); });
    });
}

/// Writes one copy of the disc image on the worker thread.
void BurnPage::burn_image_one() {
    ImageBurnSettings settings;
    settings.write_kbps = burn_speed_kbps(static_cast<int>(speed_->selected()));
    settings.test_write = test_box_->checked();
    settings.verify = verify_box_->checked();
    settings.keep_open = keep_open_box_->checked();
    const std::string verb = settings.test_write ? "Simulating" : "Writing";
    const std::string what =
        copies_ > 1 ? verb + " copy " + std::to_string(copy_) + " of " + std::to_string(copies_) : verb;
    set_state(State::writing);
    show_notice(ui::NoticeKind::info, "", "");
    add_log(what + " " + path_to_utf8(cue_.filename()) + " in " + selected_drive() +
            (settings.keep_open ? ", the disc stays open" : ""));
    progress_->set_progress(0.0f);
    progress_text_->set_text(what);
    shell_.set_job("Disc image", what, 0.0f);
    auto progress = [this, what](f64 p) {
        post_([this, what, p] {
            if (state_ != State::writing) {
                return;
            }
            progress_->set_progress(static_cast<f32>(p));
            shell_.set_job("Disc image", what, static_cast<f32>(p));
            root_.context().invalidate();
        });
    };
    run_worker([this, drive = selected_drive(), file = cue_, settings, progress] {
        auto result = source_.burn_disc_image(drive, file, settings, progress, &cancel_);
        post_([this, result = std::move(result)]() mutable { apply_image_burn(std::move(result)); });
    });
}

/// Writes the new session: one disc, with the settings of the page.
void BurnPage::burn_session() {
    DataBurnSettings settings;
    settings.write_kbps = burn_speed_kbps(static_cast<int>(speed_->selected()));
    settings.test_write = test_box_->checked();
    settings.verify = verify_box_->checked();
    settings.keep_appendable = keep_open_box_->checked();
    copies_ = 1;
    const std::string what = settings.test_write ? "Simulating the new session" : "Writing the new session";
    set_state(State::writing);
    show_notice(ui::NoticeKind::info, "", "");
    add_log(what + " in " + selected_drive() + (settings.keep_appendable ? ", the disc stays open" : ""));
    progress_->set_progress(0.0f);
    progress_text_->set_text(what);
    shell_.set_job("Data disc", what, 0.0f);
    auto progress = [this, what](f64 p) {
        post_([this, what, p] {
            if (state_ != State::writing) {
                return;
            }
            progress_->set_progress(static_cast<f32>(p));
            shell_.set_job("Data disc", what, static_cast<f32>(p));
            root_.context().invalidate();
        });
    };
    run_worker([this, drive = selected_drive(), build = *session_, settings, progress] {
        auto result = source_.append_data(drive, build, settings, progress, &cancel_);
        post_([this, result = std::move(result)]() mutable { apply_session(std::move(result)); });
    });
}

/// Shows the session and its files, or the error.
void BurnPage::apply_session(Result<SessionAppend> result) {
    shell_.set_job("", "", 0.0f);
    progress_text_->set_text("");
    set_state(State::idle);
    if (!result.ok()) {
        progress_->set_progress(0.0f);
        const bool cancelled = cancel_ && result.error().code == ErrorCode::conflict;
        show_notice(cancelled ? ui::NoticeKind::warning : ui::NoticeKind::error,
                    cancelled ? "The write was cancelled" : "The session could not be added", result.error().message);
        return;
    }
    progress_->set_progress(1.0f);
    progress_text_->set_text("Done");
    last_session_ = std::move(result).value();
    const auto& r = *last_session_;
    const bool test = test_box_->checked();
    const std::string files = std::to_string(r.build.files - r.build.kept_files) + " new files, " +
                              std::to_string(r.build.kept_files) + " kept, " + std::to_string(r.build.replaced) +
                              " replaced";
    add_log("Session " + std::to_string(r.target.sessions + 1) + " at sector " + std::to_string(r.build.session_start) +
            ": " + files);
    std::string verified;
    if (!r.burn.verified.empty()) {
        verify_lines_ = {describe_data_verify(r.burn.verified.back())};
        notes_label_->set_text(join_lines(verify_lines_));
        add_log(verify_lines_.front());
        if (!r.burn.verified.back().ok()) {
            show_notice(ui::NoticeKind::warning, "The session is not the same as the image",
                        verify_lines_.front() + ". The log is below.");
            return;
        }
        verified = " The verify found no difference.";
    }
    if (media_) {
        check_disc();
    }
    show_notice(ui::NoticeKind::success,
                std::string(test ? "Simulated session " : "Added session ") + std::to_string(r.target.sessions + 1),
                "Volume " + r.build.label + ": " + files + "." + verified);
    when_done();
}

/// Opens the tray and waits for the next blank disc, or ends the job.
bool BurnPage::wait_or_finish() {
    if (copy_ < copies_) {
        (void)source_.eject(selected_drive());
        set_state(State::waiting);
        return true;
    }
    set_state(State::idle);
    return false;
}

/// Shows the result of one copy of the data image.
void BurnPage::apply_data_burn(Result<DataBurnResult> result) {
    shell_.set_job("", "", 0.0f);
    progress_text_->set_text("");
    if (!result.ok()) {
        set_state(State::idle);
        progress_->set_progress(0.0f);
        const bool cancelled = cancel_ && result.error().code == ErrorCode::conflict;
        show_notice(cancelled ? ui::NoticeKind::warning : ui::NoticeKind::error,
                    cancelled ? "The write was cancelled" : "The disc could not be written",
                    result.error().message +
                        (written_ > 0 ? ". " + std::to_string(written_) + " copies were written before." : ""));
        return;
    }
    ++written_;
    progress_->set_progress(1.0f);
    const auto& r = result.value();
    const bool test = test_box_->checked();
    const std::string disc = r.discs.empty() ? std::string() : describe_data_disc(r.discs.back(), test);
    add_log(disc);
    std::string verified;
    if (!r.verified.empty()) {
        verify_lines_ = {describe_data_verify(r.verified.back()), "Image MD5: " + r.verified.back().image_md5,
                         "Disc MD5: " + r.verified.back().disc_md5};
        notes_label_->set_text(join_lines(verify_lines_));
        for (const auto& line : verify_lines_) {
            add_log(line);
        }
        if (!r.verified.back().ok()) {
            const std::string what = copies_ > 1 ? "Copy " + std::to_string(copy_) : "The disc";
            show_notice(ui::NoticeKind::warning, what + " is not the same as the image",
                        verify_lines_.front() + ". The log is below.");
            (void)wait_or_finish();
            return;
        }
        verified = " The verify found no difference.";
    }
    if (wait_or_finish()) {
        show_notice(ui::NoticeKind::info,
                    "Copy " + std::to_string(copy_) + " of " + std::to_string(copies_) + " is done",
                    "Put a blank disc in the drive, then click Write next copy. Cancel stops the copies.");
        return;
    }
    progress_text_->set_text("Done");
    if (media_) {
        check_disc();
    }
    show_notice(
        ui::NoticeKind::success,
        std::string(test ? "Simulated " : "Wrote ") + std::to_string(written_) + (written_ == 1 ? " disc" : " discs"),
        disc + "." + verified + (test ? " The disc is still blank: a test write leaves it as it was." : ""));
    when_done();
}

/// Shows the result of one copy of the disc image.
void BurnPage::apply_image_burn(Result<ImageBurnReport> result) {
    shell_.set_job("", "", 0.0f);
    progress_text_->set_text("");
    if (!result.ok()) {
        set_state(State::idle);
        progress_->set_progress(0.0f);
        const bool cancelled = cancel_ && result.error().code == ErrorCode::conflict;
        show_notice(cancelled ? ui::NoticeKind::warning : ui::NoticeKind::error,
                    cancelled ? "The write was cancelled" : "The disc could not be written",
                    result.error().message +
                        (written_ > 0 ? ". " + std::to_string(written_) + " copies were written before." : ""));
        return;
    }
    ++written_;
    progress_->set_progress(1.0f);
    const auto& r = result.value();
    const bool test = test_box_->checked();
    add_log(describe_image_burn(r, 1, test));
    std::string verified;
    if (!r.verified.empty()) {
        verify_lines_ = {describe_data_verify(r.verified.back()), "Image MD5: " + r.verified.back().image_md5,
                         "Disc MD5: " + r.verified.back().disc_md5};
        notes_label_->set_text(join_lines(verify_lines_));
        for (const auto& line : verify_lines_) {
            add_log(line);
        }
        if (!r.verified.back().ok()) {
            const std::string what = copies_ > 1 ? "Copy " + std::to_string(copy_) : "The disc";
            show_notice(ui::NoticeKind::warning, what + " is not the same as the image",
                        verify_lines_.front() + ". The log is below.");
            (void)wait_or_finish();
            return;
        }
        verified = " The verify of the data tracks found no difference.";
    }
    if (wait_or_finish()) {
        show_notice(ui::NoticeKind::info,
                    "Copy " + std::to_string(copy_) + " of " + std::to_string(copies_) + " is done",
                    "Put a blank disc in the drive, then click Write next copy. Cancel stops the copies.");
        return;
    }
    progress_text_->set_text("Done");
    if (media_) {
        check_disc();
    }
    show_notice(
        ui::NoticeKind::success,
        std::string(test ? "Simulated " : "Wrote ") + std::to_string(written_) + (written_ == 1 ? " disc" : " discs"),
        r.format + ", " + std::to_string(r.sessions) + (r.sessions == 1 ? " session, " : " sessions, ") +
            std::to_string(r.tracks) + (r.tracks == 1 ? " track, " : " tracks, ") +
            format_sector_time(r.sectors + 150) + "." + verified +
            (test ? " The disc is still blank: a test write leaves it as it was." : ""));
    when_done();
}

/// Compares the disc with the sheet on the worker thread.
void BurnPage::verify_disc() {
    if (state_ != State::idle || drives_.empty() || !plan_ || cue_.empty()) {
        return;
    }
    set_state(State::verifying);
    show_notice(ui::NoticeKind::info, "", "");
    progress_->set_progress(0.0f);
    progress_text_->set_text("Verifying");
    shell_.set_job("Verify", "Verifying the disc", 0.0f);
    VerifySettings settings;
    settings.read_offset = settings_.read_offset;
    auto progress = [this](f64 p) {
        post_([this, p] {
            if (state_ != State::verifying) {
                return;
            }
            progress_->set_progress(static_cast<f32>(p));
            shell_.set_job("Verify", "Verifying the disc", static_cast<f32>(p));
            root_.context().invalidate();
        });
    };
    run_worker([this, drive = selected_drive(), cue = cue_, settings, progress] {
        auto result = source_.verify(drive, cue, settings, progress, &cancel_);
        post_([this, result = std::move(result)]() mutable {
            shell_.set_job("", "", 0.0f);
            progress_text_->set_text("");
            set_state(State::idle);
            if (!result.ok()) {
                progress_->set_progress(0.0f);
                const bool cancelled = cancel_ && result.error().code == ErrorCode::conflict;
                show_notice(cancelled ? ui::NoticeKind::warning : ui::NoticeKind::error,
                            cancelled ? "The verify was cancelled" : "The disc could not be verified",
                            result.error().message);
                return;
            }
            progress_->set_progress(1.0f);
            show_verify(result.value(), "The disc");
        });
    });
}

/// Shows the result of a verification and keeps its log lines.
void BurnPage::show_verify(const DiscVerify& result, const std::string& what) {
    verify_lines_ = verify_log(result);
    for (const auto& line : verify_lines_) {
        add_log(line);
    }
    notes_label_->set_text(join_lines(verify_lines_));
    if (result.ok()) {
        show_notice(ui::NoticeKind::success, what + " is the same as the image",
                    "MD5 " + result.image_md5 + ". The log is below the tracks.");
    } else {
        show_notice(ui::NoticeKind::warning, what + " is not the same as the image",
                    verify_lines_.front() + ". The log is below the tracks.");
    }
}

/// Keeps the choice of the When done list.
void BurnPage::set_when_done(int choice) {
    const int clamped = std::clamp(choice, 0, 2);
    when_done_list_->set_selected(static_cast<usize>(clamped));
    settings_.burn_when_done = clamped;
}

/// Opens the tray or closes Dub after the last disc, as the When done list says.
void BurnPage::when_done() {
    switch (when_done_list_->selected()) {
        case 1:
            add_log("When done: the tray opens");
            (void)source_.eject(selected_drive());
            break;
        case 2:
            add_log("When done: Dub closes");
            if (close_) {
                close_();
            }
            break;
        default: break;
    }
}

/// Adds a line to the log, and keeps the last 2000 lines.
void BurnPage::add_log(std::string line) {
    constexpr usize kMaxLines = 2000;
    if (log_.size() >= kMaxLines) {
        log_.erase(log_.begin());
    }
    log_.push_back(std::move(line));
}

/// Shows the log in a read-only text area, with Copy and Close buttons.
void BurnPage::show_log() {
    auto dialog = std::make_unique<ui::Dialog>("Log of Burn › Disc or floppy", 760.0F);
    const std::string text = log_.empty() ? std::string("No job yet.") : join_lines(log_);
    auto& area = dialog->set_body(std::make_unique<ui::TextArea>(text));
    area.set_read_only(true);
    area.set_rows(18);
    dialog->add_button("Copy", [this, text] { root_.context().set_clipboard_text(text); });
    dialog->add_button("Close", {}, ui::DialogButton::accept);
    ui::Dialog::show(root_.context(), std::move(dialog));
}

/// Reads the disc state on the worker thread.
void BurnPage::check_disc() {
    if (state_ != State::idle || drives_.empty()) {
        return;
    }
    set_state(State::checking);
    media_label_->set_text("Checking the disc...");
    run_worker([this, drive = selected_drive()] {
        auto state = source_.media_state(drive);
        post_([this, state = std::move(state)]() mutable { apply_media(std::move(state)); });
    });
}

/// Keeps the state and shows its line, or the error of the drive.
void BurnPage::apply_media(Result<MediaState> state) {
    if (state_ == State::checking) {
        set_state(State::idle);
    }
    if (!state.ok()) {
        media_.reset();
        media_text_ = "No writable disc: " + state.error().message;
    } else {
        media_ = std::move(state).value();
        media_text_ = describe_media(*media_);
    }
    media_label_->set_text(media_text_);
    add_log("Disc: " + media_text_);
    set_state(state_);
}

/// Shows the question with the two kinds of erasure.
void BurnPage::ask_erase() {
    if (state_ != State::idle || drives_.empty()) {
        return;
    }
    auto dialog = std::make_unique<ui::Dialog>("Erase the disc?", 520.0F);
    auto& text = dialog->set_body(std::make_unique<ui::Label>(
        "All data on the CD-RW in " + selected_drive() +
            " is lost. A quick erasure takes about a minute. A full erasure takes as long as a write.",
        ui::TextRole::body));
    text.set_wrap(true);
    dialog->add_button("Cancel", {}, ui::DialogButton::cancel);
    dialog->add_button("Erase all of the disc", [this] { erase(true); });
    dialog->add_button("Erase quickly", [this] { erase(false); }, ui::DialogButton::accept);
    ui::Dialog::show(root_.context(), std::move(dialog));
}

/// Shows the list of the tools, the value field, and Run. Run asks first for a tool that cannot be undone.
void BurnPage::show_drive_tools() {
    if (state_ != State::idle || drives_.empty()) {
        return;
    }
    auto dialog = std::make_unique<ui::Dialog>("Drive tools: " + selected_drive(), 560.0F);
    auto& body = dialog->set_body(std::make_unique<ui::Stack>(ui::Axis::vertical, 8.0f));
    std::vector<std::string> names;
    for (const DriveTool tool : kDriveTools) {
        names.emplace_back(drive_tool_label(tool));
    }
    auto& list = body.emplace<ui::Dropdown>(names, 0);
    auto& row = body.emplace<ui::Stack>(ui::Axis::horizontal, 10.0f);
    row.set_align(ui::Align::center);
    row.emplace<ui::Label>("Value", ui::TextRole::body).set_fixed_size({80, 0});
    auto& value = row.emplace<ui::TextField>("", "Track, speed, region or LBA");
    value.set_flex(1);
    auto& note = body.emplace<ui::Label>(
        "Close the disc, Change the DVD region and the formats cannot be undone. Dub asks before them.",
        ui::TextRole::caption);
    note.set_wrap(true);
    dialog->add_button("Close", {}, ui::DialogButton::cancel);
    dialog->add_checked_button(
        "Run",
        [this, &list, &value] {
            DriveToolRequest request;
            request.tool = kDriveTools[std::min(list.selected(), std::size(kDriveTools) - 1)];
            if (drive_tool_has_value(request.tool)) {
                char* end = nullptr;
                const std::string text = value.text();
                request.value = std::strtoll(text.c_str(), &end, 10);
                if (text.empty() || end == nullptr || *end != '\0') {
                    show_notice(ui::NoticeKind::error, "The tool needs a value",
                                std::string(drive_tool_label(request.tool)) + ": type a number in Value.");
                    return false;
                }
            }
            if (auto checked = check_drive_tool(request); !checked.ok()) {
                show_notice(ui::NoticeKind::error, "The value is not correct", checked.error().message);
                return false;
            }
            post_([this, request] { ask_drive_tool(request); });
            return true;
        },
        ui::DialogButton::accept);
    ui::Dialog::show(root_.context(), std::move(dialog));
}

/// Runs a tool at once, or asks first for a tool that cannot be undone.
void BurnPage::ask_drive_tool(DriveToolRequest request) {
    if (!drive_tool_is_permanent(request.tool)) {
        run_drive_tool(request);
        return;
    }
    const bool region = request.tool == DriveTool::set_region;
    auto dialog = std::make_unique<ui::Dialog>(std::string(drive_tool_label(request.tool)) + "?", 520.0F);
    auto& body = dialog->set_body(std::make_unique<ui::Stack>(ui::Axis::vertical, 8.0f));
    auto& text = body.emplace<ui::Label>(
        region
            ? "The drive allows only a few region changes. After the last one, the region of " + selected_drive() +
                  " stays for ever. Type the new region (" + std::to_string(request.value) + ") again to change it."
            : "This cannot be undone. " + std::string(drive_tool_label(request.tool)) + " in " + selected_drive() + "?",
        ui::TextRole::body);
    text.set_wrap(true);
    ui::TextField* typed = region ? &body.emplace<ui::TextField>("", "Region") : nullptr;
    dialog->add_button("Cancel", {}, ui::DialogButton::cancel);
    dialog->add_checked_button(
        region ? "Change the region" : std::string(drive_tool_label(request.tool)),
        [this, request, typed] {
            if (typed != nullptr && typed->text() != std::to_string(request.value)) {
                show_notice(ui::NoticeKind::error, "The region was not changed",
                            "Type the same region again to change it.");
                return false;
            }
            post_([this, request] { run_drive_tool(request); });
            return true;
        },
        ui::DialogButton::accept);
    ui::Dialog::show(root_.context(), std::move(dialog));
}

/// Runs the tool on the worker thread, then shows the lines in a dialog and reads the disc state again.
void BurnPage::run_drive_tool(DriveToolRequest request) {
    if (state_ != State::idle || drives_.empty()) {
        return;
    }
    set_state(State::checking);
    const std::string label(drive_tool_label(request.tool));
    progress_text_->set_text(label);
    add_log("Drive tool: " + label + (drive_tool_has_value(request.tool) ? " " + std::to_string(request.value) : ""));
    run_worker([this, drive = selected_drive(), request, label] {
        auto lines = source_.drive_tool(drive, request);
        auto state = source_.media_state(drive);
        post_([this, lines = std::move(lines), state = std::move(state), label]() mutable {
            progress_text_->set_text("");
            if (!lines.ok()) {
                tool_lines_ = {label + ": " + lines.error().message};
                show_notice(ui::NoticeKind::error, label + " did not work", lines.error().message);
            } else {
                tool_lines_ = std::move(lines).value();
                show_notice(ui::NoticeKind::info, "", "");
                auto dialog = std::make_unique<ui::Dialog>(label, 760.0F);
                const std::string text = join_lines(tool_lines_);
                auto& area = dialog->set_body(std::make_unique<ui::TextArea>(text));
                area.set_read_only(true);
                area.set_rows(std::clamp(static_cast<int>(tool_lines_.size()), 3, 20));
                dialog->add_button("Copy", [this, text] { root_.context().set_clipboard_text(text); });
                dialog->add_button("Close", {}, ui::DialogButton::accept);
                ui::Dialog::show(root_.context(), std::move(dialog));
            }
            for (const auto& line : tool_lines_) {
                add_log("  " + line);
            }
            apply_media(std::move(state));
        });
    });
}

/// Erases on the worker thread, then reads the state again.
void BurnPage::erase(bool full) {
    if (state_ != State::idle || drives_.empty()) {
        return;
    }
    set_state(State::erasing);
    show_notice(ui::NoticeKind::info, "", "");
    const std::string what = full ? "Erasing the whole disc" : "Erasing the table of contents";
    progress_text_->set_text("Erasing");
    shell_.set_job("Erase", what, 0.0f);
    run_worker([this, drive = selected_drive(), full] {
        auto erased = source_.erase(drive, full);
        auto state = source_.media_state(drive);
        post_([this, erased = std::move(erased), state = std::move(state)]() mutable {
            shell_.set_job("", "", 0.0f);
            progress_text_->set_text("");
            set_state(State::idle);
            if (!erased.ok()) {
                show_notice(ui::NoticeKind::error, "The disc could not be erased", erased.error().message);
            } else {
                show_notice(ui::NoticeKind::success, "The disc is blank", "You can write it now.");
            }
            apply_media(std::move(state));
        });
    });
}

/// Stops the wait for the next copy, or asks the worker to stop.
void BurnPage::cancel() {
    if (state_ == State::waiting) {
        set_state(State::idle);
        progress_text_->set_text("");
        show_notice(ui::NoticeKind::warning, "The copies were stopped",
                    std::to_string(written_) + " of " + std::to_string(copies_) + " discs were written.");
        finish_copy();
    } else if (state_ == State::writing || state_ == State::reading || state_ == State::verifying ||
               state_ == State::copying) {
        cancel_ = true;
        progress_text_->set_text("Cancelling...");
    }
}

/// Makes one row for each track, the summary line and the notes.
void BurnPage::update_rows() {
    const usize old_count = model_->row_count();
    std::vector<std::vector<std::string>> rows;
    if (plan_) {
        const auto& layout = plan_->layout;
        for (usize i = 0; i < layout.tracks.size(); ++i) {
            const auto& t = layout.tracks[i];
            std::vector<std::string> row(kColumnCount);
            row[kNumber] = std::to_string(i + 1);
            if (layout.cd_text && !layout.cd_text->blocks.empty() && i < layout.cd_text->blocks[0].tracks.size()) {
                row[kTitle] = layout.cd_text->blocks[0].tracks[i].title;
                row[kPerformer] = layout.cd_text->blocks[0].tracks[i].performer;
            }
            row[kLength] = format_sector_time(t.sectors);
            row[kPregap] = i == 0 ? format_sector_time(150) : format_sector_time(t.pregap);
            row[kIsrc] = t.isrc;
            std::string flags;
            if (t.pre_emphasis) {
                flags += "PRE ";
            }
            if (t.copy_permitted) {
                flags += "DCP ";
            }
            if (!t.indexes.empty()) {
                flags += std::to_string(t.indexes.size() + 1) + " indexes";
            }
            row[kFlags] = flags;
            rows.push_back(std::move(row));
        }
    }
    if (disc_) {
        const auto& layout = disc_->layout;
        for (const auto& t : layout.tracks) {
            std::vector<std::string> row(kColumnCount);
            row[kNumber] = std::to_string(t.number);
            row[kTitle] = burn_track_mode(t, layout) +
                          (layout.sessions.size() > 1 ? ", session " + std::to_string(t.session) : std::string());
            row[kLength] = format_sector_time(t.end - t.start);
            row[kPregap] = format_sector_time(t.start - t.pregap);
            row[kIsrc] = t.isrc;
            std::string flags;
            if ((t.control & fs::kControlPreEmphasis) != 0 && t.mode == fs::TrackMode::audio) {
                flags += "PRE ";
            }
            if ((t.control & fs::kControlCopy) != 0) {
                flags += "DCP ";
            }
            if (!t.indexes.empty()) {
                flags += std::to_string(t.indexes.size() + 1) + " indexes";
            }
            row[kFlags] = flags;
            rows.push_back(std::move(row));
        }
    }
    model_->set_rows(std::move(rows));
    if (model_->row_count() != old_count) {
        table_->rows_changed(root_.context());
    }
    if (data_) {
        summary_label_->set_text(path_to_utf8(cue_.filename()) + ": " +
                                 (data_->iso9660
                                      ? "ISO 9660 volume " + (data_->label.empty() ? "" : data_->label + ", ")
                                      : std::string("data image, ")) +
                                 format_size(static_cast<u64>(data_->sectors) * 2048U) + " (" +
                                 std::to_string(data_->sectors) + " sectors)");
        notes_label_->set_text(
            "Dub writes the image as one data track. The disc in the drive gives the write: track at once on a CD, at "
            "once or incremental on a DVD-R, a closed or open session on DVD+R and BD-R, and a write from the start "
            "on DVD+RW, DVD-RAM and BD-RE. Leave the disc open to add a session later.");
    } else if (disc_) {
        const auto& layout = disc_->layout;
        std::string text =
            path_to_utf8(cue_.filename()) + ": " + disc_->format + ", " + std::to_string(layout.sessions.size()) +
            (layout.sessions.size() == 1 ? " session, " : " sessions, ") + std::to_string(layout.tracks.size()) +
            (layout.tracks.size() == 1 ? " track, " : " tracks, ") + format_sector_time(layout.tracks.back().end + 150);
        if (!layout.catalog.empty()) {
            text += ", catalogue number " + layout.catalog;
        }
        summary_label_->set_text(text);
        std::string notes =
            "Dub writes the image to a CD-R or CD-RW session at once, with all its sessions and tracks. Leave the "
            "disc open to add a session later.";
        for (const auto& n : disc_->notes) {
            notes += "\n" + n;
        }
        notes_label_->set_text(notes);
    } else if (session_) {
        summary_label_->set_text("New session: " + std::to_string(session_->sources.size()) +
                                 (session_->sources.size() == 1 ? " item" : " items") +
                                 " from Create \u203a Data disc" +
                                 (session_->label.empty() ? std::string() : ", volume " + session_->label));
        notes_label_->set_text(
            "Dub reads the last session of the disc in the drive, builds a new ISO 9660 volume with the new files and "
            "the files of the earlier sessions, and writes it after the last session. A new file with the same path "
            "replaces the old one. Leave the disc open to add another session later.");
    } else if (!plan_) {
        summary_label_->set_text(
            copy_mode_ ? "Copy an audio CD: Dub reads the original in the Read from drive to an image in the image "
                         "folder, then writes each copy from the image. The copies get the pregaps, the index marks, "
                         "the ISRCs, the catalogue number and the CD-TEXT of the original."
                       : "Open a CUE sheet with WAV, FLAC or BIN files for an audio CD, an ISO image for a data "
                         "disc on CD, DVD or BD, or a disc image (CloneCD, Alcohol 120%, Nero, DiscJuggler, DMG) for a "
                         "CD. Floppies come in a later milestone of the roadmap.");
        notes_label_->set_text("");
    } else {
        const auto& layout = plan_->layout;
        std::string text = (copy_mode_ ? std::string("The original") : path_to_utf8(cue_.filename())) + ": " +
                           std::to_string(layout.tracks.size()) +
                           (layout.tracks.size() == 1 ? " track, " : " tracks, ") +
                           format_sector_time(cd::layout_sectors(layout) + 150);
        if (layout.cd_text && !layout.cd_text->blocks.empty()) {
            const auto& album = layout.cd_text->blocks[0].album;
            if (!album.title.empty()) {
                text += ", " + album.title;
            }
            if (!album.performer.empty()) {
                text += " by " + album.performer;
            }
        }
        if (!layout.mcn.empty()) {
            text += ", catalogue number " + layout.mcn;
        }
        summary_label_->set_text(text);
        std::string notes;
        for (const auto& n : plan_->notes) {
            notes += (notes.empty() ? "" : "\n") + n;
        }
        notes_label_->set_text(notes);
    }
    root_.context().invalidate();
}

/// Keeps the state and enables the controls that fit it.
void BurnPage::set_state(State state) {
    state_ = state;
    const bool idle = state == State::idle;
    open_button_->set_enabled(idle && !copy_mode_);
    mode_->set_enabled(idle);
    source_list_->set_enabled(idle && !drives_.empty());
    temp_field_->set_enabled(idle);
    keep_box_->set_enabled(idle);
    drive_list_->set_enabled(idle && !drives_.empty());
    speed_->set_enabled(idle);
    when_done_list_->set_enabled(idle || state == State::waiting);
    copies_list_->set_enabled(idle);
    test_box_->set_enabled(idle);
    cd_text_box_->set_enabled(idle);
    verify_box_->set_enabled(idle);
    keep_open_box_->set_enabled(idle && (data_.has_value() || disc_.has_value()));
    layer_list_->set_enabled(idle && data_.has_value());
    verify_button_->set_enabled(idle && !drives_.empty() && plan_.has_value() && !cue_.empty());
    offset_field_->set_enabled(idle);
    cancel_button_->set_enabled(state == State::writing || state == State::waiting || state == State::reading ||
                                state == State::verifying || state == State::copying);
    check_button_->set_enabled(idle && !drives_.empty());
    erase_button_->set_enabled(idle && !drives_.empty() && (!media_ || media_->erasable));
    tools_button_->set_enabled(idle && !drives_.empty());
    next_button_->set_enabled(state == State::waiting);
    burn_button_->set_enabled(can_burn());
    relayout();
}

/// Shows the notice of the kind with the text, and hides the others.
void BurnPage::show_notice(ui::NoticeKind kind, const std::string& title, const std::string& detail) {
    if (!title.empty()) {
        add_log(title + (detail.empty() ? "" : ": " + detail));
    }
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
std::string BurnPage::notice_text() const {
    for (const auto* n : notices_) {
        if (n->visible()) {
            return n->accessible_name();
        }
    }
    return {};
}

/// Shows the file dialog for a CUE sheet, then opens it.
void BurnPage::choose_cue() {
    ui::FileDialogOptions options;
    options.mode = ui::FileDialogMode::open;
    options.title = "Open a CUE sheet or a disc image";
    auto patterns = disc_image_patterns();
    patterns.emplace_back("*.udf");
    options.filters = {{"CUE sheets and disc images", std::move(patterns)}, {"All files", {"*"}}};
    ui::show_file_dialog(root_.context(), std::move(options), [this](ui::FileDialogResult result) {
        if (result.status == ui::FileDialogStatus::failed) {
            show_notice(ui::NoticeKind::error, "The file dialog failed", result.message);
        }
        if (result.status == ui::FileDialogStatus::chosen && !result.paths.empty()) {
            open_cue(result.paths.front());
        }
    });
}

/// Asks for a layout and a repaint.
void BurnPage::relayout() {
    root_.context().invalidate_layout();
    root_.context().invalidate();
}

}  // namespace dc::dub::app
