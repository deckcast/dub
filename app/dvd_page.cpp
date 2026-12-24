// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "dvd_page.hpp"

#include <deckcast/base/path.hpp>
#include <deckcast/dub/dvd_author.hpp>
#include <deckcast/dub/dvd_project.hpp>
#include <deckcast/dvd/project_file.hpp>

#include <algorithm>
#include <utility>

namespace dc::dub::app {

/// Makes the widgets and starts a new NTSC 4:3 project.
DvdPage::DvdPage(ui::Root& root, Shell& shell, Post post, AppSettings& settings)
    : VideoProjectPage(root, shell, std::move(post), settings, PageId::create_dvd_menus,
                       {"DVD-Video menus", "DVD project", ".dubdvd"}) {
    build();
    build_program();
    start_new();
}

/// Stops the encode before the widgets go.
DvdPage::~DvdPage() {
    stop_worker();
}

/// Adds Encode, Make VIDEO_TS, Make disc image and Open VIDEO_TS.
void DvdPage::build_actions(ui::Stack& header) {
    auto& encode_button = header.emplace<ui::Button>("Encode...");
    encode_button.on_click([this] {
        choose_folder("Encode the titles into a folder", "Encode here",
                      [this](const std::filesystem::path& folder) { encode(folder); });
    });
    auto& author_button = header.emplace<ui::Button>("Make VIDEO_TS...");
    author_button.on_click([this] {
        choose_folder("Make the VIDEO_TS folder of the disc in a folder", "Make here",
                      [this](const std::filesystem::path& folder) { author(folder); });
    });
    auto& image_button = header.emplace<ui::Button>("Make disc image...");
    /// Makes the image of the last VIDEO_TS folder, or asks for the folder first.
    image_button.on_click([this] {
        if (authored_.has_value() && !authored_->files.empty()) {
            choose_image(authored_->files.front().parent_path().parent_path());
            return;
        }
        choose_folder("Choose the folder that holds VIDEO_TS", "Choose",
                      /// Asks for the image file of the chosen folder.
                      [this](const std::filesystem::path& folder) { choose_image(folder); });
    });
    auto& import_button = header.emplace<ui::Button>("Open VIDEO_TS...");
    /// Asks for the folder of the disc, then for the new project file.
    import_button.on_click([this] {
        choose_folder("Choose a VIDEO_TS folder, or the folder that holds it", "Open",
                      [this](const std::filesystem::path& folder) {
                          /// Asks for the new project file next to which the video goes.
                          choose_files(
                              true, false, "Save the imported project (the video goes next to it)",
                              {{"DVD projects", {"*.dubdvd"}}},
                              [this, folder](std::vector<std::filesystem::path> files) {
                                  /// Imports into the chosen file.
                                  import_folder(folder, files.front());
                              },
                              "Imported.dubdvd");
                      });
    });
    edit_controls_.insert(edit_controls_.end(), {&encode_button, &author_button, &image_button, &import_button});
}

/// Adds the drop-down of the start script.
void DvdPage::build_page_row(ui::Stack& row) {
    row.emplace<ui::Label>("Start script", ui::TextRole::body);
    start_script_ = &row.emplace<ui::Dropdown>(std::vector<std::string>{"None"});
    start_script_->on_change([this](usize option) { set_start_script(option); });
    edit_controls_.push_back(start_script_);
}

/// Lays out Create › DVD programming: the title, the script row (list, name, Add script, Delete script) and the
/// script editor.
void DvdPage::build_program() {
    auto& page = shell_.page(PageId::create_dvd_program);
    page.set_gap(10.0f);
    page.emplace<ui::Label>("DVD programming", ui::TextRole::heading);
    auto& note = page.emplace<ui::Label>(
        "The scripts of the project on DVD-Video menus. A button, the end of a title or a playlist, the first play "
        "or the start of a menu page can run a script. The registers r0 to r13 keep their values while the disc "
        "plays.",
        ui::TextRole::caption);
    note.set_wrap(true);
    auto& row = page.emplace<ui::Stack>(ui::Axis::horizontal, 6.0f);
    row.set_align(ui::Align::center);
    script_list_ = &row.emplace<ui::Dropdown>(std::vector<std::string>{"No script"});
    script_list_->set_fixed_size({220.0f, 0.0f});
    script_list_->on_change([this](usize index) {
        if (index < project_.scripts.size()) {
            select_script(project_.scripts[index].id);
        }
    });
    script_name_ = &row.emplace<ui::TextField>("", "Script name");
    script_name_->set_flex(1);
    script_name_->on_change([this](const std::string& name) { rename_script(name); });
    auto& add = row.emplace<ui::Button>("Add script");
    add.on_click([this] { add_script(); });
    auto& remove = row.emplace<ui::Button>("Delete script");
    remove.on_click([this] { delete_script(); });

    script_editor_ = &page.emplace<DvdScriptEditor>(root_);
    script_editor_->set_flex(1);
    script_editor_->on_change([this](u64 id, const std::vector<dvd::ScriptCommand>& commands) {
        if (auto* script = project_.find_script(id); script != nullptr && !previewing()) {
            script->commands = commands;
            changed();
        }
    });
    edit_controls_.insert(edit_controls_.end(), {script_list_, script_name_, &add, &remove, script_editor_});
}

/// Makes the project with core and shows its main menu.
void DvdPage::new_project(const std::string& name, dvd::VideoStandard standard, dvd::Aspect aspect) {
    stop_preview();
    project_ = dvd::new_project(name, standard, aspect);
    show_new_project();
}

/// Keeps the TV system and the shape of the old project.
void DvdPage::start_new() {
    new_project("DVD", project_.standard, project_.aspect);
}

/// Reads the file with core.
Result<void> DvdPage::read_file(const std::filesystem::path& file) {
    auto read = dvd::read_project(file);
    if (!read.ok()) {
        return read.error();
    }
    project_ = std::move(read).value();
    return {};
}

/// Writes the file with core.
Result<void> DvdPage::write_file(const std::filesystem::path& file) const {
    return dvd::write_project(file, project_);
}

/// Runs the rules check of core.
std::vector<dvd::Issue> DvdPage::check() const {
    return dvd::check_project(project_);
}

/// Makes a DVD player of the project.
std::unique_ptr<MenuPreview> DvdPage::make_preview() {
    return std::make_unique<DvdPreview>(project_);
}

/// Fills the start scripts and the script list.
void DvdPage::parts_changed() {
    start_script_->set_options(start_script_options());
    update_scripts();
}

/// Selects the start script of the shown menu.
void DvdPage::controls_changed() {
    const auto* menu = project_.find_menu(view_->menu());
    usize start = 0;
    for (usize i = 0; menu != nullptr && i < project_.scripts.size(); ++i) {
        if (project_.scripts[i].id == menu->start_script) {
            start = i + 1;
        }
    }
    start_script_->set_selected(start);
}

/// Adds the script with core and shows it.
void DvdPage::add_script() {
    if (previewing()) {
        return;
    }
    script_ = dvd::add_script(project_, "Script " + std::to_string(project_.scripts.size() + 1));
    changed();
}

/// Keeps the id and shows the script.
void DvdPage::select_script(u64 id) {
    script_ = project_.find_script(id) != nullptr ? id : 0;
    update_scripts();
}

/// Removes the script with core; the next script shows.
void DvdPage::delete_script() {
    if (previewing() || script_ == 0) {
        return;
    }
    dvd::remove_part(project_, script_);
    script_ = 0;
    changed();
}

/// Sets the name of the shown script.
void DvdPage::rename_script(const std::string& name) {
    auto* script = project_.find_script(script_);
    if (previewing() || script == nullptr || name.empty() || script->name == name) {
        return;
    }
    script->name = name;
    changed();
}

/// Sets the start script of the shown menu.
void DvdPage::set_start_script(usize option) {
    auto* menu = project_.find_menu(view_->menu());
    if (previewing() || menu == nullptr || option > project_.scripts.size()) {
        return;
    }
    const u64 id = option == 0 ? 0 : project_.scripts[option - 1].id;
    if (menu->start_script != id) {
        menu->start_script = id;
        changed();
    }
}

/// Lists None and the scripts.
std::vector<std::string> DvdPage::start_script_options() const {
    std::vector<std::string> out{"None"};
    for (const auto& s : project_.scripts) {
        out.push_back(s.name);
    }
    return out;
}

/// Keeps the shown script when it is still there, or shows the first script.
void DvdPage::update_scripts() {
    if (project_.find_script(script_) == nullptr) {
        script_ = project_.scripts.empty() ? 0 : project_.scripts.front().id;
    }
    std::vector<std::string> names;
    usize index = 0;
    for (usize i = 0; i < project_.scripts.size(); ++i) {
        names.push_back(project_.scripts[i].name);
        if (project_.scripts[i].id == script_) {
            index = i;
        }
    }
    if (names.empty()) {
        names.emplace_back("No script");
    }
    script_list_->set_options(std::move(names));
    script_list_->set_selected(index);
    const auto* script = project_.find_script(script_);
    const std::string name = script != nullptr ? script->name : std::string();
    if (script_name_->text() != name) {
        script_name_->set_text(name);
    }
    script_editor_->show_script(project_, script_);
}

/// Makes the plan and encodes the titles on the worker thread. The worker keeps its own copy of the project.
void DvdPage::encode(const std::filesystem::path& folder) {
    if (encoding_ || previewing()) {
        return;
    }
    encoded_.clear();
    begin_job("Encoding", "Encoding the titles", path_to_utf8(folder));
    run_worker([this, project = project_, base = file_.parent_path(), folder] {
        auto plan = plan_dvd_encode(project, base, folder, {});
        if (!plan.ok()) {
            post_([this, error = plan.error()]() mutable { finish_encode(std::move(error)); });
            return;
        }
        /// Sends the part done and the title to the UI thread.
        auto progress = [this](const DvdProjectProgress& p) {
            const usize title = std::min(p.title + 1, p.titles);
            post_progress(static_cast<u64>(p.done), static_cast<u64>(p.total),
                          "Title " + std::to_string(title) + " of " + std::to_string(p.titles));
        };
        auto result = encode_dvd_plan(plan.value(), progress, &cancel_);
        post_([this, result = std::move(result)]() mutable { finish_encode(std::move(result)); });
    });
}

/// Keeps the files and shows the result: success, cancelled or the error.
void DvdPage::finish_encode(Result<std::vector<DvdTitleOutput>> result) {
    if (!end_job(result.ok() ? nullptr : &result.error(), "The encode was cancelled", "The titles were not encoded")) {
        return;
    }
    encoded_ = std::move(result).value();
    show_notice(ui::NoticeKind::success, "The titles are encoded",
                std::to_string(encoded_.size()) + " file(s) in " +
                    path_to_utf8(encoded_.empty() ? std::filesystem::path() : encoded_.front().file.parent_path()));
}

/// Paints the menu pages on the UI thread (the fonts of dc_ui are not thread-safe), then encodes and authors on the
/// worker thread with its own copy of the project.
void DvdPage::author(const std::filesystem::path& folder) {
    if (encoding_ || previewing()) {
        return;
    }
    const auto base = file_.parent_path();
    SurfacePagePainter painter(base);
    auto pages = paint_dvd_pages(project_, painter);
    if (!pages.ok()) {
        show_notice(ui::NoticeKind::error, "The menus could not be drawn", pages.error().message);
        return;
    }
    authored_.reset();
    begin_job("Encoding", "Making the VIDEO_TS folder", path_to_utf8(folder));
    run_worker([this, project = project_, base, folder, pages = std::move(pages).value()] {
        /// Sends the stage and the part done to the UI thread.
        auto progress = [this](const DvdAuthorProgress& p) {
            static constexpr const char* kStages[] = {"Titles", "Menus", "VIDEO_TS"};
            post_progress(p.done, p.total, kStages[static_cast<int>(p.stage)]);
        };
        auto result = author_dvd_project(project, base, folder, pages, {}, progress, &cancel_);
        post_([this, result = std::move(result)]() mutable { finish_author(std::move(result)); });
    });
}

/// Copies the video and saves the project on the worker, with the progress bar.
void DvdPage::import_folder(const std::filesystem::path& folder, const std::filesystem::path& file) {
    if (encoding_ || previewing()) {
        return;
    }
    begin_job("Importing", "Opening the VIDEO_TS folder", path_to_utf8(folder));
    run_worker([this, folder, file] {
        /// Sends the part of the video copied to the UI thread.
        auto progress = [this](u64 done, u64 total) {
            if (total == 0 || (done % 256 != 0 && done != total)) {
                return;
            }
            post_progress(done, total, "Importing");
        };
        auto result = import_dvd_folder(folder, file, progress, &cancel_);
        post_([this, result = std::move(result), file]() mutable { finish_import(std::move(result), file); });
    });
}

/// Opens the new project, then shows the counts and the first notes, or the error.
void DvdPage::finish_import(Result<DvdImportReport> result, const std::filesystem::path& file) {
    if (!end_job(result.ok() ? nullptr : &result.error(), "The import was cancelled",
                 "The VIDEO_TS folder could not be opened")) {
        return;
    }
    if (!open(file).ok()) {
        return;  // open() shows the error.
    }
    const auto& r = result.value();
    std::string text = std::to_string(r.titles) + " title(s) and " + std::to_string(r.menus) + " menu(s)";
    if (r.notes.empty()) {
        show_notice(ui::NoticeKind::success, "Opened the VIDEO_TS folder as " + path_to_utf8(file.filename()), text);
        return;
    }
    text += ". Not kept: " + r.notes.front();
    if (r.notes.size() > 1) {
        text += " (and " + std::to_string(r.notes.size() - 1) + " more)";
    }
    show_notice(ui::NoticeKind::warning, "Opened the VIDEO_TS folder as " + path_to_utf8(file.filename()), text);
}

/// Keeps the report and shows the result: success, cancelled or the error.
void DvdPage::finish_author(Result<DvdAuthorReport> result) {
    if (!end_job(result.ok() ? nullptr : &result.error(), "Making the VIDEO_TS folder was cancelled",
                 "The VIDEO_TS folder was not made")) {
        return;
    }
    authored_ = std::move(result).value();
    const auto folder = authored_->files.empty() ? std::filesystem::path() : authored_->files.front().parent_path();
    show_notice(ui::NoticeKind::success, "The VIDEO_TS folder is ready",
                std::to_string(authored_->files.size()) + " file(s), " +
                    std::to_string(authored_->sectors * 2048 / 1000000) + " MB in " + path_to_utf8(folder));
}

/// Writes the image on the worker thread. The label and the disc size come from the project.
void DvdPage::make_image(const std::filesystem::path& folder, const std::filesystem::path& image) {
    if (encoding_ || previewing()) {
        return;
    }
    imaged_.reset();
    begin_job("Image", "Making the disc image", path_to_utf8(image));
    DvdImageOptions options;
    options.label = dvd_volume_label(project_.name);
    options.disc = project_.disc;
    run_worker([this, folder, image, options] {
        /// Sends the part done to the UI thread.
        auto progress = [this](f64 part) { post_([this, part] { progress_->set_progress(static_cast<f32>(part)); }); };
        auto result = make_dvd_image(folder, image, options, progress, &cancel_);
        post_([this, result = std::move(result)]() mutable { finish_image(std::move(result)); });
    });
}

/// Keeps the report and shows the result: success with the size and the layer break, cancelled or the error.
void DvdPage::finish_image(Result<DvdImageReport> result) {
    if (!end_job(result.ok() ? nullptr : &result.error(), "Making the disc image was cancelled",
                 "The disc image was not made")) {
        return;
    }
    imaged_ = std::move(result).value();
    std::string text = std::to_string(imaged_->sectors * 2048 / 1000000) + " MB in " + path_to_utf8(imaged_->image);
    if (imaged_->layer_break > 0) {
        text += ", layer break at sector " + std::to_string(imaged_->layer_break);
    }
    show_notice(ui::NoticeKind::success, "The disc image is ready", text);
}

/// Shows the save dialog for the image, with the project name as the proposed file name.
void DvdPage::choose_image(const std::filesystem::path& folder) {
    choose_files(
        true, false, "Save the disc image", {{"Disc images", {"*.iso"}}},
        /// Makes the image in the chosen file.
        [this, folder](std::vector<std::filesystem::path> files) { make_image(folder, files.front()); },
        (file_.empty() ? project_.name : path_to_utf8(file_.stem())) + ".iso");
}

}  // namespace dc::dub::app
