// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The Create › Floppy page: make a new FAT floppy image of a format of the floppy format table, or open an IMA, IMG,
/// VFD, FLP, DSK or IMZ file. The page shows a folder of the image, injects files and folders, extracts them,
/// deletes and renames them, makes folders, sets the label, and loads or saves the boot sector. Save writes the
/// image as a file of sectors or as an IMZ file. dc::dub::FloppyImage does the work. A floppy image has at most a few
/// MiB, so each action runs on the UI thread. The floppy drive row reads a disk into a new image and writes the image
/// to a disk with a Greaseweazle adapter (dc::dub::floppy_drive.hpp); these jobs run on a worker thread. The "Other
/// computer" row makes an image of another computer (Amiga, Acorn, C64, Apple II or CP/M) from files of the computer
/// with a DiskMaker (dc::dub::disk_maker.hpp).

#include <deckcast/base/types.hpp>
#include <deckcast/dub/disk_maker.hpp>
#include <deckcast/dub/floppy_batch.hpp>
#include <deckcast/dub/floppy_drive.hpp>
#include <deckcast/dub/floppy_image.hpp>
#include <deckcast/dub/sector_map.hpp>
#include <deckcast/ui/ui.hpp>

#include "app_settings.hpp"
#include "page.hpp"
#include "sacd_page.hpp"
#include "shell.hpp"

#include <atomic>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace dc::dub::app {

class SectorMapPanel;

/// The widgets and the logic of the Create › Floppy page.
class FloppyPage : public PageBase, public BackgroundWorker {
public:
    /// Builds the widgets in the page of the shell. The root, the shell and the settings must live longer than the
    /// page.
    /// post runs a function on the UI thread.
    FloppyPage(ui::Root& root, Shell& shell, Poster post, AppSettings& settings);
    FloppyPage(const FloppyPage&) = delete;
    FloppyPage& operator=(const FloppyPage&) = delete;
    /// Stops a drive job and waits for it.
    ~FloppyPage();

    /// Lists the Greaseweazle adapters again.
    void refresh_adapters();
    /// Reads the disk in the drive into a new image on the worker thread. The format comes from the boot sector.
    void start_read();
    /// Writes the image to the disk in the drive on the worker thread, with a verify pass.
    void start_write();
    /// Asks the drive job to stop. A batch that waits for the next disk stops too.
    void cancel_drive();
    /// Reads many disks, one after the other, into image files with names from the pattern (see run_floppy_batch()),
    /// from the disk number first. count 0 reads until the user stops. Before each disk, the page asks for it and
    /// waits for next_disk().
    void start_batch(const std::filesystem::path& pattern, u32 first, u32 count);
    /// Tells the batch that the next disk is in the drive.
    void next_disk();
    /// Gives the number of the disk that the batch waits for, or 0 when it does not wait.
    [[nodiscard]] u32 waiting_disk() const noexcept { return waiting_disk_; }
    /// Gives the line of the last disk of the batch, for example "disk003.img: saved".
    [[nodiscard]] const std::string& batch_text() const { return batch_label_->text(); }
    /// Tells if a drive job runs.
    [[nodiscard]] bool busy() const noexcept { return busy_; }
    /// Gives the names in the adapter list: the first entry picks the first board.
    [[nodiscard]] std::vector<std::string> adapter_names() const { return adapter_list_->options(); }

    /// Gives the sector maps of the open image: the read map of a flux image (KryoFlux or SCP), then the use map of
    /// its FAT volume. It is empty without an image.
    [[nodiscard]] std::vector<std::shared_ptr<const SectorMap>> sector_maps() const;
    /// Shows the sector maps of the open image in the "Sector map" dialog, and gives its body, or nullptr without an
    /// image.
    SectorMapPanel* show_sector_map();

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

    /// Selects the computer of the "Other computer" row by its index in disk_makers(), and lists its formats.
    void select_other_system(usize index);
    /// Gives the names of the computers of the "Other computer" row.
    [[nodiscard]] std::vector<std::string> other_system_names() const { return other_system_list_->options(); }
    /// Gives the names of the formats of the selected computer.
    [[nodiscard]] std::vector<std::string> other_format_names() const { return other_format_list_->options(); }
    /// Selects a format of the selected computer by its index.
    void select_other_format(usize index) { other_format_list_->set_selected(index); }
    /// Adds files and folders of the computer to the list for a new image of another computer.
    void add_other_sources(const std::vector<std::filesystem::path>& sources);
    /// Empties the list of files and folders for a new image of another computer.
    void clear_other_sources();
    /// Gives the files and folders for a new image of another computer.
    [[nodiscard]] const std::vector<std::filesystem::path>& other_sources() const noexcept { return other_sources_; }
    /// Makes an image of the selected computer and format with the label of the row and the chosen files, and writes
    /// it to a file. It shows the result as a notice and gives true when the image was written.
    bool make_other_image(const std::filesystem::path& file);

    /// Gives the image, if one is open.
    [[nodiscard]] const std::optional<FloppyImage>& image() const noexcept { return image_; }
    /// Gives the shown folder.
    [[nodiscard]] const std::string& folder() const noexcept { return folder_; }
    /// Gives the names of the rows of the table, in their order.
    [[nodiscard]] std::vector<std::string> row_names() const;
    /// Gives the text of the status line.
    [[nodiscard]] std::string status_text() const;

private:
    /// Makes the widgets.
    void build();
    /// Lists the shown folder again and updates the status and the controls.
    void refresh();
    /// Shows an error of an action, or hides the notices when the result is good. Gives true for a good result.
    bool report(const Result<void>& result, const std::string& what);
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
    /// Gives the drive settings of the adapter list.
    [[nodiscard]] FloppyDriveSettings drive_settings() const;
    /// Marks a drive job as running or done, and enables the controls.
    void set_busy(bool busy);
    /// Reads the first number and the count of the batch fields, then starts the batch.
    void start_batch_from_fields();
    /// Shows the save dialog for the name pattern of the batch.
    void choose_batch_pattern();
    /// Builds the "Other computer" row.
    void build_other_row(ui::Stack& page);
    /// Asks for files or a folder of the computer and adds them to the list for a new image of another computer.
    void choose_other_sources(bool folders);
    /// Asks for the file name of the new image of another computer and makes it.
    void choose_other_image();
    /// Shows the count of the chosen files and folders.
    void update_other_count();

    AppSettings& settings_;
    bool busy_{false};                                  ///< A drive job runs.
    std::vector<fs::SerialPortInfo> adapters_;          ///< The adapters of the list, after the first entry.
    std::vector<fs::RemovableDrive> system_drives_;     ///< The floppy drives of the system, after the adapters.
    ui::CheckBox* stop_box_{nullptr};                   ///< Stop on disk reading error.
    ui::Dropdown* adapter_list_{nullptr};               ///< The adapter of the drive.
    ui::Button* read_button_{nullptr};                  ///< Reads the disk.
    ui::Button* write_button_{nullptr};                 ///< Writes the image to the disk.
    ui::Button* cancel_button_{nullptr};                ///< Stops the drive job.
    ui::Label* drive_label_{nullptr};                   ///< The progress of the drive job.
    std::optional<FloppyImage> image_;                  ///< The open image.
    std::string folder_{"/"};                           ///< The shown folder.
    std::vector<fs::Entry> entries_;                    ///< The entries of the shown folder, in the order of the rows.
    std::shared_ptr<ui::StringTableModel> model_;       ///< The rows of the table.
    ui::Dropdown* format_list_{nullptr};                ///< The format of a new image.
    ui::TextField* label_field_{nullptr};               ///< The label of a new image, or the new label.
    ui::Button* new_button_{nullptr};                   ///< Makes a new image.
    ui::Button* open_button_{nullptr};                  ///< Opens an image file.
    ui::Button* save_button_{nullptr};                  ///< Saves to the open file.
    ui::Button* save_as_button_{nullptr};               ///< Saves to another file.
    ui::Button* sector_map_button_{nullptr};            ///< Shows the sector map of the image.
    ui::Label* status_label_{nullptr};                  ///< The format, the label, the free space and the file.
    ui::Label* folder_label_{nullptr};                  ///< The shown folder.
    ui::Button* up_button_{nullptr};                    ///< Shows the folder above.
    ui::Table* table_{nullptr};                         ///< The entries of the shown folder.
    ui::TextField* name_field_{nullptr};                ///< The name for Rename, New folder and Set label.
    std::vector<ui::Button*> image_buttons_;            ///< The buttons that need an open image.
    std::vector<ui::Button*> selection_buttons_;        ///< The buttons that need a selection.
    ui::TextField* batch_pattern_{nullptr};             ///< The name pattern of the batch images.
    ui::TextField* batch_first_{nullptr};               ///< The number of the first disk.
    ui::TextField* batch_count_{nullptr};               ///< The disks to read (0: until Cancel).
    ui::Button* batch_button_{nullptr};                 ///< Starts the batch.
    ui::Button* next_button_{nullptr};                  ///< Tells the batch that the next disk is in the drive.
    ui::Label* batch_label_{nullptr};                   ///< The result of the last disk of the batch.
    std::atomic<u32> waiting_disk_{0};                  ///< The disk that the batch waits for, or 0.
    ui::Dropdown* other_system_list_{nullptr};          ///< The computer of a new image of another computer.
    ui::Dropdown* other_format_list_{nullptr};          ///< The format of the selected computer.
    ui::TextField* other_label_{nullptr};               ///< The disk name of the new image.
    ui::Label* other_count_{nullptr};                   ///< The count of the chosen files and folders.
    std::vector<std::filesystem::path> other_sources_;  ///< The files and folders for the new image.
};

}  // namespace dc::dub::app
