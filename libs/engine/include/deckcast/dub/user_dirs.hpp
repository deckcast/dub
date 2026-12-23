// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#pragma once

/// @file
/// The folders of the user for Dub files: the settings folder, and the files in it that the
/// window program and the command-line program share (the drive offset list and the CTDB identifier).

#include <filesystem>
#include <string>
#include <string_view>

namespace dc::dub {

/// Gives the settings folder of a program, without a check that it is there: %APPDATA%\<title_name> on
/// Windows, ~/Library/Application Support/<title_name> on macOS, and $XDG_CONFIG_HOME/<lower_name>
/// (or ~/.config/<lower_name>) on other systems.
[[nodiscard]] std::filesystem::path settings_dir(std::string_view title_name, std::string_view lower_name);

/// Gives the settings folder of Dub: %APPDATA%\DeckCast Dub on Windows,
/// ~/Library/Application Support/DeckCast Dub on macOS, and $XDG_CONFIG_HOME/deckcast-dub
/// (or ~/.config/deckcast-dub) on other systems. When that folder is not there and the folder of
/// Ripper (the earlier name of Dub) is there, it moves the Ripper folder to the Dub name first.
[[nodiscard]] std::filesystem::path config_dir();

/// Gives the cache file of the AccurateRip drive offset list in the settings folder.
[[nodiscard]] std::filesystem::path drive_offsets_file();

/// Gives the file of the key disc votes in the settings folder (see add_key_disc()).
[[nodiscard]] std::filesystem::path offset_votes_file();

/// Gives the file of the CTDB identifier in the settings folder (see ctdb_user_id()).
[[nodiscard]] std::filesystem::path ctdb_user_id_file();

/// Gives the CTDB identifier of this installation from a file. When the file is not there, it
/// makes a random identifier of 32 hexadecimal digits and writes it. The identifier has no personal
/// data. When the file cannot be written, the identifier is used for this run only.
[[nodiscard]] std::string ctdb_user_id(const std::filesystem::path& file);

}  // namespace dc::dub
