// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#pragma once

/// @file
/// The Convert › Audio files page: a list of audio files, the output format, the rate, the bits, the dither, the DSD
/// rate and the output folder, and a conversion with dc::dub::convert_audio() on a worker thread. The results come
/// back to the UI thread through the post function.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/dub/audio_convert.hpp>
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

/// The PCM rates of the rate list after "Keep the rate", in Hz.
inline constexpr std::array<u32, 6> kConvertRates{44'100, 48'000, 88'200, 96'000, 176'400, 192'000};

/// The DSD rates of the DSD rate list: DSD64, DSD128 and DSD256.
inline constexpr std::array<u32, 3> kConvertDsdRates{2'822'400, 5'644'800, 11'289'600};

/// Tells if a file name has an audio extension that the page adds from a folder.
[[nodiscard]] bool is_audio_file_name(const std::filesystem::path& file);

/// The widgets and the logic of the Convert › Audio files page.
class ConvertAudioPage {
public:
    /// What the page does now.
    enum class State {
        idle,        ///< The list can change.
        converting,  ///< The worker converts the files.
    };

    /// Builds the widgets in the page of the shell. The root, the shell and the settings must live longer than the
    /// page.
    ConvertAudioPage(ui::Root& root, Shell& shell, Poster post, AppSettings& settings);
    /// Stops a conversion and waits for the worker.
    ~ConvertAudioPage();
    ConvertAudioPage(const ConvertAudioPage&) = delete;
    ConvertAudioPage& operator=(const ConvertAudioPage&) = delete;

    /// Adds files to the list. A folder adds its audio files, with the files of its subfolders, in name order. A file
    /// that is in the list already is not added again.
    void add_files(const std::vector<std::filesystem::path>& paths);
    /// Removes all files from the list.
    void clear_files();
    /// Converts the files of the list on the worker thread.
    void start_convert();
    /// Asks the conversion to stop.
    void cancel();
    /// Waits until the worker thread stops. The tests use it.
    void wait_for_worker();

    /// Selects the output format. A format that the build cannot write is not selected.
    void choose_output(AudioOutput output);
    /// Selects the PCM rate: 0 keeps the rate, else an entry of kConvertRates.
    void choose_rate(u32 rate);
    /// Selects the bits: 0 keeps them, else 16, 24 or 32.
    void choose_bits(int bits);
    /// Selects the DSD rate: an entry of kConvertDsdRates.
    void choose_dsd_rate(u32 rate);
    /// Sets the output folder. Empty puts each output file next to its input.
    void set_output_folder(const std::filesystem::path& folder);
    /// Sets "Replace files".
    void set_overwrite(bool overwrite);

    /// Gives the state.
    [[nodiscard]] State state() const noexcept { return state_; }
    /// Gives the files of the list.
    [[nodiscard]] const std::vector<std::filesystem::path>& files() const noexcept { return files_; }
    /// Gives the report of the last conversion, if there is one.
    [[nodiscard]] const std::optional<AudioConvertReport>& last_report() const noexcept { return report_; }
    /// Gives the settings that a conversion would use now.
    [[nodiscard]] AudioConvertSettings current_settings() const;
    /// Gives the model of the file table.
    [[nodiscard]] const ui::TableModel& file_model() const noexcept { return *model_; }
    /// Gives the title and the detail of the notice on the screen, or an empty text.
    [[nodiscard]] std::string notice_text() const;
    /// Tells if the Convert button is enabled.
    [[nodiscard]] bool can_convert() const noexcept;

private:
    /// Makes the widgets.
    void build();
    /// Runs a job on the worker thread. The previous job must be finished.
    void run_worker(std::function<void()> job);
    /// Shows the result of a conversion.
    void apply_report(Result<AudioConvertReport> report);
    /// Makes the rows of the file table again.
    void update_rows();
    /// Enables the controls that fit the state and the format.
    void set_state(State state);
    /// Shows a message above the table. An empty title hides the messages.
    void show_notice(ui::NoticeKind kind, const std::string& title, const std::string& detail);
    /// Asks for audio files with the file dialog, then adds them.
    void choose_files();
    /// Asks for the output folder with the folder dialog.
    void choose_output_folder();
    /// Asks for a layout and a repaint.
    void relayout();

    ui::Root& root_;
    Shell& shell_;
    Poster post_;
    AppSettings& settings_;
    State state_{State::idle};
    std::vector<AudioOutput> formats_;  ///< The formats of the format list: the formats that the build writes.
    std::vector<std::filesystem::path> files_;
    std::vector<std::string> status_;
    std::optional<AudioConvertReport> report_;
    std::shared_ptr<ui::StringTableModel> model_;

    std::thread worker_;
    std::atomic<bool> cancel_{false};

    ui::Button* add_button_{nullptr};
    ui::Button* clear_button_{nullptr};
    std::vector<ui::Notice*> notices_;
    ui::Table* table_{nullptr};
    ui::Dropdown* format_{nullptr};
    ui::Dropdown* rate_{nullptr};
    ui::Dropdown* bits_{nullptr};
    ui::Dropdown* dither_{nullptr};
    ui::Dropdown* dsd_rate_{nullptr};
    ui::CheckBox* tags_box_{nullptr};
    ui::CheckBox* overwrite_box_{nullptr};
    ui::TextField* output_dir_{nullptr};
    ui::Button* output_button_{nullptr};
    ui::Button* cancel_button_{nullptr};
    ui::Button* convert_button_{nullptr};
    ui::ProgressBar* progress_{nullptr};
    ui::Label* progress_text_{nullptr};
};

}  // namespace dc::dub::app
