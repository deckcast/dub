// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Batch reads of floppy disks (roadmap milestone 5, step 6): read many disks, one after the other, into image files
/// with names from a pattern. Before each disk, Dub asks the user to put the next disk in the drive. The drive is a
/// Greaseweazle adapter or a floppy drive of the system (see floppy_drive.hpp).

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/dub/floppy_drive.hpp>

#include <atomic>
#include <filesystem>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace dc::dub {

/// The settings of a batch read.
struct FloppyBatchSettings {
    FloppyDriveSettings drive;      ///< The drive, the format, the retries and stop-on-error.
    std::filesystem::path pattern;  ///< The name of the image files, with # for the digits of the number and
                                    ///< {label} for the label of the disk, for example "disks/disk###.img".
    u32 first{1};                   ///< The number of the first disk.
    u32 count{0};                   ///< The disks to read. 0: until the user stops.
    bool overwrite{false};          ///< Replace a file that is there already.
};

/// What happened to one disk of a batch.
struct FloppyBatchDisk {
    u32 number{0};               ///< The number of the disk in the pattern.
    std::filesystem::path file;  ///< The image file, or empty when the read failed.
    std::string label;           ///< The label of the FAT volume, or empty.
    usize bad_sectors{0};        ///< The sectors that stayed bad (zeros in the image).
    std::string error;           ///< Why the disk was not saved, or empty.

    /// Tells if the disk was saved with no bad sectors.
    [[nodiscard]] bool ok() const noexcept { return error.empty() && bad_sectors == 0; }
};

/// Gives the name of an image from the pattern: each run of # becomes the number with as many digits (more when the
/// number is larger), and {label} becomes the label (characters that a file name cannot have become _; an empty
/// label is "NO_NAME"). A pattern without # gets "-" and the number before its extension.
[[nodiscard]] std::filesystem::path batch_image_name(const std::filesystem::path& pattern, u32 number,
                                                     std::string_view label);

/// Asks for the disk with a number. It gives false to stop the batch.
using NextDisk = std::function<bool(u32 number)>;
/// Tells the result of one disk.
using DiskDone = std::function<void(const FloppyBatchDisk& disk)>;

/// Reads disks until count disks are saved or next gives false. For each disk it calls next, reads the disk with
/// read_floppy_drive(), and saves the image with FloppyImage (any kind of floppy_file_kind(); a disk that is not
/// FAT is saved as its sectors for a file of sectors). A disk that cannot be read or saved is told to done with its
/// error, and the same number is asked again. A cancel stops the batch with conflict. It gives the disks that were
/// told to done, in order.
[[nodiscard]] Result<std::vector<FloppyBatchDisk>> run_floppy_batch(const FloppyBatchSettings& settings,
                                                                    const NextDisk& next, const DiskDone& done = {},
                                                                    const fs::FloppyProgress& progress = {},
                                                                    const std::atomic<bool>* cancel = nullptr);

/// Gives one line for a disk of a batch, for example "disk003.img: saved, 2 bad sectors".
[[nodiscard]] std::string describe_batch_disk(const FloppyBatchDisk& disk);

}  // namespace dc::dub
