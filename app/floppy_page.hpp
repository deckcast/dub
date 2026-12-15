// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The Create › Floppy page: make a new FAT floppy image of a format of the floppy format table, or open an IMA, IMG,
/// VFD, FLP, DSK or IMZ file. The page shows a folder of the image, injects files and folders, extracts them,
/// deletes and renames them, makes folders, sets the label, and loads or saves the boot sector. Save writes the
/// image as a file of sectors or as an IMZ file. dc::dub::FloppyImage does the work. A floppy image has at most a few
/// MiB, so each action runs on the UI thread.

#include <deckcast/base/types.hpp>
#include <deckcast/dub/floppy_image.hpp>
#include <deckcast/ui/ui.hpp>

#include "app_settings.hpp"
#include "shell.hpp"

#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace dc::dub::app {

/// The widgets and the logic of the Create › Floppy page.
class FloppyPage {
public:
    /// Builds the widgets in the page of the shell. The root, the shell and the settings must live longer than the
    /// page.
    FloppyPage(ui::Root& root, Shell& shell, AppSettings& settings);
    FloppyPage(const FloppyPage&) = delete;
    FloppyPage& operator=(const FloppyPage&) = delete;

    /// Makes a new image of the format at the index of fs::floppy_formats(), with the label.
    void new_image(usize format, const std::string& label);
    /// Opens an image file.
    void open_image(const std::filesystem::path& file);
    /// Saves the image to a file. The extension .imz writes an IMZ file.
    void save_image(const std::filesystem::path& file);
    /// Shows a folder of the image, for example "/Samples".
    void show_folder(const std::string& folder);
    /// Shows the folder above the shown folder.
    void go_up();
    /// Opens the folder of a row of the table.
    void activate_row(usize row);
    /// Selects one row of the table.
    void select_row(usize row);
    /// Copies files and folders of the computer into the shown folder. replace overwrites files with the same name.
    void inject(const std::vector<std::filesystem::path>& sources, bool replace = false);
    /// Copies the selected entries into a folder of the computer.
    void extract_selected(const std::filesystem::path& target);
    /// Deletes the selected entries.
    void delete_selected();
    /// Gives a new name to the selected entry.
    void rename_selected(const std::string& name);
    /// Makes a folder in the shown folder.
    void make_folder(const std::string& name);
    /// Sets the volume label.
    void set_label(const std::string& label);
    /// Puts the boot code of a file in the boot sector.
    void load_boot_sector(const std::filesystem::path& file);
    /// Writes the boot sector to a file.
    void save_boot_sector(const std::filesystem::path& file);

    /// Gives the image, if one is open.
    [[nodiscard]] const std::optional<FloppyImage>& image() const noexcept { return image_; }
    /// Gives the shown folder.
    [[nodiscard]] const std::string& folder() const noexcept { return folder_; }
    /// Gives the names of the rows of the table, in their order.
    [[nodiscard]] std::vector<std::string> row_names() const;
    /// Gives the text of the status line.
    [[nodiscard]] std::string status_text() const;
    /// Gives the title and the detail of the notice on the screen, or an empty text.
    [[nodiscard]] std::string notice_text() const;

private:
    /// Makes the widgets.
    void build();
    /// Lists the shown folder again and updates the status and the controls.
    void refresh();
    /// Shows an error of an action, or hides the notices when the result is good. Gives true for a good result.
    bool report(const Result<void>& result, const std::string& what);
    /// Shows a message above the table. An empty title hides the messages.
    void show_notice(ui::NoticeKind kind, const std::string& title, const std::string& detail);
    /// Enables the controls that need an image or a selection.
    void update_controls();
    /// Gives the image paths of the selected rows.
    [[nodiscard]] std::vector<std::string> selected_paths() const;
    /// Asks for an image file with the file dialog and opens it.
    void choose_image();
    /// Asks for a file name with the file dialog and saves the image.
    void choose_save();
    /// Asks for files or a folder of the computer and injects them.
    void choose_inject(bool folders);
    /// Asks for a folder of the computer and extracts the selected entries into it.
    void choose_extract();
    /// Asks for a 512-byte file and loads or saves the boot sector.
    void choose_boot(bool load);
    /// Asks for a layout and a repaint.
    void relayout();

    ui::Root& root_;
    Shell& shell_;
    AppSettings& settings_;
    std::optional<FloppyImage> image_;             ///< The open image.
    std::string folder_{"/"};                      ///< The shown folder.
    std::vector<fs::Entry> entries_;               ///< The entries of the shown folder, in the order of the rows.
    std::shared_ptr<ui::StringTableModel> model_;  ///< The rows of the table.
    ui::Dropdown* format_list_{nullptr};           ///< The format of a new image.
    ui::TextField* label_field_{nullptr};          ///< The label of a new image, or the new label.
    ui::Button* new_button_{nullptr};              ///< Makes a new image.
    ui::Button* open_button_{nullptr};             ///< Opens an image file.
    ui::Button* save_button_{nullptr};             ///< Saves to the open file.
    ui::Button* save_as_button_{nullptr};          ///< Saves to another file.
    std::vector<ui::Notice*> notices_;             ///< One notice for each kind.
    ui::Label* status_label_{nullptr};             ///< The format, the label, the free space and the file.
    ui::Label* folder_label_{nullptr};             ///< The shown folder.
    ui::Button* up_button_{nullptr};               ///< Shows the folder above.
    ui::Table* table_{nullptr};                    ///< The entries of the shown folder.
    ui::TextField* name_field_{nullptr};           ///< The name for Rename, New folder and Set label.
    std::vector<ui::Button*> image_buttons_;       ///< The buttons that need an open image.
    std::vector<ui::Button*> selection_buttons_;   ///< The buttons that need a selection.
};

}  // namespace dc::dub::app
