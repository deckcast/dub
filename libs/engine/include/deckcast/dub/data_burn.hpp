// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#pragma once

/// @file
/// Burn a data image (an ISO file of 2048-byte sectors) to a CD, DVD or BD, once or more. Core
/// (dc::cd::write_data_disc) picks the write steps from the media in the drive. Run it on a worker
/// thread.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/cd/data_burn.hpp>
#include <deckcast/cd/drive.hpp>

#include "deckcast/dub/cue_burn.hpp"

#include <atomic>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace dc::dub {

/// A data image file to burn.
struct DataImage {
    std::filesystem::path file;  ///< The image file.
    s64 sectors{0};              ///< The sectors of 2048 bytes in the file.
    bool iso9660{false};         ///< The file has an ISO 9660 volume.
    std::string label;           ///< The volume label of the ISO 9660 volume, or empty.
};

/// Opens a data image: the size must be a whole number of 2048-byte sectors. The ISO 9660 volume
/// label is read when the file has one; a file without it is burned as it is. It fails with
/// not_found for a file that is not there, and with invalid_argument for an empty file or a size that
/// is not a whole number of sectors.
[[nodiscard]] Result<DataImage> read_data_image(const std::filesystem::path& file);

/// Tells if a file name has an extension of a data image (.iso or .udf, in any case).
[[nodiscard]] bool is_data_image_name(const std::filesystem::path& file);

/// The settings of a data burn.
struct DataBurnSettings {
    u16 write_kbps{0xFFFF};                                ///< The write speed in kB/s. 0xFFFF is the maximum.
    bool test_write{false};                                ///< Simulate the write (CD and DVD-R only).
    cd::DataWriteMode mode{cd::DataWriteMode::automatic};  ///< The write type.
    bool keep_appendable{false};                           ///< Close the session but not the disc.
    int copies{1};                                         ///< The number of discs to write, 1 to 99.
    bool eject_when_done{false};                           ///< Open the tray after the last disc.
};

/// The result of a data burn.
struct DataBurnResult {
    DataImage image;                        ///< The image.
    int copies{0};                          ///< The discs that were written (or simulated).
    bool stopped{false};                    ///< True when next_disc() stopped the copies before the last one.
    std::vector<cd::DataBurnReport> discs;  ///< The result of each disc, in order.
};

/// Writes the image once for each copy. Before each copy after the first, it opens the tray and asks
/// next_disc(). The progress gives 0 to 1. It fails like dc::cd::write_data_disc(), with the errors of
/// read_data_image(), with io for a read error of the file, and with conflict when cancel becomes true.
[[nodiscard]] Result<DataBurnResult> burn_data_image(cd::Drive& drive, const std::filesystem::path& file,
                                                     const DataBurnSettings& settings,
                                                     const std::function<void(f64)>& progress = {},
                                                     const NextDisc& next_disc = {},
                                                     const std::atomic<bool>* cancel = nullptr);

/// Gives one line for a written disc, for example "DVD+R: 1.2 GB at LBA 0, finalized".
[[nodiscard]] std::string describe_data_disc(const cd::DataBurnReport& disc, bool test_write);

}  // namespace dc::dub
