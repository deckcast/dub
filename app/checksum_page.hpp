// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#pragma once

/// @file
/// The Explore › Checksums page: write checksum files for files, groups of files and folders, or check the files of
/// checksum files. The file manager menus open this page. The worker thread lists the files, digests them and
/// checks them; the results come back to the UI thread through the post function.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/dub/checksum_files.hpp>
#include <deckcast/ui/ui.hpp>

#include "app_settings.hpp"
#include "sacd_page.hpp"
#include "shell.hpp"

#include <array>
#include <atomic>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace dc::dub::app {

/// The widgets and the logic of the Explore › Checksums page.
class ChecksumPage {
public:
    /// What the main button does.
    enum class Mode {
        create,  ///< Write checksum files for the files and folders of the list.
        check,   ///< Check the files of the checksum files of the list.
    };

    /// What the page does now.
    enum class State {
        idle,     ///< The list can change.
        listing,  ///< The worker finds the files of the folders.
        working,  ///< The worker digests the files.
    };

    /// Builds the widgets in the page of the shell. The root, the shell and the settings must live longer than the
    /// page.
    ChecksumPage(ui::Root& root, Shell& shell, Poster post, AppSettings& settings);
    /// Stops the job and waits for the worker.
    ~ChecksumPage();
    ChecksumPage(const ChecksumPage&) = delete;
    ChecksumPage& operator=(const ChecksumPage&) = delete;

    /// Adds files and folders. When all the new items are checksum files (see dc::dub::is_checksum_file_name()) and
    /// the list has no other items, the page checks them; else it writes checksum files for them. The worker then
    /// finds the files of the folders.
    void add_items(const std::vector<std::filesystem::path>& items);
    /// Removes all items from the list.
    void clear();
    /// Writes the checksum files or checks the files, for the mode, on the worker thread.
    void start();
    /// Asks the job to stop.
    void cancel();
    /// Waits until the worker thread stops. The tests use it.
    void wait_for_worker();

    /// Selects the kinds of checksum files to write.
    void set_kinds(const ChecksumKinds& kinds);
    /// Gives the selected kinds.
    [[nodiscard]] ChecksumKinds kinds() const noexcept;
    /// Sets the path of the checksum files without the extension. Empty uses the path of the plan.
    void set_output(const std::filesystem::path& output);

    /// Gives the mode.
    [[nodiscard]] Mode mode() const noexcept { return mode_; }
    /// Gives the state.
    [[nodiscard]] State state() const noexcept { return state_; }
    /// Gives the items of the list.
    [[nodiscard]] const std::vector<std::filesystem::path>& items() const noexcept { return items_; }
    /// Gives the plan of the create mode, after the worker listed the files.
    [[nodiscard]] const std::optional<ChecksumPlan>& plan() const noexcept { return plan_; }
    /// Gives the result of the last create job, if there is one.
    [[nodiscard]] const std::optional<ChecksumRun>& last_run() const noexcept { return run_; }
    /// Gives the results of the last check, one for each checksum file that could be read.
    [[nodiscard]] const std::vector<ChecksumCheck>& last_checks() const noexcept { return checks_; }
    /// Gives the model of the file table.
    [[nodiscard]] const ui::TableModel& file_model() const noexcept { return *model_; }
    /// Gives the title and the detail of the notice on the screen, or an empty text.
    [[nodiscard]] std::string notice_text() const;
    /// Tells if the main button is enabled.
    [[nodiscard]] bool can_start() const noexcept;

private:
    /// Makes the widgets.
    void build();
    /// Runs a job on the worker thread. The previous job must be finished.
    void run_worker(std::function<void()> job);
    /// Finds the files of the items on the worker thread.
    void start_plan();
    /// Keeps the plan, or shows its error.
    void apply_plan(Result<ChecksumPlan> plan);
    /// Shows the result of a create job.
    void apply_run(Result<ChecksumRun> run);
    /// Shows the results of a check.
    void apply_checks(std::vector<Result<ChecksumCheck>> checks);
    /// Reads the lines of the checksum files for the table.
    void read_lists();
    /// Makes the rows of the file table again.
    void update_rows();
    /// Enables the controls that fit the state and the mode.
    void set_state(State state);
    /// Shows a message above the table. An empty title hides the messages.
    void show_notice(ui::NoticeKind kind, const std::string& title, const std::string& detail);
    /// Asks for files with the file dialog, then adds them.
    void choose_files();
    /// Asks for a folder with the folder dialog, then adds it.
    void choose_folder();
    /// Asks for a layout and a repaint.
    void relayout();

    /// One row of the table.
    struct Row {
        std::string name;    ///< The name in the checksum file.
        std::string size;    ///< The size, or empty.
        std::string status;  ///< The status.
        std::string digest;  ///< The digest that the row shows.
    };

    ui::Root& root_;
    Shell& shell_;
    Poster post_;
    AppSettings& settings_;
    Mode mode_{Mode::create};
    State state_{State::idle};
    std::vector<std::filesystem::path> items_;
    std::filesystem::path output_;
    std::optional<ChecksumPlan> plan_;
    std::optional<ChecksumRun> run_;
    std::vector<ChecksumCheck> checks_;
    std::vector<Row> rows_;
    int plan_request_{0};  ///< The number of the last plan request. Older plans are dropped.
    std::shared_ptr<ui::StringTableModel> model_;

    std::thread worker_;
    std::atomic<bool> cancel_{false};

    ui::Button* add_files_button_{nullptr};
    ui::Button* add_folder_button_{nullptr};
    ui::Button* clear_button_{nullptr};
    std::vector<ui::Notice*> notices_;
    ui::Table* table_{nullptr};
    std::array<ui::CheckBox*, kChecksumKinds.size()> kind_boxes_{};
    ui::TextField* output_field_{nullptr};
    ui::Button* cancel_button_{nullptr};
    ui::Button* start_button_{nullptr};
    ui::ProgressBar* progress_{nullptr};
    ui::Label* progress_text_{nullptr};
};

}  // namespace dc::dub::app
