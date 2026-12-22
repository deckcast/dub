// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The import of an existing VIDEO_TS folder as a Dub DVD-Video project (roadmap milestone 7, step 10). Core
/// dvd::import_video_ts() reads the IFO files and the menu highlights and gives the project. import_dvd_folder()
/// then copies the video of each title and each menu out of the VOB files into one MPEG-2 program stream next to the
/// project file, makes a picture of the first frame of each still menu, uses the sound of a menu as its music, and
/// saves the project. The project then opens, plays in the preview and authors as any other project.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>

#include <atomic>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace dc::dub {

/// The result of an import.
struct DvdImportReport {
    usize titles{0};                           ///< The titles.
    usize menus{0};                            ///< The menus.
    u64 bytes{0};                              ///< The bytes copied out of the VOB files.
    std::vector<std::filesystem::path> files;  ///< The stream and picture files written, in order.
    std::vector<std::string> notes;            ///< What the import could not keep, one line each.
};

/// Gets the progress of an import: the sectors copied and all sectors to copy.
using DvdImportProgressFn = std::function<void(u64 done, u64 total)>;

/// Imports a VIDEO_TS folder (or the folder that holds it) into a new project file. The streams and pictures go into
/// the folder of the project file, which is made when it is not there. It fails when the project file exists, when
/// the folder cannot be read, or when a copy or a write fails. cancel stops it with ErrorCode::conflict.
[[nodiscard]] Result<DvdImportReport> import_dvd_folder(const std::filesystem::path& folder,
                                                        const std::filesystem::path& project_file,
                                                        const DvdImportProgressFn& progress = {},
                                                        const std::atomic<bool>* cancel = nullptr);

}  // namespace dc::dub
