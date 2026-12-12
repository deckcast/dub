// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#pragma once

/// @file
/// The settings of the window program that stay between runs.

#include <deckcast/dub/gap_plan.hpp>

#include <filesystem>
#include <string>

namespace dc::dub::app {

/// The output formats of the format control, in its order.
enum class OutputFormat { flac, wav, mp3, opus };

/// The settings that stay between runs.
struct AppSettings {
    std::filesystem::path output_dir;               ///< The output folder.
    OutputFormat format{OutputFormat::flac};        ///< The output format.
    GapMode gap_mode{GapMode::append_to_previous};  ///< The gap mode.
    int read_offset{0};                             ///< The read offset correction of the drive, in samples.
    bool online{true};                              ///< Ask MusicBrainz and AccurateRip.
    bool add_to_library{true};                      ///< Add the files of a rip to the shared library.
    bool disc_image{false};                         ///< Rip a disc image (BIN, CUE and SUB) and no track files.
    bool hdcd_decode{false};                        ///< Also write a decoded 24-bit file of each HDCD track.
    bool show_start_page{true};                     ///< Show the start page when Dub starts.
    std::string last_page{
        "copy-disc"};  ///< The key of the last page (see shell.hpp), for a start without the start page.
};

/// Gives the settings file: "settings.json" in the folder of the program settings of the user
/// (%APPDATA%\DeckCast Dub, ~/Library/Application Support/DeckCast Dub, or
/// $XDG_CONFIG_HOME/deckcast-dub).
[[nodiscard]] std::filesystem::path settings_file();

/// Gives the default output folder: the Music folder of the user.
[[nodiscard]] std::filesystem::path default_music_dir();

/// Reads the settings file. A missing or bad file gives the defaults.
[[nodiscard]] AppSettings load_settings(const std::filesystem::path& file);

/// Writes the settings file. A failure is ignored: the settings are not important enough to stop the program.
void save_settings(const AppSettings& settings, const std::filesystem::path& file);

}  // namespace dc::dub::app
