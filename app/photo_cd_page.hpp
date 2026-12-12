// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#pragma once

/// @file
/// The Copy › Photo CD page: open a Photo CD image (CUE, BIN or ISO), see its pictures and a preview
/// of each, and copy them to PNG or TIFF files at a size that the user selects with
/// dc::dub::copy_photo_cd(). The read and the copy run on a worker thread; their results come back
/// to the UI thread through the post function.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/dub/photo_cd_copy.hpp>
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

/// Gives the size of a level as text, for example "16Base (3072 x 2048)".
[[nodiscard]] std::string describe_pcd_level(fs::PcdLevel level);

/// Turns an RGB picture into an image for an ImageView.
[[nodiscard]] ui::Image to_ui_image(const fs::PcdRgb& picture);

/// A Photo CD that the worker read: the facts and the thumbnail of each picture.
struct OpenPhotoCd {
    PhotoCdDisc disc;                                      ///< The facts.
    std::vector<std::shared_ptr<const ui::Image>> thumbs;  ///< The upright thumbnails; nullptr when one did not decode.
};

/// The widgets and the logic of the Copy › Photo CD page.
class PhotoCdPage {
public:
    /// What the page does now.
    enum class State {
        empty,    ///< No image is open.
        reading,  ///< The worker reads the disc and the thumbnails.
        ready,    ///< An image is open.
        copying,  ///< The worker copies the pictures.
    };

    /// Builds the widgets in the page of the shell. The root, the shell and the settings must live
    /// longer than the page.
    PhotoCdPage(ui::Root& root, Shell& shell, Poster post, AppSettings& settings);
    /// Stops a copy and waits for the worker.
    ~PhotoCdPage();
    PhotoCdPage(const PhotoCdPage&) = delete;
    PhotoCdPage& operator=(const PhotoCdPage&) = delete;

    /// Reads the disc and the thumbnails of an image file on the worker thread, then shows them.
    void open_image(const std::filesystem::path& image);
    /// Copies the pictures on the worker thread.
    void start_copy();
    /// Asks the copy to stop.
    void cancel();
    /// Waits until the worker thread stops. The tests use it.
    void wait_for_worker();

    /// Shows the thumbnail and the facts of a picture (index from 0).
    void preview(usize index);
    /// Chooses the picture format.
    void choose_format(PictureFormat format);
    /// Chooses the size.
    void choose_level(fs::PcdLevel level);
    /// Sets the output folder.
    void set_output_folder(const std::filesystem::path& folder);

    /// Gives the state.
    [[nodiscard]] State state() const noexcept { return state_; }
    /// Gives the open disc, if one is open.
    [[nodiscard]] const std::optional<OpenPhotoCd>& disc() const noexcept { return disc_; }
    /// Gives the report of the last copy, if there is one.
    [[nodiscard]] const std::optional<PhotoCdCopyReport>& last_report() const noexcept { return report_; }
    /// Gives the model of the picture table.
    [[nodiscard]] const ui::TableModel& picture_model() const noexcept { return *model_; }
    /// Gives the image of the preview, or nullptr.
    [[nodiscard]] const std::shared_ptr<const ui::Image>& preview_image() const noexcept { return preview_->image(); }
    /// Gives the title and the detail of the notice on the screen, or an empty text.
    [[nodiscard]] std::string notice_text() const;
    /// Tells if the Copy button is enabled.
    [[nodiscard]] bool can_copy() const noexcept;

private:
    /// Makes the widgets.
    void build();
    /// Runs a job on the worker thread. The previous job must be finished.
    void run_worker(std::function<void()> job);
    /// Shows the disc that the worker read, or the error.
    void apply_disc(std::filesystem::path image, Result<OpenPhotoCd> disc);
    /// Shows the result of a copy.
    void apply_report(Result<PhotoCdCopyReport> report);
    /// Makes the rows of the picture table again.
    void update_rows();
    /// Enables the controls that fit the state.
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
    std::optional<OpenPhotoCd> disc_;
    std::optional<PhotoCdCopyReport> report_;
    std::vector<std::string> status_;
    std::shared_ptr<ui::StringTableModel> model_;

    std::thread worker_;
    std::atomic<bool> cancel_{false};

    ui::TextField* image_field_{nullptr};
    ui::Button* browse_button_{nullptr};
    ui::Button* read_button_{nullptr};
    std::vector<ui::Notice*> notices_;
    ui::Label* disc_label_{nullptr};
    ui::Table* table_{nullptr};
    ui::ImageView* preview_{nullptr};
    ui::Label* preview_label_{nullptr};
    ui::SegmentedControl* format_{nullptr};
    ui::Dropdown* level_{nullptr};
    ui::Dropdown* color_{nullptr};
    ui::CheckBox* upright_box_{nullptr};
    ui::CheckBox* overwrite_box_{nullptr};
    ui::TextField* output_dir_{nullptr};
    ui::Button* output_button_{nullptr};
    ui::Button* cancel_button_{nullptr};
    ui::Button* copy_button_{nullptr};
    ui::ProgressBar* progress_{nullptr};
    ui::Label* progress_text_{nullptr};
};

}  // namespace dc::dub::app
