// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#pragma once

/// @file
/// The Create › Photo CD page: collect pictures (JPEG, PNG, BMP, GIF, TGA or Image Pacs) and
/// folders of pictures, see a preview of each, and make a Photo CD disc image (BIN and CUE) with
/// dc::dub::make_photo_cd(). The read of the pictures and the make run on a worker thread; their
/// results come back to the UI thread through the post function.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/dub/photo_cd_make.hpp>
#include <deckcast/ui/image_view.hpp>
#include <deckcast/ui/ui.hpp>

#include "app_settings.hpp"
#include "sacd_page.hpp"
#include "shell.hpp"

#include <atomic>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace dc::dub::app {

/// One picture for the new disc, as the worker read it.
struct MakeSource {
    std::filesystem::path file;              ///< The picture file.
    u32 width{0};                            ///< The width of the picture. 0 when it did not read.
    u32 height{0};                           ///< The height of the picture.
    std::shared_ptr<const ui::Image> thumb;  ///< A small upright copy for the preview, or nullptr.
    std::string error;                       ///< Why the picture did not read. Empty when it read.
};

/// Reads a picture for the page: its size and a thumbnail of at most 240 x 240 pixels. An Image
/// Pac gives its Base/16 level, upright.
[[nodiscard]] MakeSource read_make_source(const std::filesystem::path& file);

/// Sets the CD-i viewer of the make from the choice of the page: 0 none, 1 click to go on, 2 5 s,
/// 3 8 s, 4 15 s for each picture. Another value gives 8 s.
void apply_cdi_choice(int choice, PhotoCdMakeSettings& settings);

/// The widgets and the logic of the Create › Photo CD page.
class PhotoCdMakePage {
public:
    /// What the page does now.
    enum class State {
        idle,     ///< The list can change.
        reading,  ///< The worker reads new pictures.
        making,   ///< The worker makes the disc image.
    };

    /// Builds the widgets in the page of the shell. The root, the shell and the settings must live
    /// longer than the page.
    PhotoCdMakePage(ui::Root& root, Shell& shell, Poster post, AppSettings& settings);
    /// Stops a make and waits for the worker.
    ~PhotoCdMakePage();
    PhotoCdMakePage(const PhotoCdMakePage&) = delete;
    PhotoCdMakePage& operator=(const PhotoCdMakePage&) = delete;

    /// Adds pictures and the pictures of folders (sorted by name) at the end of the list, on the
    /// worker thread. A picture that is in the list already is not added again.
    void add_pictures(const std::vector<std::filesystem::path>& paths);
    /// Removes the selected picture.
    void remove_selected();
    /// Removes all pictures.
    void clear();
    /// Sets the BIN file of the disc image.
    void set_output_file(const std::filesystem::path& file);
    /// Makes the disc image on the worker thread.
    void start_make();
    /// Asks the make to stop.
    void cancel();
    /// Waits until the worker thread stops. The tests use it.
    void wait_for_worker();
    /// Shows the preview and the facts of a picture (index from 0).
    void preview(usize index);

    /// Gives the state.
    [[nodiscard]] State state() const noexcept { return state_; }
    /// Gives the pictures of the list.
    [[nodiscard]] const std::vector<MakeSource>& sources() const noexcept { return sources_; }
    /// Gives the report of the last make, if there is one.
    [[nodiscard]] const std::optional<PhotoCdMakeReport>& last_report() const noexcept { return report_; }
    /// Gives the model of the picture table.
    [[nodiscard]] const ui::TableModel& picture_model() const noexcept { return *model_; }
    /// Gives the image of the preview, or nullptr.
    [[nodiscard]] const std::shared_ptr<const ui::Image>& preview_image() const noexcept { return preview_->image(); }
    /// Gives the title and the detail of the notice on the screen, or an empty text.
    [[nodiscard]] std::string notice_text() const;
    /// Tells if the Make button is enabled.
    [[nodiscard]] bool can_make() const noexcept;

private:
    /// Makes the widgets.
    void build();
    /// Runs a job on the worker thread. The previous job must be finished.
    void run_worker(std::function<void()> job);
    /// Adds the pictures that the worker read.
    void apply_sources(std::vector<MakeSource> sources, std::vector<std::string> errors);
    /// Shows the result of a make.
    void apply_report(Result<PhotoCdMakeReport> report);
    /// Makes the rows of the picture table again, and the summary.
    void update_rows();
    /// Enables the controls that fit the state.
    void set_state(State state);
    /// Shows a message above the table. An empty title hides the messages.
    void show_notice(ui::NoticeKind kind, const std::string& title, const std::string& detail);
    /// Asks for pictures with the file dialog.
    void choose_pictures();
    /// Asks for a folder of pictures with the folder dialog.
    void choose_folder();
    /// Asks for the BIN file with the save dialog.
    void choose_output_file();
    /// Asks for a layout and a repaint.
    void relayout();

    ui::Root& root_;
    Shell& shell_;
    Poster post_;
    AppSettings& settings_;
    State state_{State::idle};
    std::vector<MakeSource> sources_;
    std::vector<std::string> status_;
    std::optional<PhotoCdMakeReport> report_;
    std::shared_ptr<ui::StringTableModel> model_;

    std::thread worker_;
    std::atomic<bool> cancel_{false};

    ui::Button* add_button_{nullptr};
    ui::Button* folder_button_{nullptr};
    ui::Button* remove_button_{nullptr};
    ui::Button* clear_button_{nullptr};
    std::vector<ui::Notice*> notices_;
    ui::Label* summary_label_{nullptr};
    ui::Table* table_{nullptr};
    ui::ImageView* preview_{nullptr};
    ui::Label* preview_label_{nullptr};
    ui::Dropdown* level_{nullptr};
    ui::Dropdown* color_{nullptr};
    ui::Dropdown* cdi_{nullptr};
    ui::CheckBox* overwrite_box_{nullptr};
    ui::TextField* output_file_{nullptr};
    ui::Button* output_button_{nullptr};
    ui::Button* cancel_button_{nullptr};
    ui::Button* make_button_{nullptr};
    ui::ProgressBar* progress_{nullptr};
    ui::Label* progress_text_{nullptr};
};

}  // namespace dc::dub::app
