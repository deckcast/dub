// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#pragma once

/// @file
/// The Create › Folder page: choose a folder, let Dub examine it with dc::dub::scan_folder(), and start a task that
/// agrees with it: burn it as it is, make an image, open it as a data disc, open its CUE sheet, or write it to a USB
/// drive. The examination runs on a worker thread. The window gives each task to the page that does it.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/dub/folder_scan.hpp>
#include <deckcast/ui/ui.hpp>

#include "app_settings.hpp"
#include "shell.hpp"

#include <array>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace dc::dub::app {

/// The widgets and the logic of the Create › Folder page.
class FolderPage {
public:
    /// Runs a function on the UI thread later. Safe to call from all threads.
    using Poster = std::function<void(std::function<void()>)>;
    /// Does a task for a folder: the window opens the page of the task.
    using Action = std::function<void(const FolderScan& scan, FolderOffer offer)>;

    /// Builds the widgets in the page of the shell. The root, the shell and the settings must live longer than the
    /// page.
    FolderPage(ui::Root& root, Shell& shell, Poster post, AppSettings& settings);
    /// Waits for the worker.
    ~FolderPage();
    FolderPage(const FolderPage&) = delete;
    FolderPage& operator=(const FolderPage&) = delete;

    /// Puts the folder in the field and examines it on the worker thread.
    void set_folder(const std::filesystem::path& folder);
    /// Starts a task that the last examination offered. Other tasks are ignored.
    void run_offer(FolderOffer offer);
    /// Sets the function that does the tasks.
    void set_action(Action action) { action_ = std::move(action); }
    /// Waits until the worker thread stops. The tests use it.
    void wait_for_worker();

    /// Tells if the worker examines a folder.
    [[nodiscard]] bool busy() const noexcept { return busy_; }
    /// Gives the result of the last examination, if there is one.
    [[nodiscard]] const std::optional<FolderScan>& scan() const noexcept { return scan_; }
    /// Gives the model of the fact table.
    [[nodiscard]] const ui::TableModel& fact_model() const noexcept { return *model_; }
    /// Gives the title and the detail of the notice on the screen, or an empty text.
    [[nodiscard]] std::string notice_text() const;
    /// Tells if the button of a task is on the screen and enabled.
    [[nodiscard]] bool offers(FolderOffer offer) const noexcept;

private:
    /// Makes the widgets.
    void build();
    /// Shows the result of an examination, or the error.
    void apply_scan(Result<FolderScan> scan);
    /// Makes the rows of the fact table from the scan.
    void update_rows();
    /// Shows the buttons of the offered tasks and enables the controls.
    void update_controls();
    /// Shows a message above the table. An empty title hides the messages.
    void show_notice(ui::NoticeKind kind, const std::string& title, const std::string& detail);
    /// Asks for a folder with the folder dialog.
    void choose_folder();
    /// Asks for a layout and a repaint.
    void relayout();

    ui::Root& root_;
    Shell& shell_;
    Poster post_;
    AppSettings& settings_;
    Action action_;
    bool busy_{false};
    std::optional<FolderScan> scan_;
    std::shared_ptr<ui::StringTableModel> model_;
    std::thread worker_;

    ui::TextField* folder_field_{nullptr};
    ui::Button* browse_button_{nullptr};
    ui::Button* examine_button_{nullptr};
    std::vector<ui::Notice*> notices_;
    ui::Label* kind_label_{nullptr};
    ui::Table* table_{nullptr};
    std::array<ui::Button*, 5> offer_buttons_{};  ///< One button for each FolderOffer, in its order.
};

}  // namespace dc::dub::app
