// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#pragma once

/// @file
/// The disc image files that Dub opens in Explore, Convert and Burn: one list of extensions for the file dialogs,
/// the drop targets and the command line. dc::fs::open_disc_image() reads each of them. Explore also opens archives
/// (dc::fs::open_archive()).

#include <deckcast/fs/console_disc.hpp>
#include <deckcast/fs/disc_image.hpp>

#include <filesystem>
#include <span>
#include <string>
#include <vector>

namespace dc::dub {

/// Gives the extensions of the disc images that Dub opens, in lower case with the dot (".cue", ".gdi", ...).
[[nodiscard]] std::span<const char* const> disc_image_extensions() noexcept;

/// Tells if a file has the extension of a disc image that Dub opens. Case is ignored.
[[nodiscard]] bool is_disc_image_file(const std::filesystem::path& file);

/// Gives the glob patterns of the disc images for a file dialog ("*.cue", "*.gdi", ...).
[[nodiscard]] std::vector<std::string> disc_image_patterns();

/// Tells if a file has the extension of an archive that Explore opens (fs::archive_extensions(), for example ".7z"
/// or ".tar.gz"). Case is ignored.
[[nodiscard]] bool is_archive_file(const std::filesystem::path& file);

/// Gives the glob patterns of the archives for a file dialog ("*.zip", "*.7z", ...).
[[nodiscard]] std::vector<std::string> archive_patterns();

/// Gives a note for a layout that dc_fs made from the sectors of a container, because it does not read the
/// descriptor of that container: "track layout estimated from the sectors". Other layouts give an empty text.
[[nodiscard]] std::string layout_note(const fs::DiscLayout& layout);

/// Gives the facts of a game disc in one line: the console, the title, the product number and the region, for example
/// "PlayStation · SLUS-00594 · USA". A disc that is not for a known console gives an empty text.
/// @param console  The facts from the header of the disc.
[[nodiscard]] std::string describe_console(const fs::ConsoleDiscInfo& console);

/// Tells the user which key an encrypted game disc needs. Dub has no keys.
/// @param system  The console of the disc.
[[nodiscard]] std::string missing_keys_text(fs::ConsoleSystem system);

}  // namespace dc::dub
