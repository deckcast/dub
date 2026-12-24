// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "vcd_page.hpp"

#include <deckcast/base/path.hpp>
#include <deckcast/dub/time_format.hpp>

#include <algorithm>
#include <charconv>
#include <utility>

namespace dc::dub::app {

/// Makes the widgets and starts a new NTSC Video CD.
VcdPage::VcdPage(ui::Root& root, Shell& shell, Post post, AppSettings& settings)
    : VideoProjectPage(root, shell, std::move(post), settings, PageId::create_video_cd,
                       {"Video CD", "Video CD project", std::string(kVcdProjectExtension)}) {
    build();
    start_new();
}

/// Stops the job before the widgets go.
VcdPage::~VcdPage() {
    stop_worker();
}

/// Adds the two buttons of the disc.
void VcdPage::build_actions(ui::Stack& header) {
    auto& image_button = header.emplace<ui::Button>("Make disc image...");
    image_button.on_click([this] {
        burn_after_ = false;
        choose_image();
    });
    auto& burn_button = header.emplace<ui::Button>("Burn...");
    burn_button.on_click([this] { burn(); });
    edit_controls_.insert(edit_controls_.end(), {&image_button, &burn_button});
}

/// Adds the row of the settings.
void VcdPage::build_settings(ui::Stack& page) {
    auto& row = page.emplace<ui::Stack>(ui::Axis::horizontal, 8.0f);
    row.set_align(ui::Align::center);
    kind_ = &row.emplace<ui::Dropdown>(std::vector<std::string>{"Video CD", "Super Video CD"});
    kind_->on_change([this](usize i) { set_kind(i == 0 ? vcd::DiscKind::video_cd : vcd::DiscKind::super_video_cd); });
    standard_ = &row.emplace<ui::Dropdown>(std::vector<std::string>{"NTSC", "PAL"});
    standard_->on_change(
        [this](usize i) { set_standard(i == 0 ? dvd::VideoStandard::ntsc : dvd::VideoStandard::pal); });
    row.emplace<ui::Label>("Album ID", ui::TextRole::body);
    album_ = &row.emplace<ui::TextField>("", "none");
    album_->set_fixed_size({120.0f, 0.0f});
    album_->on_change([this](const std::string& text) { set_album(text); });
    row.emplace<ui::Label>("Video kbit/s", ui::TextRole::body);
    rate_ = &row.emplace<ui::TextField>("", "");
    rate_->set_fixed_size({70.0f, 0.0f});
    rate_->on_change([this](const std::string& text) { (void)set_video_rate(text); });
    cdi_player_ = &row.emplace<ui::CheckBox>("CD-i player");
    cdi_player_->on_change([this](bool on) { set_cdi_player(on); });
    auto& files_button = row.emplace<ui::Button>("Files...");
    files_button.on_click([this] {
        choose_folder("Choose the folder of the files for the disc", "Choose",
                      [this](const std::filesystem::path& folder) { set_files(path_to_utf8(folder)); });
    });
    auto& no_files_button = row.emplace<ui::Button>("No files");
    no_files_button.on_click([this] { set_files(""); });
    files_ = &row.emplace<ui::Label>("", ui::TextRole::caption);
    files_->set_flex(1);
    edit_controls_.insert(edit_controls_.end(),
                          {kind_, standard_, album_, rate_, cdi_player_, &files_button, &no_files_button});
}

/// Makes the project with the engine and shows its main menu.
void VcdPage::new_project(const std::string& name, vcd::DiscKind kind, dvd::VideoStandard standard) {
    stop_preview();
    auto made = new_vcd_project(name, kind, standard);
    project_ = std::move(made.content);
    disc_ = std::move(made.settings);
    show_new_project();
}

/// Keeps the format and the TV system.
void VcdPage::start_new() {
    new_project("Video CD", disc_.kind, project_.standard);
}

/// Reads the file with the engine.
Result<void> VcdPage::read_file(const std::filesystem::path& file) {
    auto read = read_vcd_project(file);
    if (!read.ok()) {
        return read.error();
    }
    project_ = std::move(read.value().content);
    disc_ = std::move(read.value().settings);
    return {};
}

/// Writes the file with the engine.
Result<void> VcdPage::write_file(const std::filesystem::path& file) const {
    return write_vcd_project(file, vcd_project());
}

/// Checks a copy of the project with its settings.
std::vector<dvd::Issue> VcdPage::check() const {
    return check_vcd_project(vcd_project());
}

/// Gives the player the folder of the videos.
std::unique_ptr<MenuPreview> VcdPage::make_preview() {
    return std::make_unique<VcdPreview>(vcd_project(), file_.parent_path());
}

/// Each change of the project comes here.
void VcdPage::parts_changed() {
    imaged_.reset();
}

/// Shows the settings. A field that has the focus keeps the text that the user types.
void VcdPage::controls_changed() {
    const bool super = disc_.kind == vcd::DiscKind::super_video_cd;
    const bool can_edit = !previewing() && !encoding_;
    kind_->set_selected(super ? 1 : 0);
    standard_->set_selected(project_.standard == dvd::VideoStandard::ntsc ? 0 : 1);
    /// Puts a text in a field when the user does not type there.
    auto show = [](ui::TextField& field, const std::string& text) {
        if (!field.focused() && field.text() != text) {
            field.set_text(text);
        }
    };
    show(*album_, disc_.album);
    show(*rate_, super ? std::to_string(disc_.video_kbps) : "1150");
    rate_->set_enabled(super && can_edit);
    cdi_player_->set_checked(!super && disc_.cdi_player);
    cdi_player_->set_enabled(!super && can_edit);
    files_->set_text(disc_.files.empty() ? "none" : path_to_utf8(path_from_utf8(disc_.files).filename()));
}

/// Compares before the change, because a check also forgets the image.
template <typename T>
void VcdPage::set(T& setting, T value) {
    if (previewing() || encoding_ || setting == value) {
        return;
    }
    setting = std::move(value);
    changed();
}

/// Changes the format.
void VcdPage::set_kind(vcd::DiscKind kind) {
    set(disc_.kind, kind);
}

/// Changes the TV system.
void VcdPage::set_standard(dvd::VideoStandard standard) {
    set(project_.standard, standard);
}

/// The check of the disc tells which other characters are not permitted.
void VcdPage::set_album(const std::string& album) {
    std::string upper = album;
    std::transform(upper.begin(), upper.end(), upper.begin(),
                   /// Changes one ASCII letter.
                   [](char c) { return c >= 'a' && c <= 'z' ? static_cast<char>(c - 'a' + 'A') : c; });
    set(disc_.album, std::move(upper));
}

/// Changes the setting of the CD-i player.
void VcdPage::set_cdi_player(bool on) {
    set(disc_.cdi_player, on);
}

/// Reads the whole text as a number.
bool VcdPage::set_video_rate(const std::string& kbps) {
    u32 value = 0;
    const auto* end = kbps.data() + kbps.size();
    const auto read = std::from_chars(kbps.data(), end, value);
    if (read.ec != std::errc() || read.ptr != end || value == 0) {
        return false;
    }
    set(disc_.video_kbps, value);
    return true;
}

/// Changes the folder.
void VcdPage::set_files(const std::string& folder) {
    set(disc_.files, folder);
}

/// Proposes the name of the project.
void VcdPage::choose_image() {
    choose_files(
        true, false, "Save the disc image", {{"BIN and CUE images", {"*.bin"}}},
        /// Makes the image in the chosen file.
        [this](std::vector<std::filesystem::path> files) { make_image(files.front()); },
        (file_.empty() ? project_.name : path_to_utf8(file_.stem())) + ".bin");
}

/// Paints the menu pages on the UI thread (the fonts of dc_ui are not thread-safe), then makes the image on the worker
/// thread with its own copy of the project. The file dialog asked before it replaces a file.
void VcdPage::make_image(const std::filesystem::path& bin) {
    if (encoding_ || previewing()) {
        return;
    }
    const auto base = file_.parent_path();
    SurfacePagePainter painter(base);
    auto pages = paint_dvd_pages(numbered_vcd_menus(project_), painter);
    if (!pages.ok()) {
        show_notice(ui::NoticeKind::error, "The menus could not be drawn", pages.error().message);
        return;
    }
    imaged_.reset();
    begin_job("Encoding", "Making the disc image", path_to_utf8(bin));
    VcdImageOptions options;
    options.bin = bin;
    options.overwrite = true;
    run_worker([this, project = vcd_project(), base, options, pages = std::move(pages).value()] {
        /// Sends the stage and the part done to the UI thread.
        auto progress = [this](const VcdImageProgress& p) {
            static constexpr const char* kStages[] = {"Titles", "Menus", "Reading", "Writing"};
            post_progress(p.done, p.total, kStages[static_cast<int>(p.stage)]);
        };
        auto result = make_vcd_image(project, base, pages, options, progress, &cancel_);
        post_([this, result = std::move(result)]() mutable { finish_image(std::move(result)); });
    });
}

/// Uses the image that is there, or makes one.
void VcdPage::burn() {
    if (encoding_ || previewing()) {
        return;
    }
    if (!imaged_) {
        burn_after_ = true;
        choose_image();
    } else if (burn_action_) {
        burn_action_(imaged_->cue);
    }
}

/// Keeps the report and shows the time of the disc, the CD-i player and the first warning.
void VcdPage::finish_image(Result<VcdImageReport> result) {
    const bool burn_now = std::exchange(burn_after_, false);
    if (!end_job(result.ok() ? nullptr : &result.error(), "Making the disc image was cancelled",
                 "The disc image was not made")) {
        return;
    }
    imaged_ = std::move(result).value();
    std::string text = format_sector_time(imaged_->sectors) + " in " + path_to_utf8(imaged_->cue);
    if (imaged_->cdi_player) {
        text += ", with the CD-i player";
    }
    if (!imaged_->warnings.empty()) {
        text += ". " + imaged_->warnings.front();
        if (imaged_->warnings.size() > 1) {
            text += " (and " + std::to_string(imaged_->warnings.size() - 1) + " more)";
        }
    }
    show_notice(imaged_->warnings.empty() ? ui::NoticeKind::success : ui::NoticeKind::warning,
                "The disc image is ready", text);
    if (burn_now) {
        burn();
    }
}

}  // namespace dc::dub::app
