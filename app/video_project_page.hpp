// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The base class of the pages that make a disc with menus: Create › DVD-Video menus (DvdPage) and Create › Video CD
/// (VcdPage). The page edits a dvd::Project: it adds video titles, slideshows, chapters and scene selection menus, and
/// edits the pages of the menus on a canvas (DvdMenuView). The menu row sets the background of the shown menu (a
/// picture or a video that loops), its music and its length. The rules check runs after each change and its issues show
/// under the canvas. Preview runs the project on the canvas with the player of the disc type (MenuPreview); the edit
/// actions do nothing while it runs. The project is small, so each edit action runs on the UI thread. A long job runs
/// on the worker thread of BackgroundWorker with a progress bar and Cancel; the edit actions and Preview are off while
/// it runs. A page of a disc type adds its own controls, its file format, its rules check and its jobs with the virtual
/// functions.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/dub/menu_render.hpp>
#include <deckcast/dvd/check.hpp>
#include <deckcast/dvd/project.hpp>
#include <deckcast/ui/ui.hpp>

#include "app_settings.hpp"
#include "dvd_menu_view.hpp"
#include "menu_preview.hpp"
#include "page.hpp"
#include "shell.hpp"

#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace dc::dub::app {

/// The widgets and the logic that the pages of all discs with menus share.
class VideoProjectPage : public PageBase, public BackgroundWorker {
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
    /// Sets the background of the shown menu: a picture, or a video that loops under the page (empty: black).
    void set_menu_background(const std::string& path);
    /// Sets the music of the shown menu (empty: silence).
    void set_menu_music(const std::string& path);
    /// Sets the length of the shown menu from a text: "auto" (or empty) or a time. Gives false when the text is not
    /// valid; the menu does not change.
    bool set_menu_length(const std::string& text);
    /// Gives the text that names the background and the music of the shown menu.
    [[nodiscard]] std::string menu_media_text() const;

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
    [[nodiscard]] bool previewing() const noexcept { return preview_ != nullptr; }

    /// Asks the job of the worker to stop.
    void cancel_encode();
    /// Tells if a job of the worker runs.
    [[nodiscard]] bool encoding() const noexcept { return encoding_; }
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
    /// Gives the texts of the link drop-down.
    [[nodiscard]] std::vector<std::string> link_options() const;
    /// Gives the issues of the last rules check.
    [[nodiscard]] const std::vector<dvd::Issue>& issues() const noexcept { return issues_; }
    /// Gives the model of the part list.
    [[nodiscard]] const ui::TableModel& part_model() const noexcept { return *model_; }

protected:
    /// The texts that name the disc type.
    struct Texts {
        std::string heading;    ///< The heading of the page.
        std::string project;    ///< The kind of project, for example "DVD project".
        std::string extension;  ///< The extension of a project file, with the dot.
    };

    /// Keeps the references and the texts. The constructor of the page of a disc type must then call build() and
    /// start_new(). The root, the shell and the settings must live longer than the page.
    VideoProjectPage(ui::Root& root, Shell& shell, Post post, AppSettings& settings, PageId page, Texts texts);

    /// Adds the buttons of the disc type to the header row.
    virtual void build_actions(ui::Stack& header) = 0;
    /// Adds the settings of the disc type between the notices and the part list. The default adds nothing.
    virtual void build_settings(ui::Stack& /*page*/) {}
    /// Adds the controls of the disc type to the row of the menu pages. The default adds nothing.
    virtual void build_page_row(ui::Stack& /*row*/) {}
    /// Starts a new project with the settings of the old project (the button New).
    virtual void start_new() = 0;
    /// Reads a project file into project_ and the settings of the disc type. A failure changes nothing.
    [[nodiscard]] virtual Result<void> read_file(const std::filesystem::path& file) = 0;
    /// Writes the project file.
    [[nodiscard]] virtual Result<void> write_file(const std::filesystem::path& file) const = 0;
    /// Runs the rules check of the disc type.
    [[nodiscard]] virtual std::vector<dvd::Issue> check() const = 0;
    /// Makes a player of the disc type that has started.
    [[nodiscard]] virtual std::unique_ptr<MenuPreview> make_preview() = 0;
    /// Is called when the parts of the project changed. The default does nothing.
    virtual void parts_changed() {}
    /// Is called when the page shows its state again. The default does nothing.
    virtual void controls_changed() {}

    /// Makes the widgets.
    void build();
    /// Forgets the project file and shows project_ as a new project.
    void show_new_project();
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
    /// Starts the display of a job: the progress row with the stage, and an info notice. The controls go off.
    void begin_job(const std::string& stage, const std::string& title, const std::string& detail);
    /// On the worker thread: shows the part done and the stage on the UI thread.
    void post_progress(u64 done, u64 total, std::string stage);
    /// Ends the display of a job. With an error, it shows the notice of a cancelled job or of a failure. It gives true
    /// without an error; the page then shows its own notice.
    bool end_job(const Error* error, const std::string& cancelled, const std::string& failed);
    /// Asks for a folder with the file dialog and calls the function with it.
    void choose_folder(const std::string& title, const std::string& accept,
                       std::function<void(const std::filesystem::path&)> then);
    /// Asks for a file with the file dialog and calls the function with it.
    /// In save mode, file_name is the proposed name, or empty for the name of the project file.
    void choose_files(bool save, bool many, const std::string& title, std::vector<ui::FileFilter> filters,
                      std::function<void(std::vector<std::filesystem::path>)> then, std::string file_name = {});

    AppSettings& settings_;
    dvd::Project project_;                    ///< The menus, the titles and the playlists.
    std::filesystem::path file_;              ///< The project file, or empty before the first save.
    DvdMenuView* view_{nullptr};              ///< The canvas.
    ui::ProgressBar* progress_{nullptr};      ///< The progress of the job.
    ui::Label* progress_text_{nullptr};       ///< The stage of the job.
    bool encoding_{false};                    ///< A job of the worker runs.
    std::vector<ui::Widget*> edit_controls_;  ///< The controls that are off during the preview and a job.

private:
    /// Shows project_ on the canvas and in the lists, without changes.
    void show_project();
    /// Shows a file dialog and calls the function with the chosen paths.
    void show_dialog(ui::FileDialogOptions options, std::function<void(std::vector<std::filesystem::path>)> then);

    Texts texts_;
    PageId page_;
    bool dirty_{false};
    std::vector<Part> parts_;
    std::vector<dvd::Issue> issues_;
    std::unique_ptr<MenuPreview> preview_;
    std::shared_ptr<ui::StringTableModel> model_;
    std::unique_ptr<PictureCache> pictures_;  ///< The pictures of the canvas, read from the folder of the project.
    std::unique_ptr<DvdVideoFrames> frames_;  ///< The frames of the videos of the canvas.

    ui::Table* part_table_{nullptr};
    ui::Label* menu_media_{nullptr};
    ui::TextField* menu_length_{nullptr};
    ui::Label* page_label_{nullptr};
    ui::Label* issues_label_{nullptr};
    ui::TextField* item_text_{nullptr};
    ui::Dropdown* item_link_{nullptr};
    ui::TextField* chapter_time_{nullptr};
    ui::Button* preview_button_{nullptr};
    ui::Button* cancel_button_{nullptr};
};

}  // namespace dc::dub::app
