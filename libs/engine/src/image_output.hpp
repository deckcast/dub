// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Helpers for the makers of a BIN/CUE disc image: the name of the CUE sheet and the temporary work folder.

#include <deckcast/base/result.hpp>

#include <cctype>
#include <filesystem>
#include <initializer_list>
#include <string>
#include <system_error>

namespace dc::dub {

/// Removes a folder and its files when it goes out of scope, unless keep is true.
struct WorkFolder {
    std::filesystem::path folder;  ///< The folder.
    bool keep{false};              ///< Leave the folder on the disk.

    /// Keeps the path of the folder.
    explicit WorkFolder(std::filesystem::path path, bool keep_it = false) : folder(std::move(path)), keep(keep_it) {}
    WorkFolder(const WorkFolder&) = delete;
    WorkFolder& operator=(const WorkFolder&) = delete;
    /// Removes the folder. An error is ignored.
    ~WorkFolder() {
        if (!keep) {
            std::error_code ec;
            std::filesystem::remove_all(folder, ec);
        }
    }
    /// Makes the folder again without the files of an earlier run.
    [[nodiscard]] Result<void> make() const {
        std::error_code ec;
        std::filesystem::remove_all(folder, ec);
        std::filesystem::create_directories(folder, ec);
        if (ec) {
            return fail(ErrorCode::io, "Cannot make the folder " + folder.string());
        }
        return {};
    }
};

/// Gives the CUE sheet of a BIN file. It takes the letter case of the BIN extension: DISC.BIN and DISC.CUE, disc.bin
/// and disc.cue.
[[nodiscard]] inline std::filesystem::path cue_file_of(const std::filesystem::path& bin) {
    const std::string ext = bin.extension().string();
    const bool upper = ext.size() > 1 && std::isupper(static_cast<unsigned char>(ext[1])) != 0;
    return std::filesystem::path(bin).replace_extension(upper ? ".CUE" : ".cue");
}

/// Fails with conflict when one of the files exists.
[[nodiscard]] inline Result<void> need_new_files(std::initializer_list<std::filesystem::path> files) {
    std::error_code ec;
    for (const auto& file : files) {
        if (std::filesystem::exists(file, ec)) {
            return fail(ErrorCode::conflict, "The file exists: " + file.string());
        }
    }
    return {};
}

}  // namespace dc::dub
