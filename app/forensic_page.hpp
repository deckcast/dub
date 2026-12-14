// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#pragma once

/// @file
/// The Explore › Forensic image page: write a disc image as an E01 or Ex01 image, or a folder or a file as an L01
/// image, with the case facts. The page also verifies an E01, Ex01, L01 or Lx01 image against its stored digests.
/// The worker thread calls dc::dub::make_forensic_image() and dc::dub::verify_forensic_image(); the results come
/// back to the UI thread through the post function.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/dub/forensic_image.hpp>
#include <deckcast/ui/ui.hpp>

#include "sacd_page.hpp"
#include "shell.hpp"

#include <atomic>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace dc::dub::app {

/// The widgets and the logic of the Explore › Forensic image page.
class ForensicPage {
public:
    /// What the page does now.
    enum class State {
        idle,       ///< The fields can change.
        making,     ///< The worker writes a forensic image.
        verifying,  ///< The worker reads a forensic image and checks its digests.
    };

    /// Builds the widgets in the page of the shell. The root and the shell must live longer than the page.
    ForensicPage(ui::Root& root, Shell& shell, Poster post);
    /// Stops the job and waits for the worker.
    ~ForensicPage();
    ForensicPage(const ForensicPage&) = delete;
    ForensicPage& operator=(const ForensicPage&) = delete;

    /// Sets the source: a disc image for E01 and Ex01, or a folder or a file for L01. A folder selects L01; a disc
    /// image selects E01 when L01 was selected. The output gets the name of the source, next to it.
    void set_source(const std::filesystem::path& source);
    /// Selects the format of the new image. The extension of the output follows it.
    void set_format(ForensicFormat format);
    /// Selects the compression of the chunks.
    void set_compression(fs::EwfCompression compression);
    /// Sets the case facts: the case number, the evidence number, the examiner, the description and the notes.
    void set_case(const fs::EwfCase& info);
    /// Sets the first segment file of the new image.
    void set_output(const std::filesystem::path& output);
    /// Writes the forensic image on the worker thread.
    void start_make();
    /// Sets the image to verify.
    void set_verify_image(const std::filesystem::path& image);
    /// Verifies the image on the worker thread.
    void start_verify();
    /// Asks the job to stop.
    void cancel();
    /// Waits until the worker thread stops. The tests use it.
    void wait_for_worker();

    /// Gives the state.
    [[nodiscard]] State state() const noexcept { return state_; }
    /// Gives the selected format.
    [[nodiscard]] ForensicFormat format() const noexcept;
    /// Gives the selected compression.
    [[nodiscard]] fs::EwfCompression compression() const noexcept;
    /// Gives the case facts of the fields.
    [[nodiscard]] fs::EwfCase case_facts() const;
    /// Gives the first segment file of the new image.
    [[nodiscard]] std::filesystem::path output() const;
    /// Tells if the page can write an image: it is idle, and it has a source and an output.
    [[nodiscard]] bool can_make() const noexcept;
    /// Tells if the page can verify an image: it is idle, and it has an image.
    [[nodiscard]] bool can_verify() const noexcept;
    /// Gives the report of the last image written, if there is one.
    [[nodiscard]] const std::optional<ForensicMakeReport>& last_make() const noexcept { return made_; }
    /// Gives the report of the last check, if there is one.
    [[nodiscard]] const std::optional<ForensicVerifyReport>& last_verify() const noexcept { return verified_; }
    /// Gives the model of the facts table: one row for each fact of the last result.
    [[nodiscard]] const ui::TableModel& facts_model() const noexcept { return *model_; }
    /// Gives the title and the detail of the notice on the screen, or an empty text.
    [[nodiscard]] std::string notice_text() const;

private:
    /// Makes the widgets.
    void build();
    /// Runs a job on the worker thread. The previous job must be finished.
    void run_worker(std::function<void()> job);
    /// Gives the progress function of a job, which posts the fraction to the bar and the Jobs rail.
    [[nodiscard]] std::function<void(f64)> progress_function(const std::string& job);
    /// Shows the result of a make job.
    void apply_make(Result<ForensicMakeReport> report);
    /// Shows the result of a check.
    void apply_verify(Result<ForensicVerifyReport> report);
    /// Ends a job: clears the Jobs rail and shows an error or a cancel notice. Gives true when the job failed.
    bool end_job(const Error* error, const char* failed_title, const char* cancelled_title);
    /// Puts the extension of the format on the output path.
    void update_output_extension();
    /// Fills the facts table.
    void set_facts(std::vector<std::pair<std::string, std::string>> facts);
    /// Enables the controls that fit the state.
    void set_state(State state);
    /// Shows a message above the table. An empty title hides the messages.
    void show_notice(ui::NoticeKind kind, const std::string& title, const std::string& detail);
    /// Asks for a disc image or a file with the file dialog, then sets it as the source.
    void choose_source_file();
    /// Asks for a folder with the folder dialog, then sets it as the source.
    void choose_source_folder();
    /// Asks for the first segment file of the new image with the save dialog.
    void choose_output();
    /// Asks for the image to verify with the file dialog.
    void choose_verify_image();
    /// Asks for a layout and a repaint.
    void relayout();

    ui::Root& root_;
    Shell& shell_;
    Poster post_;
    State state_{State::idle};
    std::optional<ForensicMakeReport> made_;
    std::optional<ForensicVerifyReport> verified_;
    std::shared_ptr<ui::StringTableModel> model_;

    std::thread worker_;
    std::atomic<bool> cancel_{false};

    ui::TextField* source_field_{nullptr};
    ui::Button* source_file_button_{nullptr};
    ui::Button* source_folder_button_{nullptr};
    ui::Dropdown* format_list_{nullptr};
    ui::Dropdown* compression_list_{nullptr};
    ui::TextField* case_field_{nullptr};
    ui::TextField* evidence_field_{nullptr};
    ui::TextField* examiner_field_{nullptr};
    ui::TextField* description_field_{nullptr};
    ui::TextField* notes_field_{nullptr};
    ui::TextField* output_field_{nullptr};
    ui::Button* output_button_{nullptr};
    ui::Button* make_button_{nullptr};
    ui::TextField* verify_field_{nullptr};
    ui::Button* verify_browse_button_{nullptr};
    ui::Button* verify_button_{nullptr};
    std::vector<ui::Notice*> notices_;
    ui::Table* table_{nullptr};
    ui::Button* cancel_button_{nullptr};
    ui::ProgressBar* progress_{nullptr};
    ui::Label* progress_text_{nullptr};
};

}  // namespace dc::dub::app
