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

namespace {

/// Gives the columns of the part list: the name and the kind.
std::vector<ui::Column> part_columns() {
    return {table_column("Part", 160, 1), table_column("Kind", 80, 0)};
}

/// The size of a new item: a box of the title safe area width under the title box.
constexpr dvd::Rect kNewItemRect{0.30, 0.45, 0.70, 0.53};

}  // namespace

/// Keeps the references, makes the widgets and starts a new NTSC 4:3 project.
DvdPage::DvdPage(ui::Root& root, Shell& shell, Poster post, AppSettings& settings)
    : PageBase(root, shell, std::move(post)), settings_(settings), model_(std::make_shared<ui::StringTableModel>()) {
    build();
    new_project("DVD", dvd::VideoStandard::ntsc, dvd::Aspect::standard);
}

/// Stops the encode before the widgets go.
DvdPage::~DvdPage() {
    stop_worker();
}

/// Lays out the page: the file row, the notices, the part list on the left, the canvas with its page and item rows
/// in the middle, and the issues at the bottom.
void DvdPage::build() {
    auto& page = shell_.page(Page::create_dvd_menus);
    page.set_gap(10.0f);

    auto& header = page.emplace<ui::Stack>(ui::Axis::horizontal, 10.0f);
    header.set_align(ui::Align::center);
    header.emplace<ui::Label>("DVD-Video menus", ui::TextRole::heading);
    header.emplace<ui::Label>("", ui::TextRole::caption).set_flex(1);
    auto& new_button = header.emplace<ui::Button>("New");
    new_button.on_click([this] { new_project("DVD", project_.standard, project_.aspect); });
    auto& open_button = header.emplace<ui::Button>("Open...");
    open_button.on_click([this] {
        choose_files(false, false, "Open a DVD project", {{"DVD projects", {"*.dubdvd"}}},
                     [this](std::vector<std::filesystem::path> files) { (void)open(files.front()); });
    });
    auto& save_button = header.emplace<ui::Button>("Save");
    save_button.on_click([this] {
        if (!file_.empty()) {
            (void)save(file_);
            return;
        }
        choose_files(true, false, "Save the DVD project", {{"DVD projects", {"*.dubdvd"}}},
                     [this](std::vector<std::filesystem::path> files) { (void)save(files.front()); });
    });
    auto& save_as_button = header.emplace<ui::Button>("Save as...");
    save_as_button.on_click([this] {
        choose_files(true, false, "Save the DVD project", {{"DVD projects", {"*.dubdvd"}}},
                     [this](std::vector<std::filesystem::path> files) { (void)save(files.front()); });
    });
    preview_button_ = &header.emplace<ui::Button>("Preview");
    preview_button_->on_click([this] { previewing() ? stop_preview() : start_preview(); });
    encode_button_ = &header.emplace<ui::Button>("Encode...");
    encode_button_->on_click([this] {
        choose_folder("Encode the titles into a folder", "Encode here",
                      [this](const std::filesystem::path& folder) { encode(folder); });
    });
    author_button_ = &header.emplace<ui::Button>("Make VIDEO_TS...");
    author_button_->on_click([this] {
        choose_folder("Make the VIDEO_TS folder of the disc in a folder", "Make here",
                      [this](const std::filesystem::path& folder) { author(folder); });
    });
    image_button_ = &header.emplace<ui::Button>("Make disc image...");
    /// Makes the image of the last VIDEO_TS folder, or asks for the folder first.
    image_button_->on_click([this] {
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
    edit_controls_.insert(edit_controls_.end(), {&new_button, &open_button, &import_button});

    for (const auto kind :
         {ui::NoticeKind::info, ui::NoticeKind::success, ui::NoticeKind::warning, ui::NoticeKind::error}) {
        auto& n = page.emplace<ui::Notice>(kind, "");
        n.set_visible(false);
        notices_.push_back(&n);
    }

    auto& body = page.emplace<ui::Stack>(ui::Axis::horizontal, 12.0f);
    body.set_flex(1);

    auto& left = body.emplace<ui::Stack>(ui::Axis::vertical, 8.0f);
    left.set_fixed_size({270.0f, 0.0f});
    part_table_ = &left.emplace<ui::Table>(part_columns(), model_, ui::SelectionMode::single);
    part_table_->set_flex(1);
    part_table_->on_selection_change([this] {
        const auto rows = part_table_->selected_rows();
        if (!rows.empty()) {
            select_part(rows.front());
        }
    });
    auto& add_row = left.emplace<ui::Stack>(ui::Axis::horizontal, 6.0f);
    auto& add_video_button = add_row.emplace<ui::Button>("Add video...");
    add_video_button.on_click([this] {
        choose_files(false, true, "Add video files",
                     {{"Video", {"*.mp4", "*.mkv", "*.mpg", "*.mpeg", "*.vob", "*.avi", "*.mov", "*.m2v"}}},
                     [this](std::vector<std::filesystem::path> files) {
                         for (const auto& f : files) {
                             add_video(f);
                         }
                     });
    });
    auto& add_slides_button = add_row.emplace<ui::Button>("Add slideshow...");
    add_slides_button.on_click([this] {
        choose_files(false, true, "Add pictures",
                     {{"Pictures", {"*.jpg", "*.jpeg", "*.png", "*.bmp", "*.tif", "*.tiff"}}},
                     [this](std::vector<std::filesystem::path> files) { add_slideshow(files); });
    });
    auto& chapter_row = left.emplace<ui::Stack>(ui::Axis::horizontal, 6.0f);
    chapter_time_ = &chapter_row.emplace<ui::TextField>("", "0:01:30");
    chapter_time_->set_flex(1);
    auto& chapter_button = chapter_row.emplace<ui::Button>("Add chapter");
    chapter_button.on_click([this] {
        if (!add_chapter(chapter_time_->text())) {
            show_notice(ui::NoticeKind::warning, "No chapter was added",
                        "Select a title and type a time such as 1:30 or 0:01:30.500.");
        }
    });
    auto& part_row = left.emplace<ui::Stack>(ui::Axis::horizontal, 6.0f);
    auto& scenes_button = part_row.emplace<ui::Button>("Scene menu");
    scenes_button.on_click([this] { add_scene_menu(); });
    auto& delete_part_button = part_row.emplace<ui::Button>("Delete part");
    delete_part_button.on_click([this] { delete_part(); });
    edit_controls_.insert(edit_controls_.end(), {part_table_, &add_video_button, &add_slides_button, chapter_time_,
                                                 &chapter_button, &scenes_button, &delete_part_button});

    auto& middle = body.emplace<ui::Stack>(ui::Axis::vertical, 8.0f);
    middle.set_flex(1);
    auto& page_row = middle.emplace<ui::Stack>(ui::Axis::horizontal, 6.0f);
    page_row.set_align(ui::Align::center);
    auto& previous_button = page_row.emplace<ui::Button>("Previous page");
    previous_button.on_click([this] { turn_page(-1); });
    page_label_ = &page_row.emplace<ui::Label>("", ui::TextRole::body);
    auto& next_button = page_row.emplace<ui::Button>("Next page");
    next_button.on_click([this] { turn_page(1); });
    auto& add_page_button = page_row.emplace<ui::Button>("Add page");
    add_page_button.on_click([this] { add_page(); });
    page_row.emplace<ui::Label>("", ui::TextRole::caption).set_flex(1);
    page_row.emplace<ui::Label>("Start script", ui::TextRole::body);
    start_script_ = &page_row.emplace<ui::Dropdown>(std::vector<std::string>{"None"});
    start_script_->on_change([this](usize option) { set_start_script(option); });

    view_ = &middle.emplace<DvdMenuView>();
    view_->set_flex(1);
    view_->on_edit([this] { changed(); });
    view_->on_select([this] { update_item_fields(); });
    view_->on_delete([this] { delete_item(); });
    view_->on_preview_change([this] { update_controls(); });

    auto& menu_row = middle.emplace<ui::Stack>(ui::Axis::horizontal, 6.0f);
    menu_row.set_align(ui::Align::center);
    auto& background_button = menu_row.emplace<ui::Button>("Background...");
    background_button.on_click([this] {
        choose_files(
            false, false, "Choose the background of the menu",
            {{"Pictures and videos",
              {"*.jpg", "*.jpeg", "*.png", "*.bmp", "*.tif", "*.tiff", "*.mp4", "*.mkv", "*.mpg", "*.mpeg", "*.vob",
               "*.avi", "*.mov", "*.m2v", "*.webm"}}},
            [this](std::vector<std::filesystem::path> files) { set_menu_background(path_to_utf8(files.front())); });
    });
    auto& no_background_button = menu_row.emplace<ui::Button>("No background");
    no_background_button.on_click([this] { set_menu_background(""); });
    auto& music_button = menu_row.emplace<ui::Button>("Music...");
    music_button.on_click([this] {
        choose_files(
            false, false, "Choose the music of the menu",
            {{"Audio",
              {"*.wav", "*.mp3", "*.flac", "*.ogg", "*.m4a", "*.aac", "*.wma", "*.opus", "*.aiff", "*.ac3", "*.mp2"}}},
            [this](std::vector<std::filesystem::path> files) { set_menu_music(path_to_utf8(files.front())); });
    });
    auto& no_music_button = menu_row.emplace<ui::Button>("No music");
    no_music_button.on_click([this] { set_menu_music(""); });
    menu_row.emplace<ui::Label>("Length", ui::TextRole::body);
    menu_length_ = &menu_row.emplace<ui::TextField>("", "auto");
    menu_length_->set_fixed_size({90.0f, 0.0f});
    menu_length_->on_change([this](const std::string& text) { (void)set_menu_length(text); });
    menu_media_ = &menu_row.emplace<ui::Label>("", ui::TextRole::caption);
    menu_media_->set_flex(1);
    edit_controls_.insert(edit_controls_.end(),
                          {&background_button, &no_background_button, &music_button, &no_music_button, menu_length_});

    auto& item_row = middle.emplace<ui::Stack>(ui::Axis::horizontal, 6.0f);
    item_row.set_align(ui::Align::center);
    auto& add_text_button = item_row.emplace<ui::Button>("Add text");
    add_text_button.on_click([this] { add_text(); });
    auto& add_button_button = item_row.emplace<ui::Button>("Add button");
    add_button_button.on_click([this] { add_button(); });
    auto& delete_item_button = item_row.emplace<ui::Button>("Delete item");
    delete_item_button.on_click([this] { delete_item(); });
    item_text_ = &item_row.emplace<ui::TextField>("", "Text or label");
    item_text_->set_flex(1);
    item_text_->on_change([this](const std::string& text) { set_item_text(text); });
    item_link_ = &item_row.emplace<ui::Dropdown>(std::vector<std::string>{"None"});
    item_link_->on_change([this](usize option) { set_item_link(option); });
    edit_controls_.insert(edit_controls_.end(),
                          {&previous_button, &next_button, &add_page_button, &add_text_button, &add_button_button,
                           &delete_item_button, item_text_, item_link_, start_script_});

    issues_label_ = &page.emplace<ui::Label>("", ui::TextRole::caption);
    issues_label_->set_wrap(true);

    auto& progress_row = page.emplace<ui::Stack>(ui::Axis::horizontal, 10.0f);
    progress_row.set_align(ui::Align::center);
    progress_ = &progress_row.emplace<ui::ProgressBar>(0.0f);
    progress_->set_flex(1);
    progress_text_ = &progress_row.emplace<ui::Label>("", ui::TextRole::caption);
    cancel_button_ = &progress_row.emplace<ui::Button>("Cancel");
    cancel_button_->on_click([this] { cancel_encode(); });
    build_program();
}

/// Lays out Create › DVD programming: the title, the script row (list, name, Add script, Delete script) and the
/// script editor.
void DvdPage::build_program() {
    auto& page = shell_.page(Page::create_dvd_program);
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
    file_.clear();
    reset_pictures();
    view_->set_project(&project_);
    changed();
    dirty_ = false;
    show_notice(ui::NoticeKind::info, "", "");
}

/// Reads the file with core and shows the main menu.
Result<void> DvdPage::open(const std::filesystem::path& file) {
    auto read = dvd::read_project(file);
    if (!read.ok()) {
        show_notice(ui::NoticeKind::error, "The DVD project could not be opened", read.error().message);
        return read.error();
    }
    stop_preview();
    project_ = std::move(read).value();
    file_ = file;
    reset_pictures();
    view_->set_project(&project_);
    changed();
    dirty_ = false;
    show_notice(ui::NoticeKind::success, "Opened " + path_to_utf8(file.filename()), "");
    return {};
}

/// Writes the file with core and keeps its path.
Result<void> DvdPage::save(const std::filesystem::path& file) {
    if (auto written = dvd::write_project(file, project_); !written.ok()) {
        show_notice(ui::NoticeKind::error, "The DVD project could not be saved", written.error().message);
        return written.error();
    }
    if (file_.parent_path() != file.parent_path()) {
        file_ = file;
        reset_pictures();  // Relative paths now start in the new folder.
    }
    file_ = file;
    dirty_ = false;
    show_notice(ui::NoticeKind::success, "Saved " + path_to_utf8(file.filename()), "");
    return {};
}

/// Adds the title and its button with the engine.
void DvdPage::add_video(const std::filesystem::path& video) {
    if (previewing()) {
        return;
    }
    const std::string name = path_to_utf8(video.stem());
    const u64 id = dvd::add_video_title(project_, name, path_to_utf8(video));
    if (!project_.menus.empty()) {
        add_menu_button(project_, project_.menus.front().id, name, {dvd::LinkKind::title, id});
    }
    changed();
}

/// Adds the slideshow and its button with the engine.
void DvdPage::add_slideshow(const std::vector<std::filesystem::path>& pictures) {
    if (previewing()) {
        return;
    }
    if (pictures.empty()) {
        return;
    }
    std::vector<std::string> paths;
    for (const auto& p : pictures) {
        paths.push_back(path_to_utf8(p));
    }
    const std::string name = "Slideshow " + std::to_string(project_.titles.size() + 1);
    const u64 id = dvd::add_slideshow(project_, name, paths);
    if (!project_.menus.empty()) {
        add_menu_button(project_, project_.menus.front().id, name, {dvd::LinkKind::title, id});
    }
    changed();
}

/// Reads the time and adds the chapter to the selected title.
bool DvdPage::add_chapter(const std::string& time) {
    if (previewing()) {
        return false;
    }
    const u64 title = selected_title();
    const auto ticks = parse_dvd_time(time);
    if (title == 0 || !ticks || dvd::add_chapter(project_, title, *ticks) == 0) {
        return false;
    }
    changed();
    return true;
}

/// Makes the menu and its button with the engine, and shows the menu.
void DvdPage::add_scene_menu() {
    if (previewing()) {
        return;
    }
    const u64 title = selected_title();
    if (title == 0) {
        show_notice(ui::NoticeKind::warning, "Select a title first", "The scene menu gets a button for each chapter.");
        return;
    }
    const u64 menu = dub::add_scene_menu(project_, title);
    if (!project_.menus.empty()) {
        add_menu_button(project_, project_.menus.front().id, "Scenes", {dvd::LinkKind::menu, menu});
    }
    changed();
    view_->show_page(menu, 0);
    update_controls();
}

/// Removes the part with core. The first menu is the main menu and stays.
void DvdPage::delete_part() {
    if (previewing()) {
        return;
    }
    const auto rows = part_table_->selected_rows();
    if (rows.empty() || rows.front() >= parts_.size()) {
        return;
    }
    const Part part = parts_[rows.front()];
    if (part.kind == Part::Kind::menu && !project_.menus.empty() && project_.menus.front().id == part.id) {
        show_notice(ui::NoticeKind::warning, "The main menu stays", "A DVD project needs its first menu.");
        return;
    }
    dvd::remove_part(project_, part.id);
    if (view_->menu() == part.id) {
        view_->show_page(project_.menus.empty() ? 0 : project_.menus.front().id, 0);
    }
    changed();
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

/// Gives the canvas a new picture cache and a new video frame reader for the folder of the project file.
void DvdPage::reset_pictures() {
    pictures_ = std::make_unique<PictureCache>(file_.parent_path());
    view_->set_pictures(pictures_.get());
    frames_ = std::make_unique<DvdVideoFrames>(file_.parent_path(), post_, [this] {
        /// Draws the canvas again with the frames that were read.
        if (view_->root() != nullptr) {
            view_->root()->context().invalidate();
        }
    });
    view_->set_video_frames(frames_.get());
}

/// Sets the background of the shown menu.
void DvdPage::set_menu_background(const std::string& path) {
    auto* menu = project_.find_menu(view_->menu());
    if (previewing() || menu == nullptr || menu->background == path) {
        return;
    }
    menu->background = path;
    changed();
}

/// Sets the music of the shown menu.
void DvdPage::set_menu_music(const std::string& path) {
    auto* menu = project_.find_menu(view_->menu());
    if (previewing() || menu == nullptr || menu->music == path) {
        return;
    }
    menu->music = path;
    changed();
}

/// Reads the length with the engine; a bad text leaves the menu as it is.
bool DvdPage::set_menu_length(const std::string& text) {
    auto* menu = project_.find_menu(view_->menu());
    if (previewing() || menu == nullptr) {
        return false;
    }
    const s64 before = menu->length;
    if (!dub::set_dvd_menu_length(*menu, text).ok()) {
        return false;
    }
    if (menu->length != before) {
        changed();
    }
    return true;
}

/// Names the background (with "video, loops" for a video) and the music, by their file names.
std::string DvdPage::menu_media_text() const {
    const auto* menu = project_.find_menu(view_->menu());
    if (menu == nullptr) {
        return {};
    }
    /// Gives the file name of a path, or "none".
    auto name = [](const std::string& path) {
        return path.empty() ? std::string("none") : path_to_utf8(std::filesystem::path(path).filename());
    };
    return "Background: " + name(menu->background) +
           (dub::dvd_is_video_file(menu->background) ? " (video, loops)" : "") + ", music: " + name(menu->music);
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

/// Appends a page with the title texts of the first page.
void DvdPage::add_page() {
    if (previewing()) {
        return;
    }
    auto* menu = project_.find_menu(view_->menu());
    if (menu == nullptr) {
        return;
    }
    dvd::MenuPage page;
    for (const auto& item : menu->pages.front().items) {
        if (const auto* text = std::get_if<dvd::TextItem>(&item.content); text != nullptr && text->title) {
            page.items.push_back(dvd::MenuItem{project_.new_id(), item.rect, *text});
        }
    }
    menu->pages.push_back(std::move(page));
    view_->show_page(menu->id, static_cast<u32>(menu->pages.size() - 1));
    changed();
}

/// Shows the next or the previous page when there is one.
void DvdPage::turn_page(int step) {
    const auto* menu = project_.find_menu(view_->menu());
    if (menu == nullptr) {
        return;
    }
    const s64 next = static_cast<s64>(view_->page()) + step;
    if (next >= 0 && next < static_cast<s64>(menu->pages.size())) {
        view_->show_page(menu->id, static_cast<u32>(next));
        update_controls();
    }
}

/// Adds a text item in the style of the default theme.
void DvdPage::add_text() {
    if (previewing()) {
        return;
    }
    auto* menu = project_.find_menu(view_->menu());
    if (menu == nullptr || view_->page() >= menu->pages.size()) {
        return;
    }
    dvd::TextItem text;
    text.text = "Text";
    text.style = theme_button_style();
    const u64 id = project_.new_id();
    menu->pages[view_->page()].items.push_back(dvd::MenuItem{id, kNewItemRect, std::move(text)});
    view_->select(id);
    changed();
}

/// Adds a button in the style of the default theme.
void DvdPage::add_button() {
    if (previewing()) {
        return;
    }
    auto* menu = project_.find_menu(view_->menu());
    if (menu == nullptr || view_->page() >= menu->pages.size()) {
        return;
    }
    dvd::ButtonItem button;
    button.label = "Button";
    button.style = theme_button_style();
    const u64 id = project_.new_id();
    menu->pages[view_->page()].items.push_back(dvd::MenuItem{id, kNewItemRect, std::move(button)});
    view_->select(id);
    changed();
}

/// Removes the selected item from the shown page.
void DvdPage::delete_item() {
    if (previewing()) {
        return;
    }
    auto* menu = project_.find_menu(view_->menu());
    const u64 id = view_->selected();
    if (menu == nullptr || id == 0 || view_->page() >= menu->pages.size()) {
        return;
    }
    auto& items = menu->pages[view_->page()].items;
    items.erase(std::remove_if(items.begin(), items.end(),
                               [id](const dvd::MenuItem& item) {
                                   /// Compares the id of one item.
                                   return item.id == id;
                               }),
                items.end());
    view_->select(0);
    changed();
}

/// Changes the text of a text item or the label of a button.
void DvdPage::set_item_text(const std::string& text) {
    if (previewing()) {
        return;
    }
    auto* menu = project_.find_menu(view_->menu());
    if (menu == nullptr || view_->page() >= menu->pages.size()) {
        return;
    }
    for (auto& item : menu->pages[view_->page()].items) {
        if (item.id != view_->selected()) {
            continue;
        }
        if (auto* t = std::get_if<dvd::TextItem>(&item.content)) {
            t->text = text;
        } else if (auto* b = item.button()) {
            b->label = text;
        } else {
            return;
        }
        changed();
        return;
    }
}

/// Sets the link of the selected button.
void DvdPage::set_item_link(usize option) {
    if (previewing()) {
        return;
    }
    const auto targets = dub::dvd_link_choices(project_);
    auto* menu = project_.find_menu(view_->menu());
    if (option >= targets.size() || menu == nullptr || view_->page() >= menu->pages.size()) {
        return;
    }
    for (auto& item : menu->pages[view_->page()].items) {
        if (item.id == view_->selected() && item.button() != nullptr) {
            item.button()->link = targets[option].link;
            changed();
            return;
        }
    }
}

/// Makes a player of the project and shows it on the canvas.
void DvdPage::start_preview() {
    if (previewing() || encoding_) {
        return;
    }
    player_ = std::make_unique<dvd::Player>(project_);
    player_->start();
    view_->set_player(player_.get());
    preview_button_->set_text("Stop preview");
    show_notice(ui::NoticeKind::info, "Preview",
                "The arrow keys move between the buttons, Enter presses a button, and Esc is the menu key.");
    update_controls();
    root_.set_focus(view_);
}

/// Takes the player from the canvas and shows the menu that it showed.
void DvdPage::stop_preview() {
    if (!previewing()) {
        return;
    }
    const u64 menu = view_->menu();
    const u32 page = view_->page();
    view_->set_player(nullptr);
    player_.reset();
    view_->show_page(menu, page);
    preview_button_->set_text("Preview");
    show_notice(ui::NoticeKind::info, "", "");
    update_controls();
}

/// Shows a menu on the canvas.
void DvdPage::select_part(usize row) {
    if (row >= parts_.size()) {
        return;
    }
    if (!part_table_->is_selected(row)) {
        part_table_->preselect(row);
    }
    if (parts_[row].kind == Part::Kind::menu && parts_[row].id != view_->menu()) {
        view_->show_page(parts_[row].id, 0);
    }
    update_controls();
}

/// Gives the names of the link choices of a button.
std::vector<std::string> DvdPage::link_options() const {
    std::vector<std::string> out;
    for (const auto& c : dub::dvd_link_choices(project_)) {
        out.push_back(c.name);
    }
    return out;
}

/// Runs the rules check, and shows the parts, the fields and the issues again.
void DvdPage::changed() {
    dirty_ = true;
    issues_ = dvd::check_project(project_);
    std::string text;
    for (const auto& issue : issues_) {
        text += (issue.severity == dvd::Severity::error ? "Error: " : "Warning: ") + issue.message + "\n";
    }
    issues_label_->set_text(text.empty() ? "The rules check finds no problems." : text);
    update_parts();
    update_item_fields();
    update_controls();
}

/// Lists the menus, the titles and the playlists, and keeps the selected row.
void DvdPage::update_parts() {
    const auto rows_before = part_table_->selected_rows();
    const std::optional<Part> kept = rows_before.empty() || rows_before.front() >= parts_.size()
                                         ? std::nullopt
                                         : std::optional<Part>(parts_[rows_before.front()]);
    parts_.clear();
    std::vector<std::vector<std::string>> rows;
    for (const auto& m : project_.menus) {
        parts_.push_back({Part::Kind::menu, m.id});
        rows.push_back({m.name, "Menu"});
    }
    for (const auto& t : project_.titles) {
        parts_.push_back({Part::Kind::title, t.id});
        rows.push_back(
            {t.name, t.clips.size() == 1 && t.clips.front().kind == dvd::ClipKind::video ? "Title" : "Slideshow"});
    }
    for (const auto& l : project_.playlists) {
        parts_.push_back({Part::Kind::playlist, l.id});
        rows.push_back({l.name, "Playlist"});
    }
    model_->set_rows(std::move(rows));
    part_table_->rows_changed(root_.context());
    if (kept) {
        for (usize i = 0; i < parts_.size(); ++i) {
            if (parts_[i].id == kept->id) {
                part_table_->preselect(i);
            }
        }
    }
    item_link_->set_options(link_options());
    start_script_->set_options(start_script_options());
    update_scripts();
    root_.context().invalidate();
}

/// Puts the text or label and the link of the selected item in the fields.
void DvdPage::update_item_fields() {
    const auto* menu = project_.find_menu(view_->menu());
    const dvd::MenuItem* item = nullptr;
    if (menu != nullptr && view_->page() < menu->pages.size()) {
        for (const auto& i : menu->pages[view_->page()].items) {
            if (i.id == view_->selected()) {
                item = &i;
            }
        }
    }
    std::string text;
    usize link = 0;
    if (item != nullptr) {
        if (const auto* t = std::get_if<dvd::TextItem>(&item->content)) {
            text = t->text;
        } else if (const auto* b = item->button()) {
            text = b->label;
            const auto targets = dub::dvd_link_choices(project_);
            const auto it = std::find_if(targets.begin(), targets.end(),
                                         /// Compares the link of one choice.
                                         [b](const dub::DvdLinkChoice& c) { return c.link == b->link; });
            link = it == targets.end() ? 0 : static_cast<usize>(it - targets.begin());
        }
    }
    if (item_text_->text() != text) {
        item_text_->set_text(text);
    }
    item_link_->set_selected(link);
    item_text_->set_enabled(item != nullptr && !previewing());
    item_link_->set_enabled(item != nullptr && item->button() != nullptr && !previewing());
}

/// Shows the page number, and turns the edit controls off during the preview.
void DvdPage::update_controls() {
    const auto* menu = project_.find_menu(view_->menu());
    page_label_->set_text(menu == nullptr ? "No menu"
                                          : menu->name + ", page " + std::to_string(view_->page() + 1) + " of " +
                                                std::to_string(menu->pages.size()));
    usize start = 0;
    if (menu != nullptr) {
        for (usize i = 0; i < project_.scripts.size(); ++i) {
            if (project_.scripts[i].id == menu->start_script) {
                start = i + 1;
            }
        }
    }
    start_script_->set_selected(start);
    menu_media_->set_text(menu_media_text());
    if (menu != nullptr && !menu_length_->focused()) {
        const std::string length = menu->length > 0 ? dub::dvd_menu_length_text(*menu) : std::string();
        if (menu_length_->text() != length) {
            menu_length_->set_text(length);
        }
    }
    for (auto* w : edit_controls_) {
        w->set_enabled(!previewing() && !encoding_);
    }
    preview_button_->set_enabled(!encoding_);
    encode_button_->set_enabled(!encoding_ && !previewing());
    author_button_->set_enabled(!encoding_ && !previewing());
    image_button_->set_enabled(!encoding_ && !previewing());
    cancel_button_->set_enabled(encoding_);
    update_item_fields();
    relayout();
}

/// Makes the plan and encodes the titles on the worker thread. The worker keeps its own copy of the project.
void DvdPage::encode(const std::filesystem::path& folder) {
    if (encoding_ || previewing()) {
        return;
    }
    encoding_ = true;
    encoded_.clear();
    progress_->set_progress(0.0f);
    progress_text_->set_text("Encoding");
    show_notice(ui::NoticeKind::info, "Encoding the titles", path_to_utf8(folder));
    update_controls();
    run_worker([this, project = project_, base = file_.parent_path(), folder] {
        auto plan = plan_dvd_encode(project, base, folder, {});
        if (!plan.ok()) {
            post_([this, error = plan.error()]() mutable { finish_encode(std::move(error)); });
            return;
        }
        /// Sends the part done and the title to the UI thread.
        auto progress = [this](const DvdProjectProgress& p) {
            const f32 part = p.total > 0 ? static_cast<f32>(p.done) / static_cast<f32>(p.total) : 0.0f;
            const usize title = std::min(p.title + 1, p.titles);
            post_([this, part, title, titles = p.titles] {
                progress_->set_progress(part);
                progress_text_->set_text("Title " + std::to_string(title) + " of " + std::to_string(titles));
            });
        };
        auto result = encode_dvd_plan(plan.value(), progress, &cancel_);
        post_([this, result = std::move(result)]() mutable { finish_encode(std::move(result)); });
    });
}

/// Sets the cancel flag of the worker.
void DvdPage::cancel_encode() {
    if (encoding_) {
        cancel_job();
    }
}

/// Keeps the files and shows the result: success, cancelled or the error.
void DvdPage::finish_encode(Result<std::vector<DvdTitleOutput>> result) {
    encoding_ = false;
    if (result.ok()) {
        encoded_ = std::move(result).value();
        progress_->set_progress(1.0f);
        progress_text_->set_text("Done");
        show_notice(ui::NoticeKind::success, "The titles are encoded",
                    std::to_string(encoded_.size()) + " file(s) in " +
                        path_to_utf8(encoded_.empty() ? std::filesystem::path() : encoded_.front().file.parent_path()));
    } else {
        const bool cancelled = result.error().code == ErrorCode::conflict && cancel_.load();
        progress_->set_progress(0.0f);
        progress_text_->set_text("");
        show_notice(cancelled ? ui::NoticeKind::warning : ui::NoticeKind::error,
                    cancelled ? "The encode was cancelled" : "The titles were not encoded", result.error().message);
    }
    update_controls();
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
    encoding_ = true;
    authored_.reset();
    progress_->set_progress(0.0f);
    progress_text_->set_text("Encoding");
    show_notice(ui::NoticeKind::info, "Making the VIDEO_TS folder", path_to_utf8(folder));
    update_controls();
    run_worker([this, project = project_, base, folder, pages = std::move(pages).value()] {
        /// Sends the stage and the part done to the UI thread.
        auto progress = [this](const DvdAuthorProgress& p) {
            static constexpr const char* kStages[] = {"Titles", "Menus", "VIDEO_TS"};
            const f32 part = p.total > 0 ? static_cast<f32>(p.done) / static_cast<f32>(p.total) : 0.0f;
            post_([this, part, stage = kStages[static_cast<int>(p.stage)]] {
                progress_->set_progress(part);
                progress_text_->set_text(stage);
            });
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
    encoding_ = true;
    progress_->set_progress(0.0f);
    progress_text_->set_text("Importing");
    show_notice(ui::NoticeKind::info, "Opening the VIDEO_TS folder", path_to_utf8(folder));
    update_controls();
    run_worker([this, folder, file] {
        /// Sends the part of the video copied to the UI thread.
        auto progress = [this](u64 done, u64 total) {
            if (total == 0 || (done % 256 != 0 && done != total)) {
                return;
            }
            const f32 part = static_cast<f32>(done) / static_cast<f32>(total);
            post_([this, part] { progress_->set_progress(part); });
        };
        auto result = import_dvd_folder(folder, file, progress, &cancel_);
        post_([this, result = std::move(result), file]() mutable { finish_import(std::move(result), file); });
    });
}

/// Opens the new project, then shows the counts and the first notes, or the error.
void DvdPage::finish_import(Result<DvdImportReport> result, const std::filesystem::path& file) {
    encoding_ = false;
    if (!result.ok()) {
        const bool cancelled = result.error().code == ErrorCode::conflict && cancel_.load();
        progress_->set_progress(0.0f);
        progress_text_->set_text("");
        show_notice(cancelled ? ui::NoticeKind::warning : ui::NoticeKind::error,
                    cancelled ? "The import was cancelled" : "The VIDEO_TS folder could not be opened",
                    result.error().message);
        update_controls();
        return;
    }
    progress_->set_progress(1.0f);
    progress_text_->set_text("Done");
    update_controls();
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
    encoding_ = false;
    if (result.ok()) {
        authored_ = std::move(result).value();
        progress_->set_progress(1.0f);
        progress_text_->set_text("Done");
        const auto folder = authored_->files.empty() ? std::filesystem::path() : authored_->files.front().parent_path();
        show_notice(ui::NoticeKind::success, "The VIDEO_TS folder is ready",
                    std::to_string(authored_->files.size()) + " file(s), " +
                        std::to_string(authored_->sectors * 2048 / 1000000) + " MB in " + path_to_utf8(folder));
    } else {
        const bool cancelled = result.error().code == ErrorCode::conflict && cancel_.load();
        progress_->set_progress(0.0f);
        progress_text_->set_text("");
        show_notice(cancelled ? ui::NoticeKind::warning : ui::NoticeKind::error,
                    cancelled ? "Making the VIDEO_TS folder was cancelled" : "The VIDEO_TS folder was not made",
                    result.error().message);
    }
    update_controls();
}

/// Writes the image on the worker thread. The label and the disc size come from the project.
void DvdPage::make_image(const std::filesystem::path& folder, const std::filesystem::path& image) {
    if (encoding_ || previewing()) {
        return;
    }
    encoding_ = true;
    imaged_.reset();
    progress_->set_progress(0.0f);
    progress_text_->set_text("Image");
    show_notice(ui::NoticeKind::info, "Making the disc image", path_to_utf8(image));
    update_controls();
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
    encoding_ = false;
    if (result.ok()) {
        imaged_ = std::move(result).value();
        progress_->set_progress(1.0f);
        progress_text_->set_text("Done");
        std::string text = std::to_string(imaged_->sectors * 2048 / 1000000) + " MB in " + path_to_utf8(imaged_->image);
        if (imaged_->layer_break > 0) {
            text += ", layer break at sector " + std::to_string(imaged_->layer_break);
        }
        show_notice(ui::NoticeKind::success, "The disc image is ready", text);
    } else {
        const bool cancelled = result.error().code == ErrorCode::conflict && cancel_.load();
        progress_->set_progress(0.0f);
        progress_text_->set_text("");
        show_notice(cancelled ? ui::NoticeKind::warning : ui::NoticeKind::error,
                    cancelled ? "Making the disc image was cancelled" : "The disc image was not made",
                    result.error().message);
    }
    update_controls();
}

/// Shows the save dialog for the image, with the project name as the proposed file name.
void DvdPage::choose_image(const std::filesystem::path& folder) {
    choose_files(
        true, false, "Save the disc image", {{"Disc images", {"*.iso"}}},
        /// Makes the image in the chosen file.
        [this, folder](std::vector<std::filesystem::path> files) { make_image(folder, files.front()); },
        (file_.empty() ? project_.name : path_to_utf8(file_.stem())) + ".iso");
}

/// Shows the folder dialog, starting in the folder of the project, and calls the function with the chosen folder.
void DvdPage::choose_folder(const std::string& title, const std::string& accept,
                            std::function<void(const std::filesystem::path&)> then) {
    ui::FileDialogOptions options;
    options.mode = ui::FileDialogMode::folder;
    options.title = title;
    options.accept_label = accept;
    options.folder = file_.empty() ? settings_.output_dir : file_.parent_path();
    ui::show_file_dialog(root_.context(), std::move(options),
                         [this, then = std::move(then)](ui::FileDialogResult result) {
                             if (result.status == ui::FileDialogStatus::failed) {
                                 show_notice(ui::NoticeKind::error, "The file dialog failed", result.message);
                             }
                             if (result.status == ui::FileDialogStatus::chosen && !result.paths.empty()) {
                                 then(result.paths.front());
                             }
                         });
}

/// Gives the title of the selected row.
u64 DvdPage::selected_title() const {
    const auto rows = part_table_->selected_rows();
    if (rows.empty() || rows.front() >= parts_.size() || parts_[rows.front()].kind != Part::Kind::title) {
        return 0;
    }
    return parts_[rows.front()].id;
}

/// Shows the file dialog in open or save mode and gives the chosen files to the function.
void DvdPage::choose_files(bool save, bool many, const std::string& title, std::vector<ui::FileFilter> filters,
                           std::function<void(std::vector<std::filesystem::path>)> then, std::string file_name) {
    ui::FileDialogOptions options;
    options.mode = save ? ui::FileDialogMode::save : ui::FileDialogMode::open;
    options.title = title;
    options.multiple = many;
    options.filters = std::move(filters);
    options.folder = file_.empty() ? settings_.output_dir : file_.parent_path();
    if (save) {
        options.file_name =
            file_name.empty() ? (file_.empty() ? project_.name : path_to_utf8(file_.stem())) + ".dubdvd" : file_name;
    }
    ui::show_file_dialog(root_.context(), std::move(options),
                         [this, then = std::move(then)](ui::FileDialogResult result) {
                             if (result.status == ui::FileDialogStatus::failed) {
                                 show_notice(ui::NoticeKind::error, "The file dialog failed", result.message);
                             }
                             if (result.status == ui::FileDialogStatus::chosen && !result.paths.empty()) {
                                 then(std::move(result.paths));
                             }
                         });
}

}  // namespace dc::dub::app
