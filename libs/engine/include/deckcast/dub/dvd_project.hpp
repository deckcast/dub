// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The DVD projects of Dub (roadmap milestone 7, step 2). The project model, its rules check and its file are in
/// core (deckcast/dvd). This part adds what the editor and the command line do to a project: it puts buttons on a
/// menu in the layout of the default theme (more pages when a page is full), makes scene selection menus with 6
/// picture buttons on each page, and reads and writes times. The layout follows the mechanics sheet of the
/// dub-re-dvda reference design: the title box is 0.10, 0.17 to 0.90, 0.30 of the frame, and text is in the title
/// safe area.

#include <deckcast/base/types.hpp>
#include <deckcast/dvd/project.hpp>

#include <optional>
#include <string>
#include <string_view>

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

}  // namespace dc::dub
