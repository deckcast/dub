// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "video_project_page.hpp"

#include <deckcast/base/path.hpp>
#include <deckcast/dub/dvd_project.hpp>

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

/// Keeps the references and the texts. The page of the disc type calls build() and new content later, because they use
/// its own functions.
VideoProjectPage::VideoProjectPage(ui::Root& root, Shell& shell, Poster post, AppSettings& settings, Page page,
                                   Texts texts)
    : PageBase(root, shell, std::move(post)),
      settings_(settings),
      texts_(std::move(texts)),
      page_(page),
      model_(std::make_shared<ui::StringTableModel>()) {}

/// Lays out the page: the file row, the notices, the part list on the left, the canvas with its page and item rows
/// in the middle, and the issues at the bottom.
void VideoProjectPage::build() {
    auto& page = shell_.page(page_);
    page.set_gap(10.0f);

    auto& header = page.emplace<ui::Stack>(ui::Axis::horizontal, 10.0f);
    header.set_align(ui::Align::center);
    header.emplace<ui::Label>(texts_.heading, ui::TextRole::heading);
    header.emplace<ui::Label>("", ui::TextRole::caption).set_flex(1);
    auto& new_button = header.emplace<ui::Button>("New");
    new_button.on_click([this] { start_new(); });
    auto& open_button = header.emplace<ui::Button>("Open...");
    open_button.on_click([this] {
        choose_files(false, false, "Open a " + texts_.project, {{texts_.project + "s", {"*" + texts_.extension}}},
                     [this](std::vector<std::filesystem::path> files) { (void)open(files.front()); });
    });
    auto& save_button = header.emplace<ui::Button>("Save");
    save_button.on_click([this] {
        if (!file_.empty()) {
            (void)save(file_);
            return;
        }
        choose_files(true, false, "Save the " + texts_.project, {{texts_.project + "s", {"*" + texts_.extension}}},
                     [this](std::vector<std::filesystem::path> files) { (void)save(files.front()); });
    });
    auto& save_as_button = header.emplace<ui::Button>("Save as...");
    save_as_button.on_click([this] {
        choose_files(true, false, "Save the " + texts_.project, {{texts_.project + "s", {"*" + texts_.extension}}},
                     [this](std::vector<std::filesystem::path> files) { (void)save(files.front()); });
    });
    preview_button_ = &header.emplace<ui::Button>("Preview");
    preview_button_->on_click([this] { previewing() ? stop_preview() : start_preview(); });
    build_actions(header);
    edit_controls_.insert(edit_controls_.end(), {&new_button, &open_button});

    for (const auto kind :
         {ui::NoticeKind::info, ui::NoticeKind::success, ui::NoticeKind::warning, ui::NoticeKind::error}) {
        auto& n = page.emplace<ui::Notice>(kind, "");
        n.set_visible(false);
        notices_.push_back(&n);
    }

    build_settings(page);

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
    build_page_row(page_row);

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
    edit_controls_.insert(edit_controls_.end(), {&previous_button, &next_button, &add_page_button, &add_text_button,
                                                 &add_button_button, &delete_item_button, item_text_, item_link_});

    issues_label_ = &page.emplace<ui::Label>("", ui::TextRole::caption);
    issues_label_->set_wrap(true);

    auto& progress_row = page.emplace<ui::Stack>(ui::Axis::horizontal, 10.0f);
    progress_row.set_align(ui::Align::center);
    progress_ = &progress_row.emplace<ui::ProgressBar>(0.0f);
    progress_->set_flex(1);
    progress_text_ = &progress_row.emplace<ui::Label>("", ui::TextRole::caption);
    cancel_button_ = &progress_row.emplace<ui::Button>("Cancel");
    cancel_button_->on_click([this] { cancel_encode(); });
}

/// Shows the new project on the canvas and in the lists. It has no changes yet.
void VideoProjectPage::show_project() {
    reset_pictures();
    view_->set_project(&project_);
    changed();
    dirty_ = false;
}

/// Forgets the file, then shows the project.
void VideoProjectPage::show_new_project() {
    file_.clear();
    show_project();
    show_notice(ui::NoticeKind::info, "", "");
}

/// Reads the file and shows the main menu.
Result<void> VideoProjectPage::open(const std::filesystem::path& file) {
    stop_preview();
    if (auto read = read_file(file); !read.ok()) {
        show_notice(ui::NoticeKind::error, "The " + texts_.project + " could not be opened", read.error().message);
        return read.error();
    }
    file_ = file;
    show_project();
    show_notice(ui::NoticeKind::success, "Opened " + path_to_utf8(file.filename()), "");
    return {};
}

/// Writes the file and keeps its path.
Result<void> VideoProjectPage::save(const std::filesystem::path& file) {
    if (auto written = write_file(file); !written.ok()) {
        show_notice(ui::NoticeKind::error, "The " + texts_.project + " could not be saved", written.error().message);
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
void VideoProjectPage::add_video(const std::filesystem::path& video) {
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
void VideoProjectPage::add_slideshow(const std::vector<std::filesystem::path>& pictures) {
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
bool VideoProjectPage::add_chapter(const std::string& time) {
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
void VideoProjectPage::add_scene_menu() {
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
void VideoProjectPage::delete_part() {
    if (previewing()) {
        return;
    }
    const auto rows = part_table_->selected_rows();
    if (rows.empty() || rows.front() >= parts_.size()) {
        return;
    }
    const Part part = parts_[rows.front()];
    if (part.kind == Part::Kind::menu && !project_.menus.empty() && project_.menus.front().id == part.id) {
        show_notice(ui::NoticeKind::warning, "The main menu stays", "A project needs its first menu.");
        return;
    }
    dvd::remove_part(project_, part.id);
    if (view_->menu() == part.id) {
        view_->show_page(project_.menus.empty() ? 0 : project_.menus.front().id, 0);
    }
    changed();
}

/// Gives the canvas a new picture cache and a new video frame reader for the folder of the project file.
void VideoProjectPage::reset_pictures() {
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
void VideoProjectPage::set_menu_background(const std::string& path) {
    auto* menu = project_.find_menu(view_->menu());
    if (previewing() || menu == nullptr || menu->background == path) {
        return;
    }
    menu->background = path;
    changed();
}

/// Sets the music of the shown menu.
void VideoProjectPage::set_menu_music(const std::string& path) {
    auto* menu = project_.find_menu(view_->menu());
    if (previewing() || menu == nullptr || menu->music == path) {
        return;
    }
    menu->music = path;
    changed();
}

/// Reads the length with the engine; a bad text leaves the menu as it is.
bool VideoProjectPage::set_menu_length(const std::string& text) {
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
std::string VideoProjectPage::menu_media_text() const {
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

/// Appends a page with the title texts of the first page.
void VideoProjectPage::add_page() {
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
void VideoProjectPage::turn_page(int step) {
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
void VideoProjectPage::add_text() {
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
void VideoProjectPage::add_button() {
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
void VideoProjectPage::delete_item() {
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
void VideoProjectPage::set_item_text(const std::string& text) {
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
void VideoProjectPage::set_item_link(usize option) {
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

/// Makes the player of the disc type and shows it on the canvas.
void VideoProjectPage::start_preview() {
    if (previewing() || encoding_) {
        return;
    }
    preview_ = make_preview();
    view_->set_project(&preview_->project());
    view_->set_preview(preview_.get());
    preview_button_->set_text("Stop preview");
    show_notice(ui::NoticeKind::info, "Preview", preview_->help());
    update_controls();
    root_.set_focus(view_);
}

/// Takes the player from the canvas and shows the menu that it showed.
void VideoProjectPage::stop_preview() {
    if (!previewing()) {
        return;
    }
    const u64 menu = view_->menu();
    const u32 page = view_->page();
    view_->set_project(&project_);
    preview_.reset();
    view_->show_page(menu, page);
    preview_button_->set_text("Preview");
    show_notice(ui::NoticeKind::info, "", "");
    update_controls();
}

/// Shows a menu on the canvas.
void VideoProjectPage::select_part(usize row) {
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
std::vector<std::string> VideoProjectPage::link_options() const {
    std::vector<std::string> out;
    for (const auto& c : dub::dvd_link_choices(project_)) {
        out.push_back(c.name);
    }
    return out;
}

/// Runs the rules check, and shows the parts, the fields and the issues again.
void VideoProjectPage::changed() {
    dirty_ = true;
    issues_ = check();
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
void VideoProjectPage::update_parts() {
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
    parts_changed();
    root_.context().invalidate();
}

/// Puts the text or label and the link of the selected item in the fields.
void VideoProjectPage::update_item_fields() {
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
void VideoProjectPage::update_controls() {
    const auto* menu = project_.find_menu(view_->menu());
    page_label_->set_text(menu == nullptr ? "No menu"
                                          : menu->name + ", page " + std::to_string(view_->page() + 1) + " of " +
                                                std::to_string(menu->pages.size()));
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
    cancel_button_->set_enabled(encoding_);
    update_item_fields();
    controls_changed();
    relayout();
}

/// Shows the start of the job and turns the controls off.
void VideoProjectPage::begin_job(const std::string& stage, const std::string& title, const std::string& detail) {
    encoding_ = true;
    progress_->set_progress(0.0f);
    progress_text_->set_text(stage);
    show_notice(ui::NoticeKind::info, title, detail);
    update_controls();
}

/// Posts the part done and the stage.
void VideoProjectPage::post_progress(u64 done, u64 total, std::string stage) {
    const f32 part = total > 0 ? static_cast<f32>(done) / static_cast<f32>(total) : 0.0f;
    post_([this, part, stage = std::move(stage)] {
        progress_->set_progress(part);
        progress_text_->set_text(stage);
    });
}

/// Shows the full bar, or an empty bar with the error.
bool VideoProjectPage::end_job(const Error* error, const std::string& cancelled, const std::string& failed) {
    encoding_ = false;
    progress_->set_progress(error == nullptr ? 1.0f : 0.0f);
    progress_text_->set_text(error == nullptr ? "Done" : "");
    if (error != nullptr) {
        const bool stopped = error->code == ErrorCode::conflict && cancel_.load();
        show_notice(stopped ? ui::NoticeKind::warning : ui::NoticeKind::error, stopped ? cancelled : failed,
                    error->message);
    }
    update_controls();
    return error == nullptr;
}

/// Sets the cancel flag of the worker.
void VideoProjectPage::cancel_encode() {
    if (encoding_) {
        cancel_job();
    }
}

/// Gives the title of the selected row.
u64 VideoProjectPage::selected_title() const {
    const auto rows = part_table_->selected_rows();
    if (rows.empty() || rows.front() >= parts_.size() || parts_[rows.front()].kind != Part::Kind::title) {
        return 0;
    }
    return parts_[rows.front()].id;
}

/// Shows the dialog in the folder of the project, or in the output folder before the first save.
void VideoProjectPage::show_dialog(ui::FileDialogOptions options,
                                   std::function<void(std::vector<std::filesystem::path>)> then) {
    options.folder = file_.empty() ? settings_.output_dir : file_.parent_path();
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

/// Shows the folder dialog, starting in the folder of the project, and calls the function with the chosen folder.
void VideoProjectPage::choose_folder(const std::string& title, const std::string& accept,
                                     std::function<void(const std::filesystem::path&)> then) {
    ui::FileDialogOptions options;
    options.mode = ui::FileDialogMode::folder;
    options.title = title;
    options.accept_label = accept;
    show_dialog(std::move(options),
                /// Gives the one chosen folder.
                [then = std::move(then)](std::vector<std::filesystem::path> paths) { then(paths.front()); });
}

/// Shows the file dialog in open or save mode and gives the chosen files to the function.
void VideoProjectPage::choose_files(bool save, bool many, const std::string& title, std::vector<ui::FileFilter> filters,
                                    std::function<void(std::vector<std::filesystem::path>)> then,
                                    std::string file_name) {
    ui::FileDialogOptions options;
    options.mode = save ? ui::FileDialogMode::save : ui::FileDialogMode::open;
    options.title = title;
    options.multiple = many;
    options.filters = std::move(filters);
    if (save) {
        options.file_name = file_name.empty()
                                ? (file_.empty() ? project_.name : path_to_utf8(file_.stem())) + texts_.extension
                                : file_name;
    }
    show_dialog(std::move(options), std::move(then));
}

}  // namespace dc::dub::app
