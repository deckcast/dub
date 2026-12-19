// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#pragma once

/// @file
/// Changes the files of a FAT, exFAT or NTFS volume on a USB drive, a memory card or a disk image file (Explore ›
/// Files and "dub volume"). apply_volume_change() opens the volume writer of dc_fs (deckcast/fs/volume_writer.hpp),
/// does one change (add files and folders of the computer, make folders, rename, delete) and flushes the drive. The
/// browser of the volume must be closed (or opened again after), because the drive changes under it.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/fs/removable_drive.hpp>
#include <deckcast/fs/volume_writer.hpp>

#include <atomic>
#include <filesystem>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace dc::dub {

/// The kinds of change of apply_volume_change().
enum class VolumeChangeKind {
    add,          ///< Copy files and folders of the computer (sources) into the folder (paths[0]).
    make_folder,  ///< Make each folder of paths, with the missing folders of its path.
    rename,       ///< Give the new name (new_name) to the file or the folder (paths[0]) in its folder.
    remove,       ///< Delete each file of paths, and each folder with all of its files and folders.
};

/// One change of a volume.
struct VolumeChange {
    VolumeChangeKind kind{VolumeChangeKind::add};  ///< The kind of change.
    std::vector<std::filesystem::path> sources;    ///< add: the files and folders of the computer.
    std::vector<std::string> paths;                ///< The paths in the volume ('/' between the names).
    std::string new_name;                          ///< rename: the new name.
    bool replace{false};                           ///< add: replace files with the same name (never a folder).
    std::function<void(f64)> progress;             ///< add: gets 0 to 1 while the data is written.
    const std::atomic<bool>* cancel{nullptr};      ///< add: stops the copy (the current file is not added).
};

/// The result of apply_volume_change().
struct VolumeChangeReport {
    std::string file_system;  ///< "FAT12", "FAT16", "FAT32", "exFAT" or "NTFS".
    u64 files{0};             ///< add: the files added. remove: the paths deleted.
    u64 folders{0};           ///< add and make_folder: the folders made.
    u64 bytes{0};             ///< add: the bytes of the files added.
    u64 free_bytes{0};        ///< The free bytes of the volume after the change.
};

/// Makes a change for the folder and the sources, with no progress and no cancel.
[[nodiscard]] VolumeChange volume_add(std::vector<std::filesystem::path> sources, std::string folder,
                                      bool replace = false);

/// Copies files and folders of the computer into a folder of an open volume writer, in name order. A folder gets all
/// of its files and folders. The file dates come with the files. It stops at the first error; the files that were
/// copied before stay. It fails with not_found for a source that is not a file or a folder, with io when a file
/// cannot be read, with conflict on a cancel and with the errors of VolumeWriter::add_file().
[[nodiscard]] Result<VolumeChangeReport> copy_into_volume(fs::VolumeWriter& writer, const VolumeChange& change);

/// Opens the volume of bytes at a byte offset of the drive, does the change and flushes the drive. It fails with
/// invalid_argument for a change without the paths that it needs, with unsupported for a file system that Dub cannot
/// write (or a volume that is not clean), and with the errors of the writer.
[[nodiscard]] Result<VolumeChangeReport> apply_volume_change(fs::RawDrive& drive, u64 offset, u64 bytes,
                                                             const VolumeChange& change);

}  // namespace dc::dub
