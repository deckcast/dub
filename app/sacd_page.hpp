// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#pragma once

/// @file
/// The Copy › SACD image page: open an SACD ISO image, see its areas and tracks, and copy the
/// tracks of one area to DSF, DSDIFF or FLAC files with dc::dub::copy_sacd(). The read and the copy
/// run on a worker thread; their results come back to the UI thread through the post function.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/dub/sacd_copy.hpp>
#include <deckcast/ui/ui.hpp>

#include "app_settings.hpp"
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

/// Runs a function on the UI thread later. Safe to call from all threads.
using Poster = std::function<void(std::function<void()>)>;

/// Gives the facts of an area in one line, for example "Stereo: 2 channels, DSD, 5 tracks, 41:12".
[[nodiscard]] std::string describe_sacd_area(const fs::SacdArea& area);

/// Gives an SACD time in frames (1/75 s) as "m:ss".
[[nodiscard]] std::string format_sacd_time(u32 frames);

/// The widgets and the logic of the Copy › SACD image page.
class SacdPage {
public:
    /// What the page does now.
    enum class State {
        empty,    ///< No image is open.
        reading,  ///< The worker reads the TOCs of an image.
        ready,    ///< An image is open.
        copying,  ///< The worker copies the tracks.
    };

    /// Builds the widgets in the page of the shell. The root, the shell and the settings must live
    /// longer than the page.
    SacdPage(ui::Root& root, Shell& shell, Poster post, AppSettings& settings);
    /// Stops a copy and waits for the worker.
    ~SacdPage();
    SacdPage(const SacdPage&) = delete;
    SacdPage& operator=(const SacdPage&) = delete;

    /// Reads the TOCs of an image file on the worker thread, then shows the areas and tracks.
    void open_image(const std::filesystem::path& image);
    /// Copies the tracks of the chosen area on the worker thread.
    void start_copy();
    /// Asks the copy to stop.
    void cancel();
    /// Waits until the worker thread stops. The tests use it.
    void wait_for_worker();

    /// Chooses the area to copy: false for the stereo area, true for the multi-channel area. An
    /// area that the image does not have is not chosen.
    void choose_area(bool multichannel);
    /// Chooses the output format.
    void choose_output(SacdOutput output);
    /// Sets the output folder.
    void set_output_folder(const std::filesystem::path& folder);

    /// Gives the state.
    [[nodiscard]] State state() const noexcept { return state_; }
    /// Gives the facts of the open image, if one is open.
    [[nodiscard]] const std::optional<fs::SacdDisc>& disc() const noexcept { return disc_; }
    /// Gives the report of the last copy, if there is one.
    [[nodiscard]] const std::optional<SacdCopyReport>& last_report() const noexcept { return report_; }
    /// Gives the model of the track table.
    [[nodiscard]] const ui::TableModel& track_model() const noexcept { return *model_; }
    /// Gives the title and the detail of the notice on the screen, or an empty text.
    [[nodiscard]] std::string notice_text() const;
    /// Tells if the Copy button is enabled.
    [[nodiscard]] bool can_copy() const noexcept;

private:
    /// Makes the widgets.
    void build();
    /// Runs a job on the worker thread. The previous job must be finished.
    void run_worker(std::function<void()> job);
    /// Shows the image that the worker read, or the error.
    void apply_disc(std::filesystem::path image, Result<fs::SacdDisc> disc);
    /// Shows the result of a copy.
    void apply_report(Result<SacdCopyReport> report);
    /// Gives the chosen area of the open image, or nothing.
    [[nodiscard]] const fs::SacdArea* area() const noexcept;
    /// Makes the rows of the track table again.
    void update_rows();
    /// Enables the controls that fit the state, the area and the format.
    void set_state(State state);
    /// Shows a message above the table. An empty title hides the messages.
    void show_notice(ui::NoticeKind kind, const std::string& title, const std::string& detail);
    /// Asks for an image with the file dialog, then opens it.
    void choose_image();
    /// Asks for the output folder with the folder dialog.
    void choose_output_folder();
    /// Asks for a layout and a repaint.
    void relayout();

    ui::Root& root_;
    Shell& shell_;
    Poster post_;
    AppSettings& settings_;
    State state_{State::empty};
    std::filesystem::path image_;
    std::optional<fs::SacdDisc> disc_;
    bool multichannel_{false};
    std::optional<SacdCopyReport> report_;
    std::vector<std::string> track_status_;
    std::shared_ptr<ui::StringTableModel> model_;

    std::thread worker_;
    std::atomic<bool> cancel_{false};

    ui::TextField* image_field_{nullptr};
    ui::Button* browse_button_{nullptr};
    ui::Button* read_button_{nullptr};
    std::vector<ui::Notice*> notices_;
    ui::Label* album_label_{nullptr};
    ui::Label* areas_label_{nullptr};
    ui::Dropdown* area_list_{nullptr};
    ui::Table* table_{nullptr};
    ui::SegmentedControl* format_{nullptr};
    ui::Dropdown* rate_{nullptr};
    ui::CheckBox* overwrite_box_{nullptr};
    ui::TextField* output_dir_{nullptr};
    ui::Button* output_button_{nullptr};
    ui::Button* cancel_button_{nullptr};
    ui::Button* copy_button_{nullptr};
    ui::ProgressBar* progress_{nullptr};
    ui::Label* progress_text_{nullptr};
};

}  // namespace dc::dub::app
