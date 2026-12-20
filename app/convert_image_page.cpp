// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "convert_image_page.hpp"

#include "sector_map_dialog.hpp"

#include <deckcast/base/path.hpp>
#include <deckcast/dub/image_formats.hpp>
#include <deckcast/fs/disc_image.hpp>
#include <deckcast/fs/dmg.hpp>

#include <algorithm>
#include <array>
#include <string_view>
#include <utility>

namespace dc::dub::app {

namespace {

/// The columns of the track table.
enum Col : usize { kNumber, kSession, kMode, kStart, kLength, kPregap, kIsrc, kCrc32, kSha1, kDat, kColumnCount };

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
    return {col("#", 44, 0, true),      col("Session", 72, 0, true), col("Type", 80, 0, false),
            col("Start", 76, 0, true),  col("Length", 76, 0, true),  col("Pregap", 82, 0, true),
            col("ISRC", 116, 0, false), col("CRC-32", 82, 0, false), col("SHA-1", 270, 0, false),
            col("DAT", 80, 1, false)};
}

/// Gives the names of the output containers, in the order of kImageOutputs.
std::vector<std::string> output_names() {
    std::vector<std::string> names;
    for (const auto o : kImageOutputs) {
        names.emplace_back(image_output_name(o));
    }
    return names;
}

/// Gives the index of a container in kImageOutputs.
usize output_index(ImageOutput output) noexcept {
    const auto it = std::find(kImageOutputs.begin(), kImageOutputs.end(), output);
    return it == kImageOutputs.end() ? 0 : static_cast<usize>(it - kImageOutputs.begin());
}

/// Gives the text of a count with its noun, for example "1 track" or "3 tracks".
std::string count_of(usize n, const char* noun) {
    return std::to_string(n) + " " + noun + (n == 1 ? "" : "s");
}

/// Tells if an image has a data track: a track that an ISO, Toast, CDR or DMG output can hold.
bool has_data_track(const ImageConvertPlan& plan) noexcept {
    return std::any_of(plan.layout.tracks.begin(), plan.layout.tracks.end(),
                       [](const fs::ImageTrack& t) { return t.mode != fs::TrackMode::audio; });
}

}  // namespace

/// Writes minutes, seconds and frames with two digits each.
std::string format_msf(s32 sectors) {
    const s32 v = std::max<s32>(sectors, 0);
    const s32 f = v % 75;
    const s32 s = (v / 75) % 60;
    const s32 m = v / (75 * 60);
    auto two = [](s32 x) { return (x < 10 ? "0" : "") + std::to_string(x); };
    return two(m) + ":" + two(s) + ":" + two(f);
}

/// Names the container, then gives the sessions, the tracks, the length and the sub-channel.
std::string describe_image(const ImageConvertPlan& plan) {
    std::string text = fs::to_string(plan.input_format);
    text += " · " + count_of(plan.layout.sessions.size(), "session");
    text += " · " + count_of(plan.layout.tracks.size(), "track");
    text += " · " + format_msf(plan.layout.end());
    if (plan.subchannel) {
        text += " · sub-channel";
    }
    if (!plan.layout.catalog.empty()) {
        text += " · catalogue " + plan.layout.catalog;
    }
    if (!plan.layout.cd_text.empty()) {
        text += " · CD-TEXT";
    }
    if (const auto note = layout_note(plan.layout); !note.empty()) {
        text += " · " + note;
    }
    return text;
}

/// Asks the engine if the output is a DMG file.
bool is_dmg_output(ImageOutput output) noexcept {
    return image_output_is_dmg(output);
}

/// Asks the engine if the output holds only 2048-byte user data.
bool needs_data_track(ImageOutput output) noexcept {
    return image_output_user_data_only(output);
}

/// Keeps the references, makes the widgets and shows the empty state.
ConvertImagePage::ConvertImagePage(ui::Root& root, Shell& shell, Poster post, AppSettings& settings)
    : PageBase(root, shell, std::move(post)), settings_(settings), model_(std::make_shared<ui::StringTableModel>()) {
    build();
    set_state(State::empty);
}

/// Stops a conversion and waits for the worker.
ConvertImagePage::~ConvertImagePage() {
    stop_worker();
}

/// Lays out the page from the top: header, notices, image facts, table, losses, output rows, progress.
void ConvertImagePage::build() {
    auto& page = shell_.page(Page::convert_disc_image);
    page.set_gap(12.0f);

    auto& header = page.emplace<ui::Stack>(ui::Axis::horizontal, 10.0f);
    header.set_align(ui::Align::center);
    header.emplace<ui::Label>("Convert a disc image", ui::TextRole::heading);
    image_field_ =
        &header.emplace<ui::TextField>("", "Disc image (.cue, .ccd, .mds, .nrg, .gdi, .b6t, .iso, .dmg and more)");
    image_field_->set_flex(1);
    browse_button_ = &header.emplace<ui::Button>("Browse...");
    browse_button_->on_click([this] { choose_image(); });
    read_button_ = &header.emplace<ui::Button>("Read image");
    read_button_->on_click([this] {
        if (!image_field_->text().empty()) {
            open_image(path_from_utf8(image_field_->text()));
        }
    });

    // The password of an encrypted DMG. The row shows when an image needs one.
    password_row_ = &page.emplace<ui::Stack>(ui::Axis::horizontal, 10.0f);
    password_row_->set_align(ui::Align::center);
    auto& password_caption = password_row_->emplace<ui::Label>("Password", ui::TextRole::caption);
    password_caption.set_fixed_size({96, 0});
    password_field_ = &password_row_->emplace<ui::TextField>("", "The password of the encrypted image");
    password_field_->set_masked(true);
    password_field_->set_flex(1);
    password_field_->on_submit([this](const std::string& text) { unlock(text); });
    unlock_button_ = &password_row_->emplace<ui::Button>("Unlock", ui::ButtonKind::primary);
    unlock_button_->on_click([this] { unlock(password_field_->text()); });
    password_row_->set_visible(false);

    auto& dat_row = page.emplace<ui::Stack>(ui::Axis::horizontal, 10.0f);
    dat_row.set_align(ui::Align::center);
    auto& dat_caption = dat_row.emplace<ui::Label>("DAT files", ui::TextRole::caption);
    dat_caption.set_fixed_size({96, 0});
    dat_field_ = &dat_row.emplace<ui::TextField>(settings_.convert_dat_paths,
                                                 "Redump, TOSEC or No-Intro DAT files or folders, separated by ;");
    dat_field_->set_flex(1);
    dat_field_->on_change([this](const std::string& text) { settings_.convert_dat_paths = text; });
    dat_button_ = &dat_row.emplace<ui::Button>("Add DAT...");
    dat_button_->on_click([this] { choose_dat(); });
    check_button_ = &dat_row.emplace<ui::Button>("Check tracks");
    check_button_->set_tooltip("Give the CRC-32 and the SHA-1 of each track, and check them against the DAT files");
    check_button_->on_click([this] { start_check(); });
    map_button_ = &dat_row.emplace<ui::Button>("Sector map...");
    map_button_->set_tooltip("Read each sector and show a map of the disc: the tracks, the data modes, empty sectors, "
                             "and the sectors that a raw image shows as unreadable or with a bad EDC");
    map_button_->on_click([this] { start_sector_map(); });

    for (const auto kind :
         {ui::NoticeKind::info, ui::NoticeKind::success, ui::NoticeKind::warning, ui::NoticeKind::error}) {
        auto& n = page.emplace<ui::Notice>(kind, "");
        n.set_visible(false);
        notices_.push_back(&n);
    }

    facts_ = &page.emplace<ui::Label>("No image is open.", ui::TextRole::body);

    table_ = &page.emplace<ui::Table>(track_columns(), model_, ui::SelectionMode::single);
    table_->set_flex(1);
    table_->set_grid_lines(ui::GridLines::both);

    auto& format_row = page.emplace<ui::Stack>(ui::Axis::horizontal, 10.0f);
    format_row.set_align(ui::Align::center);
    format_row.emplace<ui::Label>("Output", ui::TextRole::caption);
    const usize selected =
        std::clamp<usize>(static_cast<usize>(std::max(settings_.convert_image_format, 0)), 0, kImageOutputs.size() - 1);
    format_ = &format_row.emplace<ui::Dropdown>(output_names(), selected);
    format_->set_fixed_size({240, 0});
    format_->on_change([this](usize i) { choose_output(kImageOutputs[std::min(i, kImageOutputs.size() - 1)]); });
    overwrite_box_ = &format_row.emplace<ui::CheckBox>("Replace files", false);

    // Three rows of boxes: the CRCs and fast checksums, then MD5 to SHA-512, then SHA-512/256 to BLAKE3.
    const ChecksumKinds saved{settings_.convert_checksums};
    constexpr usize kPerRow = 7;
    ui::Stack* sums_row = nullptr;
    for (usize i = 0; i < kChecksumKinds.size(); ++i) {
        if (i % kPerRow == 0) {
            sums_row = &page.emplace<ui::Stack>(ui::Axis::horizontal, 10.0f);
            sums_row->set_align(ui::Align::center);
            auto& caption = sums_row->emplace<ui::Label>(i == 0 ? "Checksum files" : "", ui::TextRole::caption);
            caption.set_fixed_size({96, 0});
        }
        const auto kind = kChecksumKinds[i];
        auto& box = sums_row->emplace<ui::CheckBox>(checksum_name(kind), saved.has(kind));
        box.set_tooltip(std::string("Write OUTPUT") + checksum_extension(kind));
        box.on_change([this](bool) { settings_.convert_checksums = checksums().mask; });
        checksum_boxes_[i] = &box;
    }

    losses_ = &page.emplace<ui::Label>("", ui::TextRole::caption);
    losses_->set_wrap(true);

    // A DMG output can be encrypted with AES-256. The row shows for the DMG outputs.
    encrypt_row_ = &page.emplace<ui::Stack>(ui::Axis::horizontal, 10.0f);
    encrypt_row_->set_align(ui::Align::center);
    auto& encrypt_caption = encrypt_row_->emplace<ui::Label>("Encrypt", ui::TextRole::caption);
    encrypt_caption.set_fixed_size({96, 0});
    encrypt_field_ =
        &encrypt_row_->emplace<ui::TextField>("", "A password encrypts the DMG with AES-256 (empty: none)");
    encrypt_field_->set_masked(true);
    encrypt_field_->set_flex(1);

    auto& output_row = page.emplace<ui::Stack>(ui::Axis::horizontal, 10.0f);
    output_row.set_align(ui::Align::center);
    output_field_ = &output_row.emplace<ui::TextField>("", "Output file");
    output_field_->set_flex(1);
    output_field_->on_change([this](const std::string&) { set_state(state_); });
    output_button_ = &output_row.emplace<ui::Button>("Browse...");
    output_button_->on_click([this] { choose_output_file(); });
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

/// Reads the image on the worker thread. A conversion in progress keeps the image.
void ConvertImagePage::open_image(const std::filesystem::path& image, std::string password) {
    if (state_ == State::converting || state_ == State::reading) {
        return;
    }
    image_field_->set_text(path_to_utf8(image));
    set_state(State::reading);
    show_notice(ui::NoticeKind::info, "Reading the image", "The sessions, the tracks and the files");
    // The plan for a BIN/CUE output keeps all tracks, so an image without a data track opens too.
    run_worker([this, image, password = std::move(password)] {
        auto plan = plan_image_convert(image, ImageOutput::bin_cue, password);
        // Ask for a password only when the image needs one: a wrong password and a missing one look the same.
        const bool locked =
            !plan.ok() && plan.error().code == ErrorCode::invalid_argument && fs::image_needs_password(image);
        post_([this, image, password, locked, plan = std::move(plan)]() mutable {
            if (locked) {
                ask_password(image, !password.empty());
                return;
            }
            password_ = plan.ok() ? password : std::string();
            apply_plan(image, std::move(plan));
        });
    });
}

/// Opens the image of the field with the password.
void ConvertImagePage::unlock(const std::string& password) {
    if (!image_field_->text().empty() && !password.empty()) {
        open_image(path_from_utf8(image_field_->text()), password);
    }
}

/// Keeps the password of the output.
void ConvertImagePage::set_output_password(const std::string& password) {
    encrypt_field_->set_text(password);
}

/// Closes the image and shows the password row.
void ConvertImagePage::ask_password(const std::filesystem::path& image, bool wrong) {
    apply_plan(image, fail(ErrorCode::invalid_argument, "The image is encrypted"));
    image_field_->set_text(path_to_utf8(image));
    password_field_->set_text("");
    password_row_->set_visible(true);
    root_.set_focus(password_field_);
    show_notice(ui::NoticeKind::warning, wrong ? "The password is wrong" : "This image is encrypted",
                "Type the password of the image, then select Unlock.");
}

/// Keeps the image, fills the table, suggests an output file next to the input, and shows the losses.
void ConvertImagePage::apply_plan(std::filesystem::path image, Result<ImageConvertPlan> plan) {
    report_.reset();
    check_.reset();
    progress_->set_progress(0.0f);
    progress_text_->set_text("");
    if (!plan.ok()) {
        password_row_->set_visible(false);
        plan_.reset();
        image_.clear();
        facts_->set_text("No image is open.");
        update_rows();
        update_losses();
        set_state(State::empty);
        const bool parse = plan.error().code == ErrorCode::parse || plan.error().code == ErrorCode::unsupported;
        show_notice(ui::NoticeKind::error, parse ? "Dub cannot read this image" : "The image could not be read",
                    plan.error().message);
        return;
    }
    password_row_->set_visible(false);
    image_ = std::move(image);
    plan_ = std::move(plan).value();
    facts_->set_text(describe_image(*plan_));
    auto output = image_;
    output.replace_extension(image_output_extension(this->output()));
    if (output == image_) {
        output.replace_filename(path_to_utf8(image_.stem()) + " (converted)" + image_output_extension(this->output()));
    }
    output_field_->set_text(path_to_utf8(output));
    show_notice(ui::NoticeKind::info, "", "");
    update_rows();
    update_losses();
    set_state(State::ready);
}

/// Keeps the container in the settings, changes the extension of the output file and shows the losses.
void ConvertImagePage::choose_output(ImageOutput output) {
    const usize index = output_index(output);
    settings_.convert_image_format = static_cast<int>(index);
    if (format_->selected() != index) {
        format_->set_selected(index);
    }
    if (!output_field_->text().empty()) {
        auto file = path_from_utf8(output_field_->text());
        file.replace_extension(image_output_extension(output));
        output_field_->set_text(path_to_utf8(file));
    }
    update_losses();
    set_state(state_);
}

/// Puts the file in the field.
void ConvertImagePage::set_output_file(const std::filesystem::path& file) {
    output_field_->set_text(path_to_utf8(file));
    set_state(state_);
}

/// Sets the three boxes and the settings.
void ConvertImagePage::set_checksums(const ChecksumKinds& kinds) {
    for (usize i = 0; i < kChecksumKinds.size(); ++i) {
        checksum_boxes_[i]->set_checked(kinds.has(kChecksumKinds[i]));
    }
    settings_.convert_checksums = kinds.mask;
    relayout();
}

/// Reads the boxes.
ChecksumKinds ConvertImagePage::checksums() const noexcept {
    ChecksumKinds kinds;
    for (usize i = 0; i < kChecksumKinds.size(); ++i) {
        kinds.set(kChecksumKinds[i], checksum_boxes_[i]->checked());
    }
    return kinds;
}

/// Sets the box.
void ConvertImagePage::set_overwrite(bool overwrite) {
    overwrite_box_->set_checked(overwrite);
    relayout();
}

/// Gives the entry of kImageOutputs that the list selected.
ImageOutput ConvertImagePage::output() const noexcept {
    return kImageOutputs[std::min(format_->selected(), kImageOutputs.size() - 1)];
}

/// Reads the field.
std::filesystem::path ConvertImagePage::output_file() const {
    return path_from_utf8(output_field_->text());
}

/// Tells if a conversion can start: an image is open, an output file is set, and the output can hold the image.
bool ConvertImagePage::can_convert() const noexcept {
    if (state_ != State::ready || !plan_ || output_field_->text().empty()) {
        return false;
    }
    return !needs_data_track(output()) || has_data_track(*plan_);
}

/// Makes the settings from the controls and converts on the worker thread, with the progress in the bar.
void ConvertImagePage::start_convert() {
    if (!can_convert()) {
        return;
    }
    ImageConvertSettings settings;
    settings.input = image_;
    settings.output = output_file();
    settings.format = output();
    settings.checksums = checksums();
    settings.overwrite = overwrite_box_->checked();
    settings.password = password_;
    if (is_dmg_output(settings.format)) {
        settings.output_password = encrypt_field_->text();
    }
    if (!image_output_from_path(settings.output).has_value()) {
        settings.output.replace_extension(image_output_extension(settings.format));
        output_field_->set_text(path_to_utf8(settings.output));
    }
    report_.reset();
    set_state(State::converting);
    show_notice(ui::NoticeKind::info, "", "");
    progress_->set_progress(0.0f);
    progress_text_->set_text("Converting");
    const std::string job = "Convert · " + path_to_utf8(image_.filename());
    auto progress = [this, job](std::string_view part, f64 fraction) {
        post_([this, job, part = std::string(part), fraction] {
            if (state_ != State::converting) {
                return;
            }
            const int percent = static_cast<int>(fraction * 100.0);
            progress_->set_progress(static_cast<f32>(fraction));
            progress_text_->set_text(part + " " + std::to_string(percent) + "%");
            shell_.set_job(job, part, static_cast<f32>(fraction));
            root_.context().invalidate();
        });
    };
    shell_.set_job(job, "Starting", 0.0f);
    run_worker([this, settings, progress] {
        auto report = convert_image(settings, progress, &cancel_);
        post_([this, report = std::move(report)]() mutable { apply_report(std::move(report)); });
    });
}

namespace {

/// Splits the DAT field at ";" and gives the paths that are not empty.
std::vector<std::filesystem::path> split_paths(const std::string& text) {
    std::vector<std::filesystem::path> paths;
    usize at = 0;
    while (at <= text.size()) {
        const auto semi = text.find(';', at);
        auto item = text.substr(at, semi == std::string::npos ? std::string::npos : semi - at);
        while (!item.empty() && item.front() == ' ') {
            item.erase(item.begin());
        }
        while (!item.empty() && item.back() == ' ') {
            item.pop_back();
        }
        if (!item.empty()) {
            paths.push_back(path_from_utf8(item));
        }
        if (semi == std::string::npos) {
            break;
        }
        at = semi + 1;
    }
    return paths;
}

}  // namespace

/// Reads the DAT files and checks the tracks on the worker thread, with the progress in the bar.
void ConvertImagePage::start_check() {
    if (state_ != State::ready || !plan_) {
        return;
    }
    check_.reset();
    update_rows();
    set_state(State::checking);
    show_notice(ui::NoticeKind::info, "", "");
    progress_->set_progress(0.0f);
    progress_text_->set_text("Checksums");
    const std::string job = "Check · " + path_to_utf8(image_.filename());
    shell_.set_job(job, "Starting", 0.0f);
    auto progress = [this, job](f64 fraction) {
        post_([this, job, fraction] {
            if (state_ != State::checking) {
                return;
            }
            progress_->set_progress(static_cast<f32>(fraction));
            progress_text_->set_text("Checksums " + std::to_string(static_cast<int>(fraction * 100.0)) + "%");
            shell_.set_job(job, "Checksums", static_cast<f32>(fraction));
            root_.context().invalidate();
        });
    };
    run_worker([this, image = image_, password = password_, dats = split_paths(dat_field_->text()), progress] {
        auto check = [&]() -> Result<DiscCheck> {
            auto read = read_dats(dats);
            if (!read.ok()) {
                return read.error();
            }
            const DatIndex index(std::move(read.value()));
            return check_disc_image(image, {}, index, progress, &cancel_, password);
        }();
        post_([this, check = std::move(check), had_dats = !dats.empty()]() mutable {
            apply_check(std::move(check));
            if (check_ && !had_dats) {
                show_notice(ui::NoticeKind::info, "The checksums of the tracks are ready",
                            "Add DAT files of Redump, TOSEC or No-Intro to check the tracks against them.");
            }
        });
    });
}

/// Opens the image again on the worker thread (a DiscImage is for one thread), maps it, and posts the map.
void ConvertImagePage::start_sector_map() {
    if (state_ != State::ready || !plan_) {
        return;
    }
    set_state(State::mapping);
    show_notice(ui::NoticeKind::info, "", "");
    progress_->set_progress(0.0f);
    progress_text_->set_text("Sector map");
    const std::string job = "Sector map · " + path_to_utf8(image_.filename());
    shell_.set_job(job, "Starting", 0.0f);
    auto progress = [this, job](f64 fraction) {
        post_([this, job, fraction] {
            if (state_ != State::mapping) {
                return;
            }
            progress_->set_progress(static_cast<f32>(fraction));
            progress_text_->set_text("Sector map " + std::to_string(static_cast<int>(fraction * 100.0)) + "%");
            shell_.set_job(job, "Reading sectors", static_cast<f32>(fraction));
            root_.context().invalidate();
        });
    };
    run_worker([this, image = image_, password = password_, progress] {
        auto map = [&]() -> Result<LinearMap> {
            fs::ImageOpenOptions options;
            options.password = password;
            auto disc = fs::open_disc_image(image, options);
            if (!disc.ok()) {
                return disc.error();
            }
            return map_disc_image(*disc.value(), progress, &cancel_);
        }();
        post_([this, map = std::move(map)]() mutable { apply_sector_map(std::move(map)); });
    });
}

/// Keeps the map and shows it, or shows why it failed.
void ConvertImagePage::apply_sector_map(Result<LinearMap> map) {
    shell_.set_job("", "", 0.0f);
    set_state(State::ready);
    progress_->set_progress(0.0f);
    progress_text_->set_text("");
    if (!map.ok()) {
        if (map.error().code == ErrorCode::conflict) {
            show_notice(ui::NoticeKind::info, "The sector map was stopped", "");
        } else {
            show_notice(ui::NoticeKind::error, "The sector map could not be made", map.error().message);
        }
        return;
    }
    sector_map_ = std::make_shared<const LinearMap>(std::move(map).value());
    sector_map_panel_ =
        show_sector_map_dialog(root_.context(), "Sector map: " + path_to_utf8(image_.filename()), {sector_map_});
}

/// Fills the checksum columns and shows the result of the check.
void ConvertImagePage::apply_check(Result<DiscCheck> check) {
    shell_.set_job("", "", 0.0f);
    set_state(State::ready);
    if (!check.ok()) {
        progress_->set_progress(0.0f);
        progress_text_->set_text("");
        const bool cancelled = cancel_ && check.error().code == ErrorCode::conflict;
        show_notice(cancelled ? ui::NoticeKind::warning : ui::NoticeKind::error,
                    cancelled ? "The check was cancelled" : "The check failed", check.error().message);
        return;
    }
    check_ = std::move(check).value();
    progress_->set_progress(1.0f);
    progress_text_->set_text("Done");
    update_rows();
    const auto& v = check_->verdict;
    const std::string files = std::to_string(v.matched) + " of " + std::to_string(v.expected) + " files of " + v.game +
                              (v.dat.empty() ? "" : " (" + v.dat + ")");
    switch (v.status) {
        case DatVerdict::Status::verified: show_notice(ui::NoticeKind::success, "Verified good dump", files); break;
        case DatVerdict::Status::partial:
            show_notice(ui::NoticeKind::warning, "Partial match",
                        files + ". The other tracks differ from the DAT, or the dump is not complete.");
            break;
        case DatVerdict::Status::unknown:
            show_notice(ui::NoticeKind::info, "Not in the DAT files",
                        "No track matches a file of the DAT files. The dump can be good if the DAT does not have "
                        "this disc.");
            break;
    }
}

/// Puts the paths in the field and the settings.
void ConvertImagePage::set_dat_paths(const std::string& paths) {
    dat_field_->set_text(paths);
    settings_.convert_dat_paths = paths;
    relayout();
}

/// Shows the file dialog for DAT files, then adds the chosen files to the field.
void ConvertImagePage::choose_dat() {
    ui::FileDialogOptions options;
    options.mode = ui::FileDialogMode::open;
    options.title = "Add a DAT file";
    options.filters = {{"DAT files", {"*.dat", "*.xml"}}, {"All files", {"*"}}};
    ui::show_file_dialog(root_.context(), std::move(options), [this](ui::FileDialogResult result) {
        if (result.status == ui::FileDialogStatus::failed) {
            show_notice(ui::NoticeKind::error, "The file dialog failed", result.message);
        }
        if (result.status != ui::FileDialogStatus::chosen || result.paths.empty()) {
            return;
        }
        std::string text = dat_field_->text();
        for (const auto& p : result.paths) {
            text += (text.empty() ? "" : ";") + path_to_utf8(p);
        }
        set_dat_paths(text);
    });
}

/// Asks the worker to stop after the next part.
void ConvertImagePage::cancel() {
    if (state_ == State::checking || state_ == State::mapping) {
        cancel_ = true;
        progress_text_->set_text("Cancelling...");
        return;
    }
    if (state_ == State::converting) {
        cancel_ = true;
        progress_text_->set_text("Cancelling...");
    }
}

/// Shows a notice with the output files or the error.
void ConvertImagePage::apply_report(Result<ImageConvertReport> report) {
    shell_.set_job("", "", 0.0f);
    set_state(State::ready);
    if (!report.ok()) {
        progress_->set_progress(0.0f);
        progress_text_->set_text("");
        const bool cancelled = cancel_ && report.error().code == ErrorCode::conflict;
        show_notice(cancelled ? ui::NoticeKind::warning : ui::NoticeKind::error,
                    cancelled ? "The conversion was cancelled" : "The conversion failed", report.error().message);
        return;
    }
    report_ = std::move(report).value();
    progress_->set_progress(1.0f);
    progress_text_->set_text("Done");
    std::string files;
    for (const auto& f : report_->files) {
        files += (files.empty() ? "" : ", ") + path_to_utf8(f.filename());
    }
    for (const auto& f : report_->checksum_files) {
        files += ", " + path_to_utf8(f.filename());
    }
    const std::string folder =
        report_->files.empty() ? std::string() : path_to_utf8(report_->files.front().parent_path());
    show_notice(ui::NoticeKind::success, std::string("Converted to ") + image_output_name(output()),
                files + (folder.empty() ? "" : " in " + folder));
}

/// Puts the sentences of the losses in the label, or a sentence that the output keeps all.
void ConvertImagePage::update_losses() {
    if (!plan_) {
        losses_->set_text("");
        relayout();
        return;
    }
    const auto out = output();
    if (needs_data_track(out) && !has_data_track(*plan_)) {
        losses_->set_text("This image has no data track. Select BIN/CUE, CloneCD, Alcohol 120% or Nero.");
        relayout();
        return;
    }
    const auto lines = image_output_losses(plan_->layout, plan_->subchannel, out);
    std::string text;
    for (const auto& l : lines) {
        text += (text.empty() ? "" : " ") + l;
    }
    losses_->set_text(text.empty() ? std::string("The output keeps all sessions, tracks and data of this image.")
                                   : "The output does not keep all of the image. " + text);
    relayout();
}

/// Makes one row for each track of the image.
void ConvertImagePage::update_rows() {
    const usize old_count = model_->row_count();
    std::vector<std::vector<std::string>> rows;
    if (plan_) {
        for (const auto& t : plan_->layout.tracks) {
            std::vector<std::string> row(kColumnCount);
            row[kNumber] = std::to_string(t.number);
            row[kSession] = std::to_string(t.session);
            row[kMode] = fs::to_string(t.mode);
            row[kStart] = format_msf(t.start);
            row[kLength] = format_msf(t.end - t.start);
            row[kPregap] = t.start > t.pregap ? format_msf(t.start - t.pregap) : "";
            row[kIsrc] = t.isrc;
            if (check_) {
                const auto& items = check_->items;
                for (usize i = 0; i < items.size(); ++i) {
                    if (items[i].track == t.number || (items[i].track == 0 && items.size() == 1)) {
                        row[kCrc32] = items[i].of(ChecksumKind::crc32);
                        row[kSha1] = items[i].of(ChecksumKind::sha1);
                        row[kDat] = check_->verdict.item_roms[i];
                    }
                }
            }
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
void ConvertImagePage::set_state(State state) {
    state_ = state;
    const bool idle = state == State::empty || state == State::ready;
    image_field_->set_enabled(idle);
    browse_button_->set_enabled(idle);
    read_button_->set_enabled(idle);
    dat_field_->set_enabled(idle);
    dat_button_->set_enabled(idle);
    check_button_->set_enabled(state == State::ready);
    map_button_->set_enabled(state == State::ready);
    format_->set_enabled(idle);
    for (auto* box : checksum_boxes_) {
        box->set_enabled(idle);
    }
    overwrite_box_->set_enabled(idle);
    output_field_->set_enabled(idle);
    output_button_->set_enabled(idle);
    password_field_->set_enabled(idle);
    unlock_button_->set_enabled(idle);
    encrypt_field_->set_enabled(idle && fs::dmg_encryption_available());
    encrypt_row_->set_visible(is_dmg_output(output()));
    cancel_button_->set_enabled(state == State::converting || state == State::checking || state == State::mapping);
    convert_button_->set_enabled(can_convert());
    relayout();
}

/// Shows the file dialog for disc images, then opens the chosen file.
void ConvertImagePage::choose_image() {
    ui::FileDialogOptions options;
    options.mode = ui::FileDialogMode::open;
    options.title = "Open a disc image";
    options.filters = {{"Disc images", disc_image_patterns()}, {"All files", {"*"}}};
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

/// Shows the save dialog in the folder of the output file, with the extension of the selected container.
void ConvertImagePage::choose_output_file() {
    const auto out = output();
    const std::string ext = image_output_extension(out);
    ui::FileDialogOptions options;
    options.mode = ui::FileDialogMode::save;
    options.title = "Save the converted image";
    options.filters = {{image_output_name(out), {"*" + ext}}, {"All files", {"*"}}};
    const auto current = output_file();
    if (!current.empty()) {
        options.folder = current.parent_path();
        options.file_name = path_to_utf8(current.filename());
    }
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

}  // namespace dc::dub::app
