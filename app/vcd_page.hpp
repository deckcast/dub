// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The Create › Video CD page (roadmap milestone 9): the editor of VideoProjectPage for a Video CD or Super Video CD
/// project (.dubvcd). A row of settings sets the format, the TV system, the album ID, the CD-i player, the video rate
/// of a Super Video CD and the folder of the files for the data track. The preview works as a Video CD player: the user
/// types the number of a button (VcdPreview). Make disc image draws the menu pages with their numbers on the UI thread,
/// then encodes the titles and the menus and writes a BIN file and a CUE sheet on the worker thread. Burn gives the CUE
/// sheet to the page Burn › Disc or floppy, and makes the image first when the project has none.

#include <deckcast/dub/vcd_author.hpp>
#include <deckcast/dub/vcd_project.hpp>

#include "video_project_page.hpp"

#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace dc::dub::app {

/// The widgets and the logic of the Create › Video CD page.
class VcdPage final : public VideoProjectPage {
public:
    /// Builds the widgets in the page of the shell with a new project. The root, the shell and the settings must
    /// live longer than the page.
    VcdPage(ui::Root& root, Shell& shell, Poster post, AppSettings& settings);
    /// Stops the job and waits for the worker.
    ~VcdPage() override;
    VcdPage(const VcdPage&) = delete;
    VcdPage& operator=(const VcdPage&) = delete;

    /// Starts a new project with a main menu. The page forgets the file of the old project.
    void new_project(const std::string& name, vcd::DiscKind kind, dvd::VideoStandard standard);
    /// Gives a copy of the project with the settings of the disc.
    [[nodiscard]] VcdProject vcd_project() const { return {project_, disc_}; }

    /// Sets the format: Video CD or Super Video CD.
    void set_kind(vcd::DiscKind kind);
    /// Sets the TV system of the titles and the menus.
    void set_standard(dvd::VideoStandard standard);
    /// Sets the album ID. Small letters become capital letters.
    void set_album(const std::string& album);
    /// Puts the CD-i player on the disc, or leaves it out.
    void set_cdi_player(bool on);
    /// Sets the video rate of a Super Video CD from a text in kbit/s. Gives false when the text is not a number.
    bool set_video_rate(const std::string& kbps);
    /// Sets the folder of the files for the data track (empty: no files).
    void set_files(const std::string& folder);

    /// Draws the menu pages, then encodes the titles and the menus and writes the BIN file and its CUE sheet on the
    /// worker thread. The image replaces an old one. Cancel stops it. The result shows as a notice.
    void make_image(const std::filesystem::path& bin);
    /// Gives the CUE sheet of the last image to the Burn page. Without an image of the project as it is now, it asks
    /// for the file and makes the image first.
    void burn();
    /// Sets the function that opens the Burn page with a CUE sheet.
    void set_burn_action(std::function<void(const std::filesystem::path&)> fn) { burn_action_ = std::move(fn); }
    /// Gives the report of the last image of the project as it is now, or nothing.
    [[nodiscard]] const std::optional<VcdImageReport>& imaged() const noexcept { return imaged_; }

private:
    /// Adds Make disc image and Burn.
    void build_actions(ui::Stack& header) override;
    /// Adds the row of the disc settings.
    void build_settings(ui::Stack& page) override;
    /// Starts a project with the format and the TV system of the old project.
    void start_new() override;
    /// Reads a .dubvcd or a .dubdvd file.
    [[nodiscard]] Result<void> read_file(const std::filesystem::path& file) override;
    /// Writes a .dubvcd file.
    [[nodiscard]] Result<void> write_file(const std::filesystem::path& file) const override;
    /// Runs the rules check of the project and the disc.
    [[nodiscard]] std::vector<dvd::Issue> check() const override;
    /// Makes a Video CD player.
    [[nodiscard]] std::unique_ptr<MenuPreview> make_preview() override;
    /// Forgets the image, because it is not the image of the changed project.
    void parts_changed() override;
    /// Shows the settings of the disc.
    void controls_changed() override;

    /// Sets one setting of the disc, unless the preview or a job runs, and checks the project after a change.
    template <typename T>
    void set(T& setting, T value);
    /// Asks for the BIN file, then makes the image.
    void choose_image();
    /// Shows the result of an image on the UI thread, and goes to the Burn page when the user asked for it.
    void finish_image(Result<VcdImageReport> result);

    VcdSettings disc_;
    std::optional<VcdImageReport> imaged_;
    bool burn_after_{false};  ///< Go to the Burn page after the image.
    std::function<void(const std::filesystem::path&)> burn_action_;
    ui::Dropdown* kind_{nullptr};
    ui::Dropdown* standard_{nullptr};
    ui::TextField* album_{nullptr};
    ui::CheckBox* cdi_player_{nullptr};
    ui::TextField* rate_{nullptr};
    ui::Label* files_{nullptr};
};

}  // namespace dc::dub::app
