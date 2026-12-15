// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The Create › Audio CD page: CD mastering on a disc timeline (milestone 6). The page adds audio files and CUE
/// sheets, and opens and saves Dub CD projects (.dubcd). The timeline view moves, trims and splits events on two
/// layers, and moves track and index markers. The page sets fades, gain, mute and effects of an event, the CD-Text,
/// ISRC, pause and flags of a track, and the CD-Text, UPC and length of the disc. Each edit is a named step of the
/// undo history. The transport plays the disc with a shuttle from -2× to 2×. The clip check finds full-scale runs.
/// The page exports a DDP fileset or WAV and CUE, and sends WAV and CUE to the Burn page. dc::dub::CdProject does
/// the work; decoding, the clip check and the exports run on a worker thread.

#include <deckcast/audio/output.hpp>
#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/dub/cd_project.hpp>
#include <deckcast/mastering/timecode.hpp>
#include <deckcast/ui/ui.hpp>

#include "app_settings.hpp"
#include "cd_timeline_view.hpp"
#include "sacd_page.hpp"
#include "shell.hpp"

#include <array>
#include <atomic>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace dc::dub::app {

class CdPreviewSource;

/// The time formats of the time format list, in their order.
inline constexpr std::array<mastering::TimeFormat, 9> kCdTimeFormats{
    mastering::TimeFormat::cd_time,       mastering::TimeFormat::time,          mastering::TimeFormat::seconds,
    mastering::TimeFormat::samples,       mastering::TimeFormat::smpte_24,      mastering::TimeFormat::smpte_25,
    mastering::TimeFormat::smpte_2997_nd, mastering::TimeFormat::smpte_2997_df, mastering::TimeFormat::smpte_30,
};

/// The effects of the effect list: "eq3" of dc_mastering, then the dc_fx effects for a whole event.
inline constexpr std::array<std::string_view, 8> kCdEffectKinds{"eq3",     "filter", "echo", "reverb",
                                                                "flanger", "phaser", "gate", "bitcrusher"};

/// The settings of an event that the event row sets.
struct CdEventSettings {
    f64 gain_db{0.0};          ///< The gain, in dB.
    bool mute{false};          ///< The event is silent.
    mastering::Fade fade_in;   ///< The fade at the start.
    mastering::Fade fade_out;  ///< The fade at the end.
};

/// The widgets and the logic of the Create › Audio CD page.
class CdAudioPage {
public:
    /// What the page does now.
    enum class State {
        idle,  ///< The project can change.
        busy,  ///< The worker decodes, checks or exports.
    };

    /// Builds the widgets in the page of the shell. The root, the shell and the settings must live longer than the
    /// page.
    CdAudioPage(ui::Root& root, Shell& shell, Poster post, AppSettings& settings);
    /// Stops the playback and the worker.
    ~CdAudioPage();
    CdAudioPage(const CdAudioPage&) = delete;
    CdAudioPage& operator=(const CdAudioPage&) = delete;

    /// Starts an empty project.
    void new_project();
    /// Opens a project file on the worker thread.
    void open_project(const std::filesystem::path& file);
    /// Saves the project to a file.
    void save_project(const std::filesystem::path& file);
    /// Imports a CUE sheet on the worker thread. It replaces the timeline as one undo step.
    void import_cue(const std::filesystem::path& cue);
    /// Decodes audio files on the worker thread and appends each to the end of the disc with a track marker.
    void add_files(const std::vector<std::filesystem::path>& files);

    /// File › Open: asks for a project file with the file dialog and opens it.
    void ask_open();
    /// File › Save: saves to the project file, or asks for one when the project has none.
    void save();
    /// File › Save as: asks for a project file with the file dialog and saves to it.
    void ask_save_as();
    /// File › Import CUE sheet: asks for a CUE sheet with the file dialog and imports it.
    void ask_import_cue();
    /// Opens a path by its extension: a project file (.dubcd) opens, a CUE sheet imports, and an audio file is added.
    void open_path(const std::filesystem::path& path);

    /// Undoes the last edit.
    void undo();
    /// Does the last undone edit again.
    void redo();
    /// Splits the selected event, or the event under the cursor, at the cursor.
    void split_at_cursor();
    /// Adds a track marker at the cursor, with the pause of the disc.
    void add_track_marker();
    /// Adds an index marker at the cursor.
    void add_index_marker();
    /// Deletes the selected event or marker.
    void delete_selected();
    /// Sets the gain, the mute and the fades of the selected event, as one undo step.
    void apply_event(const CdEventSettings& settings);
    /// Adds an effect of kCdEffectKinds to the selected event. "eq3" takes the low, mid and high gain in dB.
    void add_effect(std::string_view kind, f32 low_db = 0, f32 mid_db = 0, f32 high_db = 0);
    /// Removes the effects of the selected event.
    void clear_effects();
    /// Sets the data and the pause (in sectors) of the selected track, as one undo step.
    void apply_track(const mastering::TrackData& data, s64 pause);
    /// Sets the data of the disc.
    void apply_disc(const mastering::DiscData& disc);
    /// Selects the time format of the ruler, the track list and the times of the page.
    void set_time_format(mastering::TimeFormat format);
    /// Selects a row of the track list and its track marker.
    void select_track_row(usize row);

    /// Starts the clip check of the whole disc on the worker thread.
    void check_clips();
    /// Writes a DDP fileset to a folder on the worker thread.
    void export_ddp(const std::filesystem::path& folder);
    /// Writes a WAV file and a CUE sheet to a folder on the worker thread.
    void export_wav_cue(const std::filesystem::path& folder, const std::string& name);
    /// Writes WAV and CUE to the output folder on the worker thread, then gives the CUE sheet to the burn function.
    void burn();
    /// Asks the worker to stop.
    void cancel();
    /// Waits until the worker thread stops. The tests use it.
    void wait_for_worker();

    /// Plays from the cursor, or from the pause position.
    void play();
    /// Pauses the playback and keeps the position.
    void pause();
    /// Stops the playback and puts the play position back to the cursor.
    void stop();
    /// Sets the playback rate, from -2 to 2. A negative rate plays backward.
    void set_rate(f64 rate);
    /// Selects the audio API of the playback. The tests use audio::Backend::null.
    void set_audio_backend(audio::Backend backend) noexcept { audio_backend_ = backend; }
    /// Sets the function that opens the Burn page with a CUE sheet.
    void set_burn_action(std::function<void(const std::filesystem::path&)> fn) { burn_action_ = std::move(fn); }

    /// Gives the project.
    [[nodiscard]] CdProject& project() noexcept { return project_; }
    /// Gives the timeline view.
    [[nodiscard]] CdTimelineView& view() noexcept { return *view_; }
    /// Gives the state.
    [[nodiscard]] State state() const noexcept { return state_; }
    /// Gives the model of the track list.
    [[nodiscard]] const ui::TableModel& track_model() const noexcept { return *model_; }
    /// Gives the text of the status line: the time remaining, the tracks and the file.
    [[nodiscard]] std::string status_text() const;
    /// Gives the text of the undo button, for example "Undo Move Event", or "Undo" when there is nothing to undo.
    [[nodiscard]] std::string undo_text() const;
    /// Gives the title and the detail of the notice on the screen, or an empty text.
    [[nodiscard]] std::string notice_text() const;
    /// Tells if the playback runs.
    [[nodiscard]] bool playing() const noexcept { return playing_; }
    /// Gives the play position, in samples.
    [[nodiscard]] f64 play_position() const noexcept;
    /// Gives the result of the last clip check, if there is one.
    [[nodiscard]] const std::optional<mastering::ClipCheck>& last_clip_check() const noexcept { return clip_check_; }
    /// Gives the report of the last export, if there is one.
    [[nodiscard]] const std::optional<mastering::DiscExportReport>& last_export() const noexcept { return export_; }

private:
    /// Makes the widgets.
    void build();
    /// Makes the header row, the notices and the edit row.
    void build_top(ui::Stack& page);
    /// Makes the transport row, the event row, the track row, the disc row and the export row.
    void build_bottom(ui::Stack& page);
    /// Runs a job on the worker thread. The previous job must be finished.
    void run_worker(std::function<void()> job);
    /// Starts a worker job with a progress text. The job gets a progress function that posts the fraction.
    void start_job(const std::string& what, std::function<void(const std::function<bool(f64)>&)> job);
    /// Puts a project from the worker in place of the open project.
    void apply_project(Result<CdProject> result, const std::string& what, const std::string& done);
    /// Shows the report of an export.
    void apply_export(Result<mastering::DiscExportReport> result, const std::string& what,
                      const std::filesystem::path& cue);
    /// Shows the result of an edit, and updates the page after a good edit.
    void after_edit(const Result<void>& result, const std::string& what);
    /// Updates the track list, the status, the undo buttons, the fields and the controls from the project.
    void refresh();
    /// Fills the event, track and disc fields from the selection and the disc.
    void fill_fields();
    /// Enables the controls that fit the state and the selection.
    void update_controls();
    /// Shows a message above the timeline. An empty title hides the messages.
    void show_notice(ui::NoticeKind kind, const std::string& title, const std::string& detail);
    /// Gives a sample position as text in the time format.
    [[nodiscard]] std::string time_text(s64 samples) const;
    /// Parses a time in the time format, in sectors, or gives nothing.
    [[nodiscard]] std::optional<s64> parse_sectors(const std::string& text) const;
    /// Makes the player for the current timeline and starts the output at a position.
    void start_preview(f64 position);
    /// Closes the output and the player.
    void close_preview();
    /// Makes the player again after an edit while the playback runs.
    void restart_preview();
    /// Uses a key that the timeline view did not use: Space plays or pauses, Ctrl+Z undoes, Ctrl+Y redoes.
    bool on_key(const ui::KeyEvent& event);
    /// Asks for files with the file dialog and calls a function with the choice.
    void choose(ui::FileDialogOptions options, std::function<void(const std::vector<std::filesystem::path>&)> fn);
    /// Asks for a layout and a repaint.
    void relayout();

    ui::Root& root_;
    Shell& shell_;
    Poster post_;
    AppSettings& settings_;
    State state_{State::idle};
    CdProject project_;
    mastering::TimeFormat format_{mastering::TimeFormat::cd_time};
    std::optional<mastering::ClipCheck> clip_check_;
    std::optional<mastering::DiscExportReport> export_;
    std::function<void(const std::filesystem::path&)> burn_action_;
    std::shared_ptr<ui::StringTableModel> model_;
    std::vector<u64> row_tracks_;  ///< The track marker of each row of the track list.
    bool syncing_{false};          ///< The page changes the selection; do not react to it.

    std::thread worker_;
    std::atomic<bool> cancel_{false};

    audio::Backend audio_backend_{audio::Backend::automatic};
    std::unique_ptr<CdPreviewSource> source_;  // Before output_: the output renders the source.
    std::unique_ptr<audio::AudioOutput> output_;
    bool playing_{false};
    f64 rate_{1.0};
    f64 resume_at_{-1.0};  ///< The position of a pause, or -1.

    CdTimelineView* view_{nullptr};
    std::vector<ui::Notice*> notices_;
    ui::Label* status_label_{nullptr};
    ui::Label* position_label_{nullptr};
    ui::Label* rate_label_{nullptr};
    ui::Label* selection_label_{nullptr};
    ui::Button* undo_button_{nullptr};
    ui::Button* redo_button_{nullptr};
    ui::Button* play_button_{nullptr};
    ui::Button* cancel_button_{nullptr};
    ui::Dropdown* format_list_{nullptr};
    ui::CheckBox* snap_box_{nullptr};
    ui::CheckBox* ripple_box_{nullptr};
    ui::Slider* shuttle_{nullptr};
    ui::ProgressBar* progress_{nullptr};
    ui::Label* progress_text_{nullptr};
    ui::Table* table_{nullptr};
    // The event row.
    ui::TextField* gain_field_{nullptr};
    ui::CheckBox* mute_box_{nullptr};
    ui::Dropdown* fade_in_shape_{nullptr};
    ui::TextField* fade_in_field_{nullptr};
    ui::Dropdown* fade_out_shape_{nullptr};
    ui::TextField* fade_out_field_{nullptr};
    ui::Dropdown* effect_list_{nullptr};
    ui::TextField* eq_field_{nullptr};
    // The track row.
    ui::TextField* title_field_{nullptr};
    ui::TextField* performer_field_{nullptr};
    ui::TextField* isrc_field_{nullptr};
    ui::TextField* pause_field_{nullptr};
    ui::CheckBox* emphasis_box_{nullptr};
    ui::CheckBox* copy_box_{nullptr};
    // The disc row.
    ui::TextField* disc_title_field_{nullptr};
    ui::TextField* disc_performer_field_{nullptr};
    ui::TextField* upc_field_{nullptr};
    ui::Dropdown* minutes_list_{nullptr};
    ui::CheckBox* cd_text_box_{nullptr};
    std::vector<ui::Widget*> project_controls_;  ///< The controls that need the idle state.
    std::vector<ui::Widget*> event_controls_;    ///< The controls that need a selected event.
    std::vector<ui::Widget*> track_controls_;    ///< The controls that need a selected track.
};

}  // namespace dc::dub::app
