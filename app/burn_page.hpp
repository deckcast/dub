// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#pragma once

/// @file
/// The Burn › Disc or floppy page, for audio CDs: open a CUE sheet, see its tracks and the notes of
/// the plan, choose the drive, the speed, the copies, the test write, the write offset and CD-TEXT,
/// then write the disc with the disc source. The check of the files and each write run on a worker
/// thread; their results come back to the UI thread through the post function. Before each next
/// copy, the page opens the tray and waits for the user. The page also shows the state of the disc
/// (blank, appendable or closed, and the free space), erases a CD-RW after a question, and verifies
/// a written disc against the CUE sheet: after each write, or with the Verify disc button.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/dub/cue_burn.hpp>
#include <deckcast/ui/ui.hpp>

#include "app_settings.hpp"
#include "disc_source.hpp"
#include "sacd_page.hpp"
#include "shell.hpp"

#include <array>
#include <atomic>
#include <filesystem>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace dc::dub::app {

/// The write speeds of the speed list after "Fastest", in multiples of 1x (176 kB/s).
inline constexpr std::array<int, 8> kBurnSpeeds{4, 8, 10, 16, 24, 32, 40, 48};

/// Gives the write speed in kB/s of an entry of the speed list: 0 is the fastest (0xFFFF).
[[nodiscard]] u16 burn_speed_kbps(int choice) noexcept;

/// The widgets and the logic of the Burn › Disc or floppy page.
class BurnPage {
public:
    /// What the page does now.
    enum class State {
        idle,       ///< The user can open a sheet or start a write.
        reading,    ///< The worker checks the files of the sheet.
        writing,    ///< The worker writes a disc.
        waiting,    ///< A copy is done; the page waits for the next blank disc.
        checking,   ///< The worker reads the state of the disc.
        erasing,    ///< The worker erases the CD-RW.
        verifying,  ///< The worker compares the disc with the CUE sheet.
    };

    /// Builds the widgets in the page of the shell. The root, the shell, the source and the settings
    /// must live longer than the page.
    BurnPage(ui::Root& root, Shell& shell, Poster post, DiscSource& source, AppSettings& settings);
    /// Stops a write and waits for the worker.
    ~BurnPage();
    BurnPage(const BurnPage&) = delete;
    BurnPage& operator=(const BurnPage&) = delete;

    /// Reads a CUE sheet and checks its files on the worker thread.
    void open_cue(const std::filesystem::path& cue);
    /// Lists the drives of the source again.
    void refresh_drives();
    /// Sets the number of copies, 1 to 20.
    void set_copies(int copies);
    /// Sets the test write.
    void set_test_write(bool test);
    /// Writes the first copy on the worker thread.
    void start_burn();
    /// Writes the next copy, after the user put in a blank disc.
    void next_copy();
    /// Stops the copies, or asks the write to stop. A write that stops gives a CD-R that cannot be used.
    void cancel();
    /// Reads the state of the disc in the selected drive on the worker thread.
    void check_disc();
    /// Shows the question "Erase the disc?" with a quick and a full erasure.
    void ask_erase();
    /// Erases the CD-RW in the selected drive on the worker thread, without a question.
    void erase(bool full);
    /// Compares the disc in the selected drive with the open CUE sheet on the worker thread.
    void verify_disc();
    /// Sets the Verify box: verify each disc after its write.
    void set_verify(bool verify);
    /// Waits until the worker thread stops. The tests use it.
    void wait_for_worker();

    /// Gives the state.
    [[nodiscard]] State state() const noexcept { return state_; }
    /// Gives the plan of the open sheet, if there is one.
    [[nodiscard]] const std::optional<CueBurnPlan>& plan() const noexcept { return plan_; }
    /// Gives the number of discs that the last job wrote.
    [[nodiscard]] int copies_written() const noexcept { return written_; }
    /// Gives the line of the disc state, or an empty text before the first check.
    [[nodiscard]] const std::string& media_text() const noexcept { return media_text_; }
    /// Gives the log lines of the last verification, or nothing.
    [[nodiscard]] const std::vector<std::string>& verify_lines() const noexcept { return verify_lines_; }
    /// Gives the model of the track table.
    [[nodiscard]] const ui::TableModel& track_model() const noexcept { return *model_; }
    /// Gives the title and the detail of the notice on the screen, or an empty text.
    [[nodiscard]] std::string notice_text() const;
    /// Tells if the Write button is enabled.
    [[nodiscard]] bool can_burn() const noexcept;

private:
    /// Makes the widgets.
    void build();
    /// Runs a job on the worker thread. The previous job must be finished.
    void run_worker(std::function<void()> job);
    /// Shows the plan that the worker made.
    void apply_plan(std::filesystem::path cue, Result<CueBurnPlan> plan);
    /// Writes one copy on the worker thread.
    void burn_one();
    /// Shows the result of one copy, and asks for the next disc.
    void apply_burn(Result<BurnReport> report);
    /// Shows the result of a verification: a notice and the log lines below the tracks.
    void show_verify(const DiscVerify& result, const std::string& what);
    /// Shows the state that the worker read.
    void apply_media(Result<MediaState> state);
    /// Makes the settings of a write from the controls, or gives an error for a bad value.
    [[nodiscard]] Result<BurnSettings> burn_settings() const;
    /// Makes the rows of the track table again, and the summary.
    void update_rows();
    /// Enables the controls that fit the state.
    void set_state(State state);
    /// Shows a message above the table. An empty title hides the messages.
    void show_notice(ui::NoticeKind kind, const std::string& title, const std::string& detail);
    /// Asks for a CUE sheet with the file dialog.
    void choose_cue();
    /// Gives the selected drive, or an empty string.
    [[nodiscard]] std::string selected_drive() const;
    /// Asks for a layout and a repaint.
    void relayout();

    ui::Root& root_;
    Shell& shell_;
    Poster post_;
    DiscSource& source_;
    AppSettings& settings_;
    State state_{State::idle};
    std::filesystem::path cue_;
    std::optional<CueBurnPlan> plan_;
    std::vector<std::string> drives_;
    std::shared_ptr<ui::StringTableModel> model_;
    int copies_{1};
    int copy_{0};
    int written_{0};
    std::optional<MediaState> media_;
    std::string media_text_;
    std::vector<std::string> verify_lines_;

    std::thread worker_;
    std::atomic<bool> cancel_{false};

    ui::Button* open_button_{nullptr};
    std::vector<ui::Notice*> notices_;
    ui::Label* summary_label_{nullptr};
    ui::Table* table_{nullptr};
    ui::Label* notes_label_{nullptr};
    ui::Label* media_label_{nullptr};
    ui::Button* check_button_{nullptr};
    ui::Button* erase_button_{nullptr};
    ui::Dropdown* drive_list_{nullptr};
    ui::Dropdown* speed_{nullptr};
    ui::Dropdown* copies_list_{nullptr};
    ui::CheckBox* test_box_{nullptr};
    ui::CheckBox* cd_text_box_{nullptr};
    ui::CheckBox* verify_box_{nullptr};
    ui::Button* verify_button_{nullptr};
    ui::TextField* offset_field_{nullptr};
    ui::Button* cancel_button_{nullptr};
    ui::Button* next_button_{nullptr};
    ui::Button* burn_button_{nullptr};
    ui::ProgressBar* progress_{nullptr};
    ui::Label* progress_text_{nullptr};
};

}  // namespace dc::dub::app
