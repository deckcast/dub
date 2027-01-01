// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#pragma once

/// @file
/// The Copy › LaserDisc or tape page: open a decoded capture, look at its frames, go to a chapter, and export the
/// video, the sound, one frame or the digital track. For a raw capture of a LaserDisc, the page decodes it first, then
/// opens the result. The open, the decodes and the export run on the worker thread; their results come back to the UI
/// thread through the post function.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/dub/capture_copy.hpp>
#include <deckcast/dub/raw_capture.hpp>
#include <deckcast/ui/image_view.hpp>
#include <deckcast/ui/ui.hpp>

#include "app_settings.hpp"
#include "page.hpp"
#include "shell.hpp"

#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace dc::dub::app {

/// One entry of the export list.
struct CaptureExportChoice {
    CaptureOutput output{CaptureOutput::video};  ///< What the export writes.
    std::string extension;                       ///< The extension of the file, with the dot.
    std::string name;                            ///< The text in the list.
    usize sound_index{0};                        ///< The analogue sound file, from 0.
};

/// Gives the exports that a capture permits. For example, a capture without a digital track has no disc image.
[[nodiscard]] std::vector<CaptureExportChoice> capture_export_choices(const CaptureViewer& capture);

/// The widgets and the logic of the Copy › LaserDisc or tape page.
class CapturePage : public PageBase, public BackgroundWorker {
public:
    /// What the page does now.
    enum class State {
        empty,      ///< No capture is open.
        reading,    ///< The worker opens the capture.
        ready,      ///< A capture is open. The worker can decode a frame.
        exporting,  ///< The worker writes an export.
        raw,        ///< A raw capture is open. It has no frames before the decode.
        decoding,   ///< The worker decodes the raw capture.
    };

    /// Builds the widgets in the page of the shell. The root, the shell and the settings must live longer than the
    /// page.
    CapturePage(ui::Root& root, Shell& shell, Post post, AppSettings& settings);
    /// Stops an export and waits for the worker.
    ~CapturePage() override;
    CapturePage(const CapturePage&) = delete;
    CapturePage& operator=(const CapturePage&) = delete;

    /// Opens a capture from any of its files on the worker thread, then shows its facts and its first frame.
    void open_capture(const std::filesystem::path& file);
    /// Shows a frame (from 0). While the worker decodes a frame, only the last frame that was asked for comes next.
    void show_frame(u64 frame);
    /// Shows the first frame of a chapter (index from 0 in the list of the chapters).
    void show_chapter(usize index);
    /// Selects an export (index from 0 in choices()).
    void choose_export(usize index);
    /// Sets the first and the last frame of the export, as the user counts them (from 1). For a raw capture, the
    /// numbers are the seconds of the start and the end.
    void set_range(u64 first, u64 last);
    /// Sets the output folder.
    void set_output_folder(const std::filesystem::path& folder);
    /// Sets "Replace files".
    void set_overwrite(bool overwrite);
    /// Writes the export on the worker thread. For a raw capture, it decodes the capture, then opens the result.
    void start_export();
    /// Asks the open, the export or the decode to stop.
    void cancel();

    /// Gives the state.
    [[nodiscard]] State state() const noexcept { return state_; }
    /// Gives the open capture, or nullptr. The worker can use it while the state is ready.
    [[nodiscard]] const CaptureViewer* capture() const noexcept { return capture_.get(); }
    /// Gives the facts of the open raw capture, if there is one.
    [[nodiscard]] const std::optional<RawCaptureInfo>& raw_capture() const noexcept { return raw_; }
    /// Gives the frame on the screen, if there is one.
    [[nodiscard]] std::optional<u64> shown_frame() const noexcept { return shown_; }
    /// Gives the text below the picture.
    [[nodiscard]] const std::string& frame_text() const noexcept { return frame_label_->text(); }
    /// Gives the picture on the screen, or nullptr.
    [[nodiscard]] const std::shared_ptr<const ui::Image>& picture() const noexcept { return picture_->image(); }
    /// Gives the chapters of the capture.
    [[nodiscard]] const std::vector<CaptureChapter>& chapters() const noexcept { return chapters_; }
    /// Gives the entries of the export list.
    [[nodiscard]] const std::vector<CaptureExportChoice>& choices() const noexcept { return choices_; }
    /// Gives the model of the table with the facts.
    [[nodiscard]] const ui::TableModel& fact_model() const noexcept { return *model_; }
    /// Gives the file that the last export or decode wrote. Empty before the first export and after a failure.
    [[nodiscard]] const std::filesystem::path& exported() const noexcept { return exported_; }
    /// Tells if the Export button is enabled.
    [[nodiscard]] bool can_export() const noexcept {
        return (state_ == State::ready && !choices_.empty()) || (state_ == State::raw && raw_->decodable());
    }

private:
    /// What the worker gives after the open: a capture with its chapters, or the facts of a raw capture.
    struct Opened {
        std::optional<RawCaptureInfo> raw;
        std::shared_ptr<CaptureViewer> capture;
        std::vector<CaptureChapter> chapters;
    };

    /// What the worker gives after a decode: its report, and the set that it wrote.
    struct Decoded {
        RawDecodeReport report;
        Opened opened;
    };

    /// Opens a capture and finds its chapters, or examines a raw capture, on the worker thread.
    [[nodiscard]] static Result<Opened> read_capture(const std::filesystem::path& file, const JobControl& control);

    /// Makes the widgets.
    void build();
    /// Makes the row with the file name.
    void build_header(ui::Stack& page);
    /// Makes the picture, the frame controls and the table with the facts.
    void build_viewer(ui::Stack& page);
    /// Makes the rows of the export and the progress.
    void build_export(ui::Stack& page);
    /// Shows the capture that the worker opened, or the error.
    void apply_capture(const std::filesystem::path& file, Result<Opened> opened);
    /// Decodes the frame wanted_ on the worker thread.
    void load_frame();
    /// Shows a decoded frame, then decodes the next one when the user asked for another frame.
    void apply_frame(Result<CaptureFrame> frame);
    /// Shows the facts of a raw capture and prepares the controls for its decode.
    void show_raw_capture();
    /// Decodes the raw capture on the worker thread.
    void start_decode();
    /// Opens the result of a decode, or shows its error.
    void apply_decode(Result<Decoded> decoded);
    /// Tells if the output folder is set. If not, it shows a notice.
    [[nodiscard]] bool has_output_folder();
    /// Shows that a job failed or was cancelled, and empties the progress.
    /// @param job    The name of the job in the notice, for example "export".
    /// @param error  The error of the job.
    void show_failure(const std::string& job, const Error& error);
    /// Shows the end of a job, with its summary and its warnings.
    /// @param job      The name of the job in the notice, for example "export".
    /// @param file     The file that the job wrote.
    /// @param summary  What the file has.
    /// @param warnings The problems.
    void show_success(const std::string& job, const std::filesystem::path& file, const std::string& summary,
                      const std::vector<std::string>& warnings);
    /// Shows the result of an export.
    void apply_export(const std::filesystem::path& file, Result<CaptureExportReport> report);
    /// Reads the first and the last frame from their fields. Gives no value when they are not correct.
    [[nodiscard]] std::optional<analog::FrameRange> range() const;
    /// Gives the file of an export: the name of the capture in the output folder.
    [[nodiscard]] std::filesystem::path export_file(const CaptureExportChoice& choice, u64 first) const;
    /// Enables the controls that fit the state and the export.
    void set_state(State state);
    /// Asks for a capture with the file dialog, then opens it.
    void choose_file();
    /// Asks for the output folder with the folder dialog.
    void choose_output_folder();

    AppSettings& settings_;
    State state_{State::empty};
    std::filesystem::path file_;
    std::shared_ptr<CaptureViewer> capture_;
    std::optional<RawCaptureInfo> raw_;
    std::vector<CaptureChapter> chapters_;
    std::vector<CaptureExportChoice> choices_;
    std::filesystem::path exported_;
    std::optional<u64> shown_;
    u64 wanted_{0};
    bool loading_{false};  ///< The worker decodes a frame.
    std::shared_ptr<ui::StringTableModel> model_;

    ui::TextField* file_field_{nullptr};
    ui::Button* browse_button_{nullptr};
    ui::Button* open_button_{nullptr};
    ui::ImageView* picture_{nullptr};
    ui::IconButton* back_button_{nullptr};
    ui::Slider* position_{nullptr};
    ui::IconButton* next_button_{nullptr};
    ui::Label* frame_label_{nullptr};
    ui::Table* table_{nullptr};
    ui::Dropdown* chapter_list_{nullptr};
    ui::Dropdown* export_list_{nullptr};
    ui::Label* range_label_{nullptr};
    ui::TextField* first_field_{nullptr};
    ui::TextField* last_field_{nullptr};
    ui::CheckBox* colour_box_{nullptr};
    ui::CheckBox* overwrite_box_{nullptr};
    ui::TextField* output_dir_{nullptr};
    ui::Button* output_button_{nullptr};
    ui::Button* cancel_button_{nullptr};
    ui::Button* export_button_{nullptr};
    ui::ProgressBar* progress_{nullptr};
    ui::Label* progress_text_{nullptr};
};

}  // namespace dc::dub::app
