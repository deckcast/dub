// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#pragma once

/// @file
/// The Burn › USB drive page: choose an image file and one or more removable drives, then write the image to
/// each drive from the first sector and verify it with dc::dub::write_usb_image(). The image can also be a virtual
/// disk (VHD, VHDX, VMDK, VDI or QCOW2). Read to image... reads one drive into an image file with
/// dc::dub::read_drive_image(). The page asks before it
/// writes, because the write removes all data on the drives. The write runs on a worker thread; its progress
/// and result come back to the UI thread through the post function.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/dub/usb_write.hpp>
#include <deckcast/fs/removable_drive.hpp>
#include <deckcast/ui/ui.hpp>

#include "app_settings.hpp"
#include "disc_source.hpp"
#include "shell.hpp"

#include <atomic>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace dc::dub::app {

/// The widgets and the logic of the Burn › USB drive page.
class UsbPage {
public:
    /// Runs a function on the UI thread later. Safe to call from all threads.
    using Poster = std::function<void(std::function<void()>)>;

    /// What the page does now.
    enum class State {
        idle,      ///< The page waits for the user.
        checking,  ///< The worker reads the facts of the image.
        writing,   ///< The worker writes and verifies the drives.
        reading,   ///< The worker reads a drive into an image file.
    };

    /// Builds the widgets in the page of the shell and lists the drives. The root, the shell, the source and the
    /// settings must live longer than the page.
    UsbPage(ui::Root& root, Shell& shell, Poster post, DiscSource& source, AppSettings& settings);
    /// Stops a write and waits for the worker.
    ~UsbPage();
    UsbPage(const UsbPage&) = delete;
    UsbPage& operator=(const UsbPage&) = delete;

    /// Lists the removable drives again. The chosen drives that are still there stay chosen.
    void refresh_drives();
    /// Sets the image file and reads its facts on the worker thread. The mode becomes the mode that fits the image.
    void set_image(const std::filesystem::path& image);
    /// Sets how the image goes on the drives.
    void set_mode(UsbWriteMode mode);
    /// Chooses the drives to write, by device name. Names that are not in the list are ignored.
    void choose_drives(const std::vector<std::string>& devices);
    /// Sets if each drive is read again and compared with the image.
    void set_verify(bool verify);
    /// Asks the user to confirm, then starts the write.
    void confirm_write();
    /// Writes the image to the chosen drives on the worker thread, with no question.
    void start_write();
    /// Asks the write to stop.
    void cancel();
    /// Reads the chosen drive into an image file on the worker thread. The format comes from the extension
    /// (see drive_image_format_of()).
    void start_read(const std::filesystem::path& image);
    /// Waits until the worker thread stops. The tests use it.
    void wait_for_worker();

    /// Gives the state.
    [[nodiscard]] State state() const noexcept { return state_; }
    /// Gives the listed drives.
    [[nodiscard]] const std::vector<fs::RemovableDrive>& drives() const noexcept { return drives_; }
    /// Gives the device names of the chosen drives.
    [[nodiscard]] const std::vector<std::string>& chosen() const noexcept { return chosen_; }
    /// Gives the mode of the next write.
    [[nodiscard]] UsbWriteMode mode() const noexcept { return mode_; }
    /// Gives the facts of the image, when they are read.
    [[nodiscard]] const std::optional<UsbImageFacts>& facts() const noexcept { return facts_; }
    /// Gives the result of the last write, if there is one.
    [[nodiscard]] const std::optional<UsbWriteResult>& last_result() const noexcept { return result_; }
    /// Gives the model of the drive table.
    [[nodiscard]] const ui::TableModel& drive_model() const noexcept { return *model_; }
    /// Gives the title and the detail of the notice on the screen, or an empty text.
    [[nodiscard]] std::string notice_text() const;
    /// Tells if the Write button is enabled: an image and one drive or more are chosen, and no write runs.
    [[nodiscard]] bool can_write() const noexcept;
    /// Tells if the Read to image button is enabled: one drive is chosen, and no job runs.
    [[nodiscard]] bool can_read() const noexcept;
    /// Gives the result of the last read, if there is one.
    [[nodiscard]] const std::optional<DriveImageResult>& last_read() const noexcept { return read_result_; }

private:
    /// Makes the widgets.
    void build();
    /// Runs a job on the worker thread. The previous job must be finished.
    void run_worker(std::function<void()> job);
    /// Shows the facts of the image, or the error, and selects the mode that fits.
    void apply_facts(Result<UsbImageFacts> facts);
    /// Shows the result of a write.
    void apply_result(Result<UsbWriteResult> result);
    /// Shows the result of a read into an image file.
    void apply_read(Result<DriveImageResult> result, const std::filesystem::path& image);
    /// Asks for the image file of a read with the file dialog, then reads.
    void choose_read_image();
    /// Keeps the chosen drives from the selection of the table.
    void read_selection();
    /// Makes the rows of the drive table again.
    void update_rows();
    /// Enables the controls that fit the state.
    void set_state(State state);
    /// Shows a message above the table. An empty title hides the messages.
    void show_notice(ui::NoticeKind kind, const std::string& title, const std::string& detail);
    /// Asks for an image with the file dialog.
    void choose_image();
    /// Asks for a layout and a repaint.
    void relayout();

    ui::Root& root_;
    Shell& shell_;
    Poster post_;
    DiscSource& source_;
    AppSettings& settings_;
    State state_{State::idle};
    std::vector<fs::RemovableDrive> drives_;
    std::vector<std::string> chosen_;
    std::vector<std::string> status_;  ///< The status of each listed drive, in the order of drives_.
    std::optional<UsbWriteResult> result_;
    std::optional<DriveImageResult> read_result_;
    std::optional<UsbImageFacts> facts_;
    UsbWriteMode mode_{UsbWriteMode::as_is};
    std::shared_ptr<ui::StringTableModel> model_;

    std::thread worker_;
    std::atomic<bool> cancel_{false};

    ui::TextField* image_field_{nullptr};
    ui::Button* browse_button_{nullptr};
    std::vector<ui::Notice*> notices_;
    ui::Label* facts_label_{nullptr};
    ui::Dropdown* mode_list_{nullptr};
    ui::Label* hint_{nullptr};
    ui::Button* refresh_button_{nullptr};
    ui::Table* table_{nullptr};
    ui::CheckBox* verify_box_{nullptr};
    ui::Button* cancel_button_{nullptr};
    ui::Button* write_button_{nullptr};
    ui::Button* read_button_{nullptr};
    ui::ProgressBar* progress_{nullptr};
    ui::Label* progress_text_{nullptr};
};

}  // namespace dc::dub::app
