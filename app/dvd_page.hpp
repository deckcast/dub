// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The Create › DVD-Video menus page (roadmap milestone 7): the editor of VideoProjectPage for a DVD-Video project
/// (.dubdvd). Encode writes an MPEG-2 file for each title into a folder. Make VIDEO_TS draws the menu pages with
/// dub_render on the UI thread, then encodes the titles and the menus and writes the VIDEO_TS folder. Make disc image
/// writes the ISO 9660 and UDF image of the VIDEO_TS folder (the last one made, or a folder that the user chooses); a
/// DVD-9 image gets its layer break, which the burn uses. The page also builds Create › DVD programming for the same
/// project: the script list and DvdScriptEditor. A menu can have a start script, and a button can run a script.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/dub/dvd_author.hpp>
#include <deckcast/dub/dvd_encode.hpp>
#include <deckcast/dub/dvd_image.hpp>
#include <deckcast/dub/dvd_import.hpp>
#include <deckcast/dvd/project.hpp>

#include "dvd_script_editor.hpp"
#include "video_project_page.hpp"

#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace dc::dub::app {

/// The widgets and the logic of the Create › DVD-Video menus page.
class DvdPage final : public VideoProjectPage {
public:
    /// Builds the widgets in the page of the shell with a new project. The root, the shell and the settings must
    /// live longer than the page.
    DvdPage(ui::Root& root, Shell& shell, Poster post, AppSettings& settings);
    /// Stops an encode and waits for the worker.
    ~DvdPage() override;
    DvdPage(const DvdPage&) = delete;
    DvdPage& operator=(const DvdPage&) = delete;

    /// Starts a new project with a main menu. The page forgets the file of the old project.
    void new_project(const std::string& name, dvd::VideoStandard standard, dvd::Aspect aspect);
    /// Adds an empty script ("Script N") and shows it in the script editor.
    void add_script();
    /// Shows a script in the script editor (0: none).
    void select_script(u64 id);
    /// Deletes the shown script and the links to it.
    void delete_script();
    /// Renames the shown script. An empty name does nothing.
    void rename_script(const std::string& name);
    /// Sets the start script of the shown menu to an entry of start_script_options() (0: none).
    void set_start_script(usize option);
    /// Gives the texts of the start script drop-down: None, then the scripts.
    [[nodiscard]] std::vector<std::string> start_script_options() const;

    /// Encodes each title into an MPEG-2 file in the folder on the worker thread, with the video rate that fits the
    /// disc. Relative paths are read from the folder of the project file. The result shows as a notice.
    void encode(const std::filesystem::path& folder);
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

    /// Gives the script editor.
    [[nodiscard]] DvdScriptEditor& script_editor() noexcept { return *script_editor_; }
    /// Gives the script that the script editor shows, or 0.
    [[nodiscard]] u64 selected_script() const noexcept { return script_; }

private:
    /// Adds Encode, Make VIDEO_TS, Make disc image and Open VIDEO_TS.
    void build_actions(ui::Stack& header) override;
    /// Adds the start script of the shown menu.
    void build_page_row(ui::Stack& row) override;
    /// Starts a project with the TV system and the shape of the old project.
    void start_new() override;
    /// Reads a .dubdvd file.
    [[nodiscard]] Result<void> read_file(const std::filesystem::path& file) override;
    /// Writes a .dubdvd file.
    [[nodiscard]] Result<void> write_file(const std::filesystem::path& file) const override;
    /// Runs the rules check of DVD-Video.
    [[nodiscard]] std::vector<dvd::Issue> check() const override;
    /// Makes a DVD player.
    [[nodiscard]] std::unique_ptr<MenuPreview> make_preview() override;
    /// Shows the scripts again.
    void parts_changed() override;
    /// Shows the start script of the shown menu.
    void controls_changed() override;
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

    ui::Dropdown* start_script_{nullptr};
    ui::Dropdown* script_list_{nullptr};
    ui::TextField* script_name_{nullptr};
    DvdScriptEditor* script_editor_{nullptr};
    u64 script_{0};  ///< The script that the editor shows, or 0.
    std::vector<DvdTitleOutput> encoded_;
    std::optional<DvdAuthorReport> authored_;
    std::optional<DvdImageReport> imaged_;
};

}  // namespace dc::dub::app
