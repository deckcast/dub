// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#pragma once

/// @file
/// The Convert › Disc image page: open a disc image, see its sessions and tracks, select an output container and
/// checksum files, see what the output cannot keep, and convert with dc::dub::convert_image(). "Check tracks" gives
/// the CRC-32 and the SHA-1 of each track and checks the tracks against DAT files of Redump, TOSEC or No-Intro with
/// dc::dub::check_disc_image(). The read, the check and the conversion run on a worker thread; their results come
/// back to the UI thread through the post function.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/dub/dat_verify.hpp>
#include <deckcast/dub/image_convert.hpp>
#include <deckcast/dub/sector_map.hpp>
#include <deckcast/ui/ui.hpp>

#include "app_settings.hpp"
#include "page.hpp"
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

class SectorMapPanel;

/// Gives a count of sectors as "mm:ss:ff" (75 frames in a second).
[[nodiscard]] std::string format_msf(s32 sectors);

/// Gives the facts of an image in one line, for example "Nero · 2 sessions · 3 tracks · 12:04:30 · sub-channel".
[[nodiscard]] std::string describe_image(const ImageConvertPlan& plan);

/// Tells if the output is a DMG file, which can be encrypted.
[[nodiscard]] bool is_dmg_output(ImageOutput output) noexcept;

/// Tells if the output container keeps only the user data of the first data track (ISO, Toast, CDR and DMG).
[[nodiscard]] bool needs_data_track(ImageOutput output) noexcept;

/// The widgets and the logic of the Convert › Disc image page.
class ConvertImagePage : public PageBase, public BackgroundWorker {
public:
    /// What the page does now.
    enum class State {
        empty,       ///< No image is open.
        reading,     ///< The worker reads the image.
        ready,       ///< An image is open.
        converting,  ///< The worker converts the image.
        checking,    ///< The worker calculates the checksums of the tracks and checks them against the DAT files.
        mapping,     ///< The worker reads each sector for the sector map.
    };

    /// Builds the widgets in the page of the shell. The root, the shell and the settings must live longer than the
    /// page.
    ConvertImagePage(ui::Root& root, Shell& shell, Poster post, AppSettings& settings);
    /// Stops a conversion and waits for the worker.
    ~ConvertImagePage();
    ConvertImagePage(const ConvertImagePage&) = delete;
    ConvertImagePage& operator=(const ConvertImagePage&) = delete;

    /// Reads an image on the worker thread, then shows its sessions and tracks. The password opens an encrypted DMG;
    /// without it, the page asks for the password of such an image.
    void open_image(const std::filesystem::path& image, std::string password = {});
    /// Opens the image of the image field again with the password.
    void unlock(const std::string& password);
    /// Sets the password that encrypts a DMG output. Empty: the output is not encrypted.
    void set_output_password(const std::string& password);
    /// Tells if the page asks for the password of the image.
    [[nodiscard]] bool asks_password() const noexcept { return password_row_->visible(); }
    /// Converts the open image on the worker thread.
    void start_convert();
    /// Calculates the checksums of each track on the worker thread, and checks them against the DAT files.
    void start_check();
    /// Reads each sector of the open image on the worker thread, then shows the sector map in the "Sector map"
    /// dialog. A CD image with raw sectors gets an EDC check of each data sector.
    void start_sector_map();
    /// Gives the sector map of the last run, or nullptr.
    [[nodiscard]] const std::shared_ptr<const LinearMap>& last_sector_map() const noexcept { return sector_map_; }
    /// Gives the body of the last "Sector map" dialog, or nullptr. It is not valid after the dialog closes.
    [[nodiscard]] SectorMapPanel* sector_map_panel() const noexcept { return sector_map_panel_; }
    /// Sets the DAT files and folders, separated by ";", and keeps them in the settings.
    void set_dat_paths(const std::string& paths);
    /// Asks the conversion or the check to stop.
    void cancel();

    /// Selects the output container, changes the extension of the output file and shows the losses.
    void choose_output(ImageOutput output);
    /// Sets the output file.
    void set_output_file(const std::filesystem::path& file);
    /// Selects the checksum files.
    void set_checksums(const ChecksumKinds& kinds);
    /// Sets "Replace files".
    void set_overwrite(bool overwrite);

    /// Gives the state.
    [[nodiscard]] State state() const noexcept { return state_; }
    /// Gives the facts of the open image, if one is open.
    [[nodiscard]] const std::optional<ImageConvertPlan>& plan() const noexcept { return plan_; }
    /// Gives the report of the last conversion, if there is one.
    [[nodiscard]] const std::optional<ImageConvertReport>& last_report() const noexcept { return report_; }
    /// Gives the result of the last check of the tracks, if there is one.
    [[nodiscard]] const std::optional<DiscCheck>& last_check() const noexcept { return check_; }
    /// Gives the selected output container.
    [[nodiscard]] ImageOutput output() const noexcept;
    /// Gives the output file.
    [[nodiscard]] std::filesystem::path output_file() const;
    /// Gives the checksum kinds of the boxes.
    [[nodiscard]] ChecksumKinds checksums() const noexcept;
    /// Gives the model of the track table.
    [[nodiscard]] const ui::TableModel& track_model() const noexcept { return *model_; }
    /// Gives the text of what the output cannot keep, or an empty text.
    [[nodiscard]] const std::string& losses_text() const noexcept { return losses_->text(); }
    /// Tells if the Convert button is enabled.
    [[nodiscard]] bool can_convert() const noexcept;

private:
    /// Makes the widgets.
    void build();
    /// Shows the image that the worker read, or the error.
    void apply_plan(std::filesystem::path image, Result<ImageConvertPlan> plan);
    /// Closes the image, shows the password row and tells if the given password was wrong.
    void ask_password(const std::filesystem::path& image, bool wrong);
    /// Shows the checksums of the tracks and the result of the check, or the error.
    void apply_check(Result<DiscCheck> check);
    /// Asks for a DAT file with the file dialog, and adds it to the DAT files.
    void choose_dat();
    /// Shows the sector map that the worker made in the dialog, or the error.
    void apply_sector_map(Result<LinearMap> map);
    /// Shows the result of a conversion.
    void apply_report(Result<ImageConvertReport> report);
    /// Shows what the selected output cannot keep.
    void update_losses();
    /// Makes the rows of the track table again.
    void update_rows();
    /// Enables the controls that fit the state.
    void set_state(State state);
    /// Asks for an image with the file dialog, then opens it.
    void choose_image();
    /// Asks for the output file with the save dialog.
    void choose_output_file();

    AppSettings& settings_;
    State state_{State::empty};
    std::filesystem::path image_;
    std::string password_;  ///< The password of the open image, or empty.
    std::optional<ImageConvertPlan> plan_;
    std::optional<ImageConvertReport> report_;
    std::optional<DiscCheck> check_;
    std::shared_ptr<const LinearMap> sector_map_;
    SectorMapPanel* sector_map_panel_{nullptr};
    std::shared_ptr<ui::StringTableModel> model_;

    ui::TextField* image_field_{nullptr};
    ui::Stack* password_row_{nullptr};
    ui::TextField* password_field_{nullptr};
    ui::Button* unlock_button_{nullptr};
    ui::Stack* encrypt_row_{nullptr};
    ui::TextField* encrypt_field_{nullptr};
    ui::Button* browse_button_{nullptr};
    ui::Button* read_button_{nullptr};
    ui::TextField* dat_field_{nullptr};
    ui::Button* dat_button_{nullptr};
    ui::Button* check_button_{nullptr};
    ui::Button* map_button_{nullptr};
    ui::Label* facts_{nullptr};
    ui::Table* table_{nullptr};
    ui::Dropdown* format_{nullptr};
    std::array<ui::CheckBox*, kChecksumKinds.size()> checksum_boxes_{};  ///< One box for each kind of checksum.
    ui::CheckBox* overwrite_box_{nullptr};
    ui::Label* losses_{nullptr};
    ui::TextField* output_field_{nullptr};
    ui::Button* output_button_{nullptr};
    ui::Button* cancel_button_{nullptr};
    ui::Button* convert_button_{nullptr};
    ui::ProgressBar* progress_{nullptr};
    ui::Label* progress_text_{nullptr};
};

}  // namespace dc::dub::app
