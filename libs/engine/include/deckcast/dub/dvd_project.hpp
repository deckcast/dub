// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The DVD projects of Dub (roadmap milestone 7, step 2). The project model, its rules check and its file are in
/// core (deckcast/dvd). This part adds what the editor and the command line do to a project: it puts buttons on a
/// menu in the layout of the default theme (more pages when a page is full), makes scene selection menus with 6
/// picture buttons on each page, and reads and writes times. The layout follows the mechanics sheet of the
/// dub-re-dvda reference design: the title box is 0.10, 0.17 to 0.90, 0.30 of the frame, and text is in the title
/// safe area. Step 8 adds the scripts: the names of links and commands for the editor, and scripts from their text.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/dvd/project.hpp>

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace dc::dub {

/// The extension of a Dub DVD project file.
inline constexpr std::string_view kDvdProjectExtension = ".dubdvd";

/// The title box of the default theme: 0.10, 0.17 to 0.90, 0.30 of the frame.
inline constexpr dvd::Rect kThemeTitleBox{0.10, 0.17, 0.90, 0.30};

/// The text buttons on one page of a menu (two columns of four). Page buttons and Back are not counted.
inline constexpr usize kMenuButtonsPerPage = 8;

/// The picture buttons on one page of a scene selection menu (the default theme puts 6 on a page).
inline constexpr usize kScenesPerPage = 6;

/// Gives the text style of the buttons of the default theme: Arial, bold, light grey with a shadow.
[[nodiscard]] dvd::TextStyle theme_button_style();

/// Adds a text button with a link to a menu. The button goes into the next free place of the last page (two
/// columns of four under the title box). When the last page is full, a new page is added with the title text of
/// the first page, a Previous button, and a Next button on the page before. Gives the id of the button, or 0 when
/// the menu is not in the project.
u64 add_menu_button(dvd::Project& project, u64 menu, std::string label, dvd::Link link);

/// Makes a scene selection menu for a title: a picture button for each chapter (6 on a page, in 3 columns of 2),
/// Previous and Next buttons between the pages and a Back button (parent menu) on each page. The menu gets the
/// background and the music of the first menu. Gives the id of the menu, or 0 when the title is not in the project.
u64 add_scene_menu(dvd::Project& project, u64 title);

/// Reads a time: "SS", "SS.mmm", "MM:SS", "HH:MM:SS" or "HH:MM:SS.mmm" (the seconds can have a fraction). Gives the
/// time in 90 kHz ticks, or nothing for a time that is not valid.
[[nodiscard]] std::optional<s64> parse_dvd_time(std::string_view text);

/// Writes a time in ticks as "H:MM:SS.mmm", for example "0:01:05.500".
[[nodiscard]] std::string format_dvd_time(s64 ticks);

/// A link that the editor offers, with its name.
struct DvdLinkChoice {
    std::string name;  ///< The name, for example "Menu: Main Menu" or "Parent menu".
    dvd::Link link;    ///< The link.
};

/// Gives the links that a button, an end action or a script can choose: None, each menu (first page), each title,
/// each playlist, each script, then parent menu, previous page, next page, calling menu and stop. For a script
/// (in_script), previous page and next page are left out, because a script has no page.
[[nodiscard]] std::vector<DvdLinkChoice> dvd_link_choices(const dvd::Project& project, bool in_script = false);

/// Gives the name of a link with the names of its parts, for example "Menu: Scenes, page 2" or "Chapter 3 of Film".
[[nodiscard]] std::string dvd_link_name(const dvd::Project& project, const dvd::Link& link);

/// Gives a sentence for a script command with the names of the parts, for example "Set r0 to 3" or
/// "If r0 == 2, go to Title: Film".
[[nodiscard]] std::string describe_dvd_command(const dvd::Project& project, const dvd::ScriptCommand& command);

/// Finds a script by its id or its name. Gives 0 when no script has it.
[[nodiscard]] u64 find_dvd_script(const dvd::Project& project, std::string_view key);

/// Sets the length of a menu from a text: "auto" (or empty) for the longer of the background video and the music,
/// else a time in the forms of parse_dvd_time(). Fails when the text is not valid or the time is 0, and the menu does
/// not change.
[[nodiscard]] Result<void> set_dvd_menu_length(dvd::Menu& menu, std::string_view text);

/// Gives the length text of a menu: "auto" or the time (format_dvd_time()).
[[nodiscard]] std::string dvd_menu_length_text(const dvd::Menu& menu);

/// Sets the commands of the script with a name from the text view, and adds the script when it is not there. Fails
/// with the line of the error when the text is not valid, and the project does not change. Gives the id.
[[nodiscard]] Result<u64> set_dvd_script(dvd::Project& project, const std::string& name, std::string_view text);

}  // namespace dc::dub
