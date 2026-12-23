// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The Video CD and Super Video CD projects of Dub (roadmap milestone 9). A project has the menus, the titles and the
/// playlists of a DVD project (dvd::Project), so that the menu editor, the menu drawing and the title encode are the
/// same for all discs. VcdSettings adds what only a Video CD has. plan_vcd_disc() changes the project into the model of
/// the disc (vcd::Disc): each title is a track, each chapter is an entry, each menu page is a segment item, and the
/// links are playback control lists.
///
/// The viewer of a Video CD selects with the number keys, not with the arrow keys. Thus each button of a page gets a
/// number, and numbered_vcd_menus() puts the numbers into the labels. A button for the previous page, the next page or
/// the parent menu gets no number: the keys Previous, Next and Return do its work.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/dvd/check.hpp>
#include <deckcast/dvd/project.hpp>
#include <deckcast/vcd/disc.hpp>

#include <compare>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace dc::dub {

/// The extension of a Video CD project file.
inline constexpr std::string_view kVcdProjectExtension = ".dubvcd";

/// The usual video rate of a Super Video CD in kbit/s.
inline constexpr u32 kSvcdVideoKbps = 2200;

/// The settings that only a Video CD or a Super Video CD has.
struct VcdSettings {
    vcd::DiscKind kind{vcd::DiscKind::video_cd};  ///< The disc format.
    std::string album;                            ///< The album ID: at most 16 characters A-Z, 0-9 and _.
    bool cdi_player{true};                        ///< Put the CD-i player on the disc (Video CD only).
    u32 video_kbps{kSvcdVideoKbps};               ///< The video rate of a Super Video CD in kbit/s. The rate of a
                                                  ///< Video CD is always 1150.
    std::string files;                            ///< A folder of files for the data track, or empty.
    /// Compares all fields.
    friend bool operator==(const VcdSettings&, const VcdSettings&) = default;
};

/// A Video CD or Super Video CD project.
struct VcdProject {
    dvd::Project content;  ///< The menus, the titles and the playlists.
    VcdSettings settings;  ///< The settings of the disc.
    /// Compares all fields.
    friend bool operator==(const VcdProject&, const VcdProject&) = default;
};

/// Makes a new project with one main menu.
[[nodiscard]] VcdProject new_vcd_project(std::string name, vcd::DiscKind kind, dvd::VideoStandard standard);

/// Gives the JSON text of a project: the JSON of the DVD project with the settings in the field "vcd".
[[nodiscard]] Result<std::string> vcd_project_to_json(const VcdProject& project);

/// Reads the JSON text of a project. A DVD project has no field "vcd" and gets the default settings, so that a DVD
/// project also opens as a Video CD. It fails with parse for text that is not a project file.
[[nodiscard]] Result<VcdProject> vcd_project_from_json(std::string_view text);

/// Writes a project file. A failure does not leave a part-written file.
[[nodiscard]] Result<void> write_vcd_project(const std::filesystem::path& file, const VcdProject& project);

/// Reads a project file.
[[nodiscard]] Result<VcdProject> read_vcd_project(const std::filesystem::path& file);

/// Tells if a button gets a number: its link goes to a part of the disc, and it is not a page button.
[[nodiscard]] bool vcd_button_has_number(const dvd::ButtonItem& button) noexcept;

/// Tells if a menu page plays for a time: it has a video or music. Another page is a still.
[[nodiscard]] bool vcd_page_moves(const dvd::Menu& menu, u32 page);

/// Gives a copy of the menus with the number of each button in its label, for example "1  Film". Draw the menus of the
/// disc from this copy.
[[nodiscard]] dvd::Project numbered_vcd_menus(const dvd::Project& content);

/// One menu page of the disc.
struct VcdMenuPage {
    u64 menu{0};  ///< The id of the menu.
    u32 page{0};  ///< The page, from 0.
    /// Compares the menus, then the pages.
    friend auto operator<=>(const VcdMenuPage&, const VcdMenuPage&) = default;
};

/// The model of the disc of a project.
struct VcdDiscPlan {
    vcd::Disc disc;                  ///< The disc. The files of its tracks and segment items are empty.
    std::vector<VcdMenuPage> pages;  ///< The menu page of each segment item. Track i is title i of the project.
};

/// Makes the model of the disc. A link that a Video CD cannot do (a script) does nothing. The playback control is left
/// out when the project has no menu, no playlist, no first play, and no title that goes to another part at its end:
/// the player then plays the tracks in order.
[[nodiscard]] VcdDiscPlan plan_vcd_disc(const VcdProject& project);

/// Checks a project: the rules of the menus and the titles, then the rules of the disc. An empty list means that the
/// project has no known problem.
[[nodiscard]] std::vector<dvd::Issue> check_vcd_project(const VcdProject& project);

}  // namespace dc::dub
