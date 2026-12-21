// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The Create › DVD-Video menus page (roadmap milestone 7, steps 2 and 4): make or open a DVD-Video project
/// (.dubdvd), add video titles, slideshows, chapters and scene selection menus, and edit the pages of the menus on
/// a canvas (DvdMenuView): add text and buttons, move and size them, and set the text and the link of each item.
/// The rules check of core runs after each change and its issues show under the canvas. Preview runs the project
/// in a dvd::Player on the canvas; the edit actions do nothing while it runs. The project is small, so each edit
/// action runs on the UI thread. Encode (step 5) writes an MPEG-2 file for each title into a folder on the worker
/// thread of BackgroundWorker, with a progress bar and Cancel; the edit actions and Preview are off while it runs.
/// Make VIDEO_TS (step 6) draws the menu pages with dub_render on the UI thread, then encodes the titles and the
/// menus and writes the VIDEO_TS folder on the same worker, with the same progress bar and Cancel. Make disc image
/// (step 7) writes the ISO 9660 and UDF image of the VIDEO_TS folder (the last one made, or a folder that the user
/// chooses) on the same worker; a DVD-9 image gets its layer break, which the burn uses. The page also builds
/// Create › DVD programming (step 8) for the same project: the script list and DvdScriptEditor. A menu can have a
/// start script, and a button can run a script. The menu row (step 9) sets the background of the shown menu (a picture
/// or a video that loops), its music and its length. The canvas shows the pictures and plays the videos
/// (DvdVideoFrames).

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/dub/dvd_author.hpp>
#include <deckcast/dub/dvd_encode.hpp>
#include <deckcast/dub/dvd_image.hpp>
#include <deckcast/dub/dvd_import.hpp>
#include <deckcast/dub/menu_render.hpp>
#include <deckcast/dvd/check.hpp>
#include <deckcast/dvd/navigation.hpp>
#include <deckcast/dvd/project.hpp>
#include <deckcast/ui/ui.hpp>

#include "app_settings.hpp"
#include "dvd_menu_view.hpp"
#include "dvd_script_editor.hpp"
#include "page.hpp"
#include "shell.hpp"

#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace dc::dub::app {

/// The widgets and the logic of the Create › DVD-Video menus page.
class DvdPage : public PageBase, public BackgroundWorker {
public:
    /// One row of the part list: a menu, a title or a playlist.
    struct Part {
        enum class Kind {
            menu,            ///< A menu.
            title,           ///< A title.
            playlist,        ///< A playlist.
        } kind{Kind::menu};  ///< The kind of part.
        u64 id{0};           ///< The id of the part.
    };

    /// Builds the widgets in the page of the shell with a new project. The root, the shell and the settings must
    /// live longer than the page.
    DvdPage(ui::Root& root, Shell& shell, Poster post, AppSettings& settings);
    /// Stops an encode and waits for the worker.
    ~DvdPage() override;
    DvdPage(const DvdPage&) = delete;
    DvdPage& operator=(const DvdPage&) = delete;

    /// Starts a new project with a main menu. The page forgets the file of the old project.
    void new_project(const std::string& name, dvd::VideoStandard standard, dvd::Aspect aspect);
    /// Opens a project file. Shows an error notice when it fails.
    Result<void> open(const std::filesystem::path& file);
    /// Saves the project to a file, and keeps the file for Save.
    Result<void> save(const std::filesystem::path& file);

    /// Adds a video title with a button on the main menu.
    void add_video(const std::filesystem::path& video);
    /// Adds a slideshow title with a button on the main menu.
    void add_slideshow(const std::vector<std::filesystem::path>& pictures);
    /// Adds a chapter at a time to the selected title. The time is in the forms of parse_dvd_time().
    bool add_chapter(const std::string& time);
    /// Makes a scene selection menu for the selected title, with a Scenes button on the main menu.
    void add_scene_menu();
    /// Deletes the selected part (and the links to it). The first menu stays.
    void delete_part();
    /// Adds an empty script ("Script N") and shows it in the script editor.
    void add_script();
    /// Shows a script in the script editor (0: none).
    void select_script(u64 id);
    /// Deletes the shown script and the links to it.
    void delete_script();
    /// Renames the shown script. An empty name does nothing.
    void rename_script(const std::string& name);
    /// Sets the background of the shown menu: a picture, or a video that loops under the page (empty: black).
    void set_menu_background(const std::string& path);
    /// Sets the music of the shown menu (empty: silence).
    void set_menu_music(const std::string& path);
    /// Sets the length of the shown menu from a text: "auto" (or empty) or a time. Gives false when the text is not
    /// valid; the menu does not change.
    bool set_menu_length(const std::string& text);
    /// Gives the text that names the background and the music of the shown menu.
    [[nodiscard]] std::string menu_media_text() const;

    /// Sets the start script of the shown menu to an entry of start_script_options() (0: none).
    void set_start_script(usize option);
    /// Gives the texts of the start script drop-down: None, then the scripts.
    [[nodiscard]] std::vector<std::string> start_script_options() const;

    /// Adds a page to the shown menu and shows it.
    void add_page();
    /// Shows the page before or after the shown page.
    void turn_page(int step);
    /// Adds a text item to the shown page and selects it.
    void add_text();
    /// Adds a button with no link to the shown page and selects it.
    void add_button();
    /// Deletes the selected item of the canvas.
    void delete_item();
    /// Sets the text of the selected text item or the label of the selected button.
    void set_item_text(const std::string& text);
    /// Sets the link of the selected button to an entry of link_options().
    void set_item_link(usize option);

    /// Starts the preview from the first play.
    void start_preview();
    /// Stops the preview and goes back to edit mode.
    void stop_preview();
    /// Tells if the preview runs.
    [[nodiscard]] bool previewing() const noexcept { return player_ != nullptr; }

    /// Encodes each title into an MPEG-2 file in the folder on the worker thread, with the video rate that fits the
    /// disc. Relative paths are read from the folder of the project file. The result shows as a notice.
    void encode(const std::filesystem::path& folder);
    /// Asks the encode to stop after the next frame.
    void cancel_encode();
    /// Tells if an encode runs.
    [[nodiscard]] bool encoding() const noexcept { return encoding_; }
    /// Gives the files of the last encode that finished.
    [[nodiscard]] const std::vector<DvdTitleOutput>& encoded() const noexcept { return encoded_; }
    /// Draws the menu pages, then encodes the titles and the menus and writes VIDEO_TS and AUDIO_TS into the folder
    /// on the worker thread. Cancel stops it. The result shows as a notice.
    void author(const std::filesystem::path& folder);
    /// Gives the report of the last authoring that finished, or nothing.
    [[nodiscard]] const std::optional<DvdAuthorReport>& authored() const noexcept { return authored_; }
    /// Writes the disc image of the folder that holds VIDEO_TS into the image file on the worker thread, with the
    /// project name as the volume label and the disc size of the project. Cancel stops it. The result shows as a
    /// notice.
    void make_image(const std::filesystem::path& folder, const std::filesystem::path& image);
    /// Imports a VIDEO_TS folder (or the folder that holds it) into a new project file on the worker thread: the
    /// video goes next to the project file. Then the page opens the project and shows what was not kept. Cancel stops
    /// it.
    void import_folder(const std::filesystem::path& folder, const std::filesystem::path& file);
    /// Gives the report of the last disc image that finished, or nothing.
    [[nodiscard]] const std::optional<DvdImageReport>& imaged() const noexcept { return imaged_; }

    /// Selects a row of the part list (as a click does): a menu shows its first page on the canvas.
    void select_part(usize row);
    /// Gives the parts of the list in their order.
    [[nodiscard]] const std::vector<Part>& parts() const noexcept { return parts_; }
    /// Gives the project.
    [[nodiscard]] const dvd::Project& project() const noexcept { return project_; }
    /// Gives the project file, or an empty path before the first save.
    [[nodiscard]] const std::filesystem::path& file() const noexcept { return file_; }
    /// Tells if the project changed after the last save or open.
    [[nodiscard]] bool dirty() const noexcept { return dirty_; }
    /// Gives the canvas.
    [[nodiscard]] DvdMenuView& view() noexcept { return *view_; }
    /// Gives the reader of the video frames of the canvas. The tests use it.
    [[nodiscard]] DvdVideoFrames& video_frames() noexcept { return *frames_; }
    /// Gives the script editor.
    [[nodiscard]] DvdScriptEditor& script_editor() noexcept { return *script_editor_; }
    /// Gives the script that the script editor shows, or 0.
    [[nodiscard]] u64 selected_script() const noexcept { return script_; }
    /// Gives the texts of the link drop-down.
    [[nodiscard]] std::vector<std::string> link_options() const;
    /// Gives the issues of the last rules check.
    [[nodiscard]] const std::vector<dvd::Issue>& issues() const noexcept { return issues_; }
    /// Gives the model of the part list.
    [[nodiscard]] const ui::TableModel& part_model() const noexcept { return *model_; }

private:
    /// Makes the widgets.
    void build();
    /// Marks the project as changed, checks it and shows the result.
    void changed();
    /// Makes the rows of the part list and the link options from the project.
    void update_parts();
    /// Shows the text and the link of the selected item in the fields.
    void update_item_fields();
    /// Shows the page number and enables the controls.
    void update_controls();
    /// Gives the selected title, or 0.
    [[nodiscard]] u64 selected_title() const;
    /// Makes a new picture cache and a new video frame reader for the folder of the project file and gives them to the
    /// canvas.
    void reset_pictures();
    /// Makes the widgets of Create › DVD programming.
    void build_program();
    /// Fills the script list and the name field, and shows the selected script in the editor.
    void update_scripts();
    /// Shows the result of an encode on the UI thread.
    void finish_encode(Result<std::vector<DvdTitleOutput>> result);
    /// Shows the result of an authoring on the UI thread.
    void finish_author(Result<DvdAuthorReport> result);
    /// Opens the imported project and shows the result of an import on the UI thread.
    void finish_import(Result<DvdImportReport> result, const std::filesystem::path& file);
    /// Shows the result of a disc image on the UI thread.
    void finish_image(Result<DvdImageReport> result);
    /// Asks for the image file, then makes the image of the folder.
    void choose_image(const std::filesystem::path& folder);
    /// Asks for a folder with the file dialog and calls the function with it.
    void choose_folder(const std::string& title, const std::string& accept,
                       std::function<void(const std::filesystem::path&)> then);
    /// Asks for a file with the file dialog and calls the function with it.
    /// In save mode, file_name is the proposed name, or empty for the name of the project file.
    void choose_files(bool save, bool many, const std::string& title, std::vector<ui::FileFilter> filters,
                      std::function<void(std::vector<std::filesystem::path>)> then, std::string file_name = {});

    AppSettings& settings_;
    dvd::Project project_;
    std::filesystem::path file_;
    bool dirty_{false};
    std::vector<Part> parts_;
    std::vector<dvd::Issue> issues_;
    std::unique_ptr<dvd::Player> player_;
    std::shared_ptr<ui::StringTableModel> model_;
    std::unique_ptr<PictureCache> pictures_;  ///< The pictures of the canvas, read from the folder of the project.
    std::unique_ptr<DvdVideoFrames> frames_;  ///< The frames of the videos of the canvas.

    ui::Table* part_table_{nullptr};
    DvdMenuView* view_{nullptr};
    DvdScriptEditor* script_editor_{nullptr};
    ui::Dropdown* start_script_{nullptr};
    ui::Label* menu_media_{nullptr};
    ui::TextField* menu_length_{nullptr};
    ui::Dropdown* script_list_{nullptr};
    ui::TextField* script_name_{nullptr};
    u64 script_{0};
    ui::Label* page_label_{nullptr};
    ui::Label* issues_label_{nullptr};
    ui::TextField* item_text_{nullptr};
    ui::Dropdown* item_link_{nullptr};
    ui::TextField* chapter_time_{nullptr};
    ui::Button* preview_button_{nullptr};
    ui::Button* encode_button_{nullptr};
    ui::Button* author_button_{nullptr};
    ui::Button* image_button_{nullptr};
    ui::Button* cancel_button_{nullptr};
    ui::ProgressBar* progress_{nullptr};
    ui::Label* progress_text_{nullptr};
    bool encoding_{false};
    std::vector<DvdTitleOutput> encoded_;
    std::optional<DvdAuthorReport> authored_;
    std::optional<DvdImageReport> imaged_;
    std::vector<ui::Widget*> edit_controls_;  ///< The controls that are off during the preview.
};

}  // namespace dc::dub::app
