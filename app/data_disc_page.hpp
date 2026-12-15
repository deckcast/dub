// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#pragma once

/// @file
/// The Create › Data disc page: collect files and folders, see the space that they use on a CD, DVD
/// or BD, and build an ISO 9660, Joliet and UDF image with dc::dub::build_data_image(). The page can
/// give the image to Burn › Disc or floppy. The measure, the plan and the build run on a worker
/// thread; their results come back to the UI thread through the post function.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/dub/data_build.hpp>
#include <deckcast/dub/media_state.hpp>
#include <deckcast/ui/ui.hpp>

#include "app_settings.hpp"
#include "sacd_page.hpp"
#include "shell.hpp"

#include <array>
#include <atomic>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace dc::dub::app {

/// One disc of the space list.
struct DataMedium {
    std::string_view name;  ///< The name in the list, for example "DVD±R (4.7 GB)".
    u64 sectors{0};         ///< The 2048-byte sectors that the disc holds.
};

/// The discs of the space list, from the smallest: the capacity table of the engine (kMediaCapacities).
inline constexpr std::array<DataMedium, kMediaCapacities.size()> kDataMedia = [] {
    std::array<DataMedium, kMediaCapacities.size()> media{};
    for (usize i = 0; i < media.size(); ++i) {
        media[i] = {kMediaCapacities[i].name, static_cast<u64>(kMediaCapacities[i].sectors)};
    }
    return media;
}();

/// One file or folder of the new disc, as the worker measured it.
struct DataItem {
    std::filesystem::path path;  ///< The file or the folder.
    bool folder{false};          ///< The item is a folder.
    u64 files{0};                ///< The number of files: 1 for a file, all the files under a folder.
    u64 bytes{0};                ///< The bytes of all the files.
    std::string error;           ///< Why the item did not read. Empty when it read.
};

/// Measures a file, or a folder with all that it holds. Links are not followed.
[[nodiscard]] DataItem measure_data_item(const std::filesystem::path& path);

/// Gives a size in bytes as text, in B, KB, MB or GB (1000-based, one decimal from MB).
[[nodiscard]] std::string data_size_text(u64 bytes);

/// The boot settings of the page.
struct DataBootSettings {
    std::filesystem::path bios;                            ///< The BIOS boot image. Empty: none.
    fs::BootEmulation emulation{fs::BootEmulation::none};  ///< The emulation of the BIOS image.
    bool info_table{false};                                ///< Write the boot information table (ISOLINUX).
    std::filesystem::path efi;                             ///< The UEFI boot image. Empty: none.
    bool hybrid{false};                                    ///< Write the hybrid partition table for USB drives.
    std::filesystem::path hybrid_code;                     ///< The BIOS code of the hybrid table. Empty: none.

    /// Tells if the disc boots: it has a BIOS or a UEFI image.
    [[nodiscard]] bool bootable() const noexcept { return !bios.empty() || !efi.empty(); }
};

/// The widgets and the logic of the Create › Data disc page.
class DataDiscPage {
public:
    /// What the page does now.
    enum class State {
        idle,      ///< The list and the options can change.
        reading,   ///< The worker measures new items, then plans the image.
        planning,  ///< The worker plans the image for its size.
        building,  ///< The worker builds the image.
    };

    /// Builds the widgets in the page of the shell. The root, the shell and the settings must live
    /// longer than the page.
    DataDiscPage(ui::Root& root, Shell& shell, Poster post, AppSettings& settings);
    /// Stops a build and waits for the worker.
    ~DataDiscPage();
    DataDiscPage(const DataDiscPage&) = delete;
    DataDiscPage& operator=(const DataDiscPage&) = delete;

    /// Adds files and folders at the end of the list, on the worker thread, then plans the image.
    /// An item that is in the list already is not added again.
    void add_items(const std::vector<std::filesystem::path>& paths);
    /// Selects the item of a row of the table (index from 0).
    void select(usize index);
    /// Removes the selected item.
    void remove_selected();
    /// Removes all items.
    void clear();
    /// Sets the volume label. Empty: the name of the one folder, else "DATA".
    void set_label(const std::string& label);
    /// Sets the file systems (an index in FileSystems order) and plans again.
    void set_file_systems(usize index);
    /// Sets the disc of the space bar (an index of kDataMedia).
    void set_medium(usize index);
    /// Sets the fields of the volume header other than the label, and plans again.
    void set_header(const HeaderFields& header);
    /// Sets the boot images, and plans again.
    void set_boot(const DataBootSettings& boot);
    /// Shows the dialog of the volume header fields.
    void edit_header();
    /// Shows the dialog of the boot images.
    void edit_boot();
    /// Sets the image file, or a folder for the file of the label.
    void set_output(const std::filesystem::path& output);
    /// Builds the image on the worker thread. With burn, gives the image to the burn action after
    /// the build.
    void start_build(bool burn);
    /// Asks the build to stop.
    void cancel();
    /// Waits until the worker thread stops. The tests use it.
    void wait_for_worker();
    /// What the page does when the files of open_folder() are read and planned.
    enum class AfterOpen {
        nothing,  ///< Show the project.
        image,    ///< Build the image.
        burn,     ///< Select the smallest disc that the image fits on, build the image and give it to the burn action.
        usb,      ///< Build the image and give it to the USB action.
    };
    /// Replaces the list with the folder and the label, the file systems and the UDF revision of the settings, then
    /// does the after step. Create › Folder uses it.
    void open_folder(const DataBuildSettings& settings, AfterOpen after);
    /// Sets the UDF revision.
    void set_udf(fs::UdfRevision revision);
    /// Turns the MP3 disc preset on or off, and plans again. With it, the image has ISO 9660 level 1 and Joliet,
    /// play numbers in front of the file names, and no boot images. The plan shows the issues of MP3 players as a
    /// warning, and the burn closes the disc.
    void set_mp3(bool on);
    /// Tells if the MP3 disc preset is on.
    [[nodiscard]] bool mp3() const noexcept { return settings_.data_mp3; }
    /// Sets the function that writes a built image to USB drives.
    void set_usb_action(std::function<void(const std::filesystem::path&)> usb) { usb_ = std::move(usb); }

    /// Sets the function that opens a built image on the burn page.
    void set_burn_action(std::function<void(const std::filesystem::path&)> burn) { burn_ = std::move(burn); }

    /// Sets what "Add session..." does with the settings of a new session: the window gives them to Burn › Disc or
    /// floppy.
    void set_session_action(std::function<void(DataBuildSettings)> session) { session_ = std::move(session); }

    /// Gives the settings of a new session to the session action: the files, the label and the file systems without
    /// UDF, with the image in the temporary folder. A list for UDF alone shows a warning.
    void start_session();

    /// Gives the fields of the volume header other than the label.
    [[nodiscard]] const HeaderFields& header() const noexcept { return header_; }
    /// Gives the boot settings.
    [[nodiscard]] const DataBootSettings& boot() const noexcept { return boot_; }
    /// Gives the state.
    [[nodiscard]] State state() const noexcept { return state_; }
    /// Gives the items of the list.
    [[nodiscard]] const std::vector<DataItem>& items() const noexcept { return items_; }
    /// Gives the last plan of the image, if the list has items and the plan worked.
    [[nodiscard]] const std::optional<DataBuildReport>& plan() const noexcept { return plan_; }
    /// Gives the report of the last build, if there is one.
    [[nodiscard]] const std::optional<DataBuildReport>& last_report() const noexcept { return report_; }
    /// Gives the model of the item table.
    [[nodiscard]] const ui::TableModel& item_model() const noexcept { return *model_; }
    /// Gives the text of the space line.
    [[nodiscard]] std::string space_text() const;
    /// Gives the title and the detail of the notice on the screen, or an empty text.
    [[nodiscard]] std::string notice_text() const;
    /// Tells if the plan fits on the disc of the space list.
    [[nodiscard]] bool fits() const noexcept;
    /// Tells if the build buttons are enabled.
    [[nodiscard]] bool can_build() const noexcept;

private:
    /// Makes the widgets.
    void build();
    /// Runs a job on the worker thread. The previous job must be finished.
    void run_worker(std::function<void()> job);
    /// Gives the build settings of the list and the controls.
    [[nodiscard]] DataBuildSettings make_settings() const;
    /// Plans the image on the worker thread, or forgets the plan when the list is empty.
    void start_plan();
    /// Adds the items that the worker measured, and keeps the plan.
    void apply_items(std::vector<DataItem> items, Result<DataBuildReport> plan);
    /// Keeps the plan and shows the space.
    void apply_plan(Result<DataBuildReport> plan);
    /// Shows the result of a build.
    void apply_report(Result<DataBuildReport> report, bool burn);
    /// Makes the rows of the item table again, and the summary.
    void update_rows();
    /// Shows the MP3 issues of the plan as a warning, or removes the warning of an earlier plan.
    void show_mp3_issues();
    /// Shows the space bar and its text.
    void update_space();
    /// Enables the controls that fit the state.
    void set_state(State state);
    /// Shows a message above the table. An empty title hides the messages.
    void show_notice(ui::NoticeKind kind, const std::string& title, const std::string& detail);
    /// Asks for files with the file dialog.
    void choose_files();
    /// Asks for a folder with the folder dialog.
    void choose_folder();
    /// Asks for the image file with the save dialog.
    void choose_output();
    /// Asks for a layout and a repaint.
    void relayout();

    ui::Root& root_;
    Shell& shell_;
    Poster post_;
    AppSettings& settings_;
    State state_{State::idle};
    std::vector<DataItem> items_;
    std::optional<DataBuildReport> plan_;
    std::optional<DataBuildReport> report_;
    std::string plan_error_;
    HeaderFields header_;
    DataBootSettings boot_;
    std::shared_ptr<ui::StringTableModel> model_;
    std::function<void(const std::filesystem::path&)> burn_;
    std::function<void(const std::filesystem::path&)> usb_;
    AfterOpen after_{AfterOpen::nothing};  ///< The step after the next plan of open_folder().
    bool to_usb_{false};                   ///< The running build goes to the USB action.
    std::function<void(DataBuildSettings)> session_;

    std::thread worker_;
    std::atomic<bool> cancel_{false};

    ui::Button* add_button_{nullptr};
    ui::Button* folder_button_{nullptr};
    ui::Button* remove_button_{nullptr};
    ui::Button* clear_button_{nullptr};
    std::vector<ui::Notice*> notices_;
    ui::Label* summary_label_{nullptr};
    ui::Table* table_{nullptr};
    ui::Dropdown* medium_{nullptr};
    ui::ProgressBar* space_bar_{nullptr};
    ui::Label* space_label_{nullptr};
    ui::TextField* label_field_{nullptr};
    ui::CheckBox* mp3_box_{nullptr};  ///< "MP3 disc": the preset of a disc for MP3 players.
    bool mp3_notice_{false};          ///< The notice on the screen gives the MP3 issues of the plan.
    ui::Dropdown* systems_{nullptr};
    ui::Dropdown* udf_{nullptr};
    ui::Button* header_button_{nullptr};
    ui::Button* boot_button_{nullptr};
    ui::CheckBox* overwrite_box_{nullptr};
    ui::TextField* output_field_{nullptr};
    ui::Button* output_button_{nullptr};
    ui::Button* cancel_button_{nullptr};
    ui::Button* build_button_{nullptr};
    ui::Button* burn_button_{nullptr};
    ui::Button* session_button_{nullptr};  ///< "Add session...": a new session on an appendable disc.
    ui::ProgressBar* progress_{nullptr};
    ui::Label* progress_text_{nullptr};
};

}  // namespace dc::dub::app
