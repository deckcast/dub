// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#pragma once

/// @file
/// The Create › DVD-Audio page: collect audio files into groups, choose the format of each group, and make a DVD-Audio
/// disc (the AUDIO_TS folder and a disc image) with dc::dub::make_dvd_audio(). The read of the files and the make run
/// on a worker thread; their results come back to the UI thread through the post function.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/dub/dvd_audio.hpp>
#include <deckcast/ui/ui.hpp>

#include "app_settings.hpp"
#include "page.hpp"
#include "shell.hpp"

#include <array>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace dc::dub::app {

/// The sample rates of the rate list, in its order.
inline constexpr std::array<u32, 6> kDvdAudioRates{44'100, 48'000, 88'200, 96'000, 176'400, 192'000};

/// Gives a short text for a format, for example "96 kHz, 24 bits, stereo".
[[nodiscard]] std::string describe_dvd_audio_format(const dvd::DvdAudioFormat& format);

/// The widgets and the logic of the Create › DVD-Audio page.
class DvdAudioPage : public PageBase, public BackgroundWorker {
public:
    /// What the page does now.
    enum class State {
        idle,     ///< The groups can change.
        reading,  ///< The worker reads the format of new files.
        making,   ///< The worker makes the disc.
    };

    /// Builds the widgets in the page of the shell. The root, the shell and the settings must live longer than the
    /// page.
    DvdAudioPage(ui::Root& root, Shell& shell, Poster post, AppSettings& settings);
    /// Stops a make and waits for the worker.
    ~DvdAudioPage();
    DvdAudioPage(const DvdAudioPage&) = delete;
    DvdAudioPage& operator=(const DvdAudioPage&) = delete;

    /// Adds audio files at the end of the current group, on the worker thread. The first file of an empty group sets
    /// the format of the group (see suggest_dvd_audio_format()).
    void add_files(const std::vector<std::filesystem::path>& files);
    /// Starts a new empty group after the last group, and makes it the current group. It does nothing when the last
    /// group is empty or the disc has 9 groups.
    void new_group();
    /// Removes the selected track. A group without tracks is removed too, unless it is the only group.
    void remove_selected();
    /// Removes all groups and tracks.
    void clear();
    /// Sets the format of the current group.
    void set_group_format(const dvd::DvdAudioFormat& format);
    /// Sets the output folder, which gets AUDIO_TS.
    void set_output_folder(const std::filesystem::path& folder);
    /// Sets the image file, or no image.
    void set_image_file(const std::optional<std::filesystem::path>& file);
    /// Makes the disc on the worker thread.
    void start_make();
    /// Asks the make to stop.
    void cancel();

    /// Gives the state.
    [[nodiscard]] State state() const noexcept { return state_; }
    /// Gives the groups.
    [[nodiscard]] const std::vector<DvdAudioGroupInput>& groups() const noexcept { return groups_; }
    /// Gives the current group (from 0): the group of the selected track, or the last group.
    [[nodiscard]] usize current_group() const noexcept { return current_; }
    /// Gives the report of the last make, if there is one.
    [[nodiscard]] const std::optional<DvdAudioReport>& last_report() const noexcept { return report_; }
    /// Gives the model of the track table.
    [[nodiscard]] const ui::TableModel& track_model() const noexcept { return *model_; }
    /// Tells if the Make button is enabled.
    [[nodiscard]] bool can_make() const noexcept;

private:
    /// One row of the table: the group and the track in it.
    struct RowRef {
        usize group{0};  ///< The group.
        usize track{0};  ///< The track in the group.
    };

    /// Makes the widgets.
    void build();
    /// Adds the files that the worker read, with the format for an empty group.
    void apply_files(std::vector<std::filesystem::path> files, Result<dvd::DvdAudioFormat> format);
    /// Shows the result of a make.
    void apply_report(Result<DvdAudioReport> report);
    /// Makes the rows of the table again, and the summary.
    void update_rows();
    /// Shows the format of the current group in the lists.
    void show_group_format();
    /// Sets the format of the current group from the lists.
    void format_from_lists();
    /// Enables the controls that fit the state.
    void set_state(State state);
    /// Asks for audio files with the file dialog.
    void choose_files();
    /// Asks for the output folder with the folder dialog.
    void choose_output_folder();

    AppSettings& settings_;
    State state_{State::idle};
    std::vector<DvdAudioGroupInput> groups_;
    std::vector<RowRef> rows_;
    usize current_{0};
    std::vector<std::string> status_;
    std::optional<DvdAudioReport> report_;
    std::shared_ptr<ui::StringTableModel> model_;

    ui::Button* add_button_{nullptr};
    ui::Button* group_button_{nullptr};
    ui::Button* remove_button_{nullptr};
    ui::Button* clear_button_{nullptr};
    ui::Label* summary_label_{nullptr};
    ui::Table* table_{nullptr};
    ui::Label* group_label_{nullptr};
    ui::Dropdown* rate_{nullptr};
    ui::Dropdown* bits_{nullptr};
    ui::Dropdown* channels_{nullptr};  ///< The channel assignment (mono, stereo or surround).
    ui::Dropdown* group2_{nullptr};    ///< The format of channel group 2.
    ui::Dropdown* order_{nullptr};     ///< The order of the surround samples.
    ui::CheckBox* overwrite_box_{nullptr};
    ui::TextField* output_folder_{nullptr};
    ui::Button* output_button_{nullptr};
    ui::CheckBox* image_box_{nullptr};
    ui::TextField* image_file_{nullptr};
    ui::Button* cancel_button_{nullptr};
    ui::Button* make_button_{nullptr};
    ui::ProgressBar* progress_{nullptr};
    ui::Label* progress_text_{nullptr};
};

}  // namespace dc::dub::app
