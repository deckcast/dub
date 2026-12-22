// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The Create › SACD master page (milestone 8, step 5): an SACD album project of core `dc_sacd`. The page adds DSD and
/// PCM files as tracks, edits the album text and the tracks (title, performer, ISRC, gain and fades), shows the rules
/// check, and writes the outputs (step 6): the DSDIFF Edited Master of an area with dc::dub::write_dsd_master(), the
/// SACD disc image with dc::dub::write_sacd_disc_image(), the CD layer with dc::dub::write_sacd_cd_layer() and the
/// SA-CD audio DVD with dc::dub::write_sacd_audio_dvd(). The
/// probe of the files and the outputs run on the worker thread; their results come back to the UI thread through the
/// post function.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/dub/dsd_project.hpp>
#include <deckcast/dub/sacd_outputs.hpp>
#include <deckcast/sacd/check.hpp>
#include <deckcast/sacd/project.hpp>
#include <deckcast/ui/ui.hpp>

#include "app_settings.hpp"
#include "page.hpp"
#include "shell.hpp"

#include <atomic>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace dc::dub::app {

/// The widgets and the logic of the Create › SACD master page.
class SacdMasterPage : public PageBase, public BackgroundWorker {
public:
    /// What the page does now.
    enum class State {
        ready,      ///< The project can be changed.
        adding,     ///< The worker probes files to add.
        mastering,  ///< The worker writes an output: a master, an image or the CD layer.
    };

    /// Builds the widgets in the page of the shell, with a new project. The root, the shell and the settings must live
    /// longer than the page.
    SacdMasterPage(ui::Root& root, Shell& shell, Poster post, AppSettings& settings);
    /// Stops a job and waits for the worker.
    ~SacdMasterPage();
    SacdMasterPage(const SacdMasterPage&) = delete;
    SacdMasterPage& operator=(const SacdMasterPage&) = delete;

    /// Starts a new project with a title. Unsaved changes are lost.
    void new_project(const std::string& title);
    /// Opens a project file. It shows the error and gives it when the file cannot be read.
    Result<void> open(const std::filesystem::path& file);
    /// Saves the project to a file, which becomes the file of the page.
    Result<void> save(const std::filesystem::path& file);

    /// Adds audio files at the end of the shown area, on the worker thread.
    void add_files(std::vector<std::filesystem::path> files);
    /// Shows the stereo area (false) or the multi-channel area (true). An area that the disc does not have is made:
    /// the multi-channel area with 6 channels.
    void choose_area(bool multichannel);
    /// Sets the kind of the multi-channel area: 0 for none (it is removed), 5 or 6 channels.
    void set_multichannel_channels(u32 channels);

    /// Sets the album title, the album artist and the disc image name.
    void set_album(const std::string& title, const std::string& artist, const std::string& image_name);
    /// Selects a track of the shown area.
    void select_track(usize index);
    /// Sets the title, the performer and the ISRC of the selected track.
    void set_track_text(const std::string& title, const std::string& performer, const std::string& isrc);
    /// Sets the gain and the fades (in SACD frames) of the clip of the selected track.
    void set_clip_edits(f32 gain_db, u64 fade_in, u64 fade_out);
    /// Moves the selected track (and its clip) up (-1) or down (+1).
    void move_track(int step);
    /// Removes the selected track and its clip.
    void remove_track();

    /// Runs the rules check and shows the issues.
    void run_check();
    /// Writes the DSDIFF Edited Master of the shown area to a file, on the worker thread.
    void make_master(const std::filesystem::path& file);
    /// Writes the SACD disc image of the disc to a file, on the worker thread.
    void make_image(const std::filesystem::path& file, SacdImageSettings options = {});
    /// Writes the CD layer of the stereo area (WAV files, a CUE sheet and a DDP fileset if the settings have a DDP
    /// folder), on the worker thread.
    void make_cd_layer(CdLayerSettings options);
    /// Writes the SA-CD audio DVD of the disc (a DSF file for each track, and an image if the settings ask for one), on
    /// the worker thread.
    void make_audio_dvd(AudioDvdSettings options);
    /// Asks the job to stop.
    void cancel();

    /// Gives the state.
    [[nodiscard]] State state() const noexcept { return state_; }
    /// Gives the project.
    [[nodiscard]] const sacd::Project& project() const noexcept { return project_; }
    /// Gives the project file, or an empty path before the first save.
    [[nodiscard]] const std::filesystem::path& file() const noexcept { return file_; }
    /// Tells if the page shows the multi-channel area.
    [[nodiscard]] bool multichannel() const noexcept { return multichannel_; }
    /// Gives the selected track, if one is selected.
    [[nodiscard]] std::optional<usize> selected_track() const noexcept { return selected_; }
    /// Gives the model of the track table.
    [[nodiscard]] const ui::TableModel& track_model() const noexcept { return *tracks_; }
    /// Gives the model of the issue table.
    [[nodiscard]] const ui::TableModel& issue_model() const noexcept { return *issues_; }
    /// Gives the issues of the last check.
    [[nodiscard]] const std::vector<sacd::Issue>& issues() const noexcept { return issue_list_; }
    /// Gives the report of the last master, if there is one.
    [[nodiscard]] const std::optional<DsdMasterReport>& last_report() const noexcept { return report_; }
    /// Gives the report of the last disc image, if there is one.
    [[nodiscard]] const std::optional<SacdImageResult>& last_image() const noexcept { return image_report_; }
    /// Gives the report of the last CD layer, if there is one.
    [[nodiscard]] const std::optional<CdLayerReport>& last_cd_layer() const noexcept { return cd_report_; }
    /// Gives the report of the last audio DVD, if there is one.
    [[nodiscard]] const std::optional<AudioDvdReport>& last_audio_dvd() const noexcept { return dvd_report_; }
    /// Tells if Make master can start: no job runs and the shown area has clips.
    [[nodiscard]] bool can_master() const noexcept;
    /// Tells if Make SACD image can start: no job runs and an area of the disc has clips.
    [[nodiscard]] bool can_make_image() const noexcept;
    /// Tells if Make CD layer can start: no job runs and the stereo area has clips.
    [[nodiscard]] bool can_make_cd_layer() const noexcept;

private:
    /// Makes the widgets.
    void build();
    /// Makes the header row: the file buttons and the jobs.
    void build_header(ui::Stack& page);
    /// Makes the album row and the area row.
    void build_album(ui::Stack& page);
    /// Makes the row that edits the selected track.
    void build_track_editor(ui::Stack& page);
    /// Gives the disc of the page (the first disc), which the project always has.
    [[nodiscard]] sacd::Disc& disc() noexcept;
    /// Gives the shown area, or nullptr when the disc does not have it.
    [[nodiscard]] sacd::Area* area() noexcept;
    /// Gives the shown area, or nullptr when the disc does not have it.
    [[nodiscard]] const sacd::Area* area() const noexcept;
    /// Puts the project into the fields and the tables.
    void refresh();
    /// Puts the selected track into the editor fields.
    void refresh_editor();
    /// Enables the controls that fit the state and the selection.
    void update_controls();
    /// Shows the result of the probe of added files.
    void finish_add(Result<sacd::Project> result, usize added);
    /// Starts an output job on the worker thread with a copy of the project. The job gets the copy, the progress
    /// function and the cancel flag, and gives a result. On the UI thread, done gets the value of a good result and
    /// gives the title and the text of the success notice. What names the output in the notices ("master").
    template <class Value, class Job, class Done>
    void start_output(const std::string& what, const std::string& target, Job job, Done done);
    /// Shows the file dialog and gives the chosen files to the function.
    void choose_files(bool save, bool many, const std::string& title, std::vector<ui::FileFilter> filters,
                      std::function<void(std::vector<std::filesystem::path>)> then, std::string file_name = {});

    AppSettings& settings_;                         ///< The settings of the program.
    sacd::Project project_;                         ///< The project.
    std::filesystem::path file_;                    ///< The project file, or empty.
    State state_{State::ready};                     ///< What the page does now.
    bool multichannel_{false};                      ///< The page shows the multi-channel area.
    bool syncing_{false};                           ///< The page sets fields, so their change functions do nothing.
    std::optional<usize> selected_;                 ///< The selected track of the shown area.
    std::vector<sacd::Issue> issue_list_;           ///< The issues of the last check.
    std::optional<DsdMasterReport> report_;         ///< The report of the last master.
    std::optional<SacdImageResult> image_report_;   ///< The report of the last disc image.
    std::optional<CdLayerReport> cd_report_;        ///< The report of the last CD layer.
    std::optional<AudioDvdReport> dvd_report_;      ///< The report of the last audio DVD.
    std::shared_ptr<ui::StringTableModel> tracks_;  ///< The rows of the track table.
    std::shared_ptr<ui::StringTableModel> issues_;  ///< The rows of the issue table.
    std::vector<ui::Widget*> edit_controls_;        ///< The controls that a job disables.
    ui::TextField* title_field_{nullptr};
    ui::TextField* artist_field_{nullptr};
    ui::TextField* image_field_{nullptr};
    ui::SegmentedControl* area_choice_{nullptr};
    ui::Dropdown* multichannel_list_{nullptr};
    ui::Label* area_label_{nullptr};
    ui::Table* track_table_{nullptr};
    ui::TextField* track_title_{nullptr};
    ui::TextField* track_performer_{nullptr};
    ui::TextField* track_isrc_{nullptr};
    ui::TextField* gain_field_{nullptr};
    ui::TextField* fade_in_field_{nullptr};
    ui::TextField* fade_out_field_{nullptr};
    ui::Button* up_button_{nullptr};
    ui::Button* down_button_{nullptr};
    ui::Button* remove_button_{nullptr};
    ui::Button* master_button_{nullptr};
    ui::Button* image_button_{nullptr};
    ui::Button* cd_button_{nullptr};
    ui::Button* dvd_button_{nullptr};
    ui::Button* cancel_button_{nullptr};
    ui::Table* issue_table_{nullptr};
    ui::ProgressBar* progress_{nullptr};
    ui::Label* progress_text_{nullptr};
};

}  // namespace dc::dub::app
