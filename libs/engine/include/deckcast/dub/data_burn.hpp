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
    s32 dvd_layer_break{0};      ///< The layer break of a two-layer DVD-Video image (dvd_video_layer_break()), or 0.
};

/// Opens a data image: the size must be a whole number of 2048-byte sectors. The ISO 9660 volume
/// label is read when the file has one; a file without it is burned as it is. It fails with
/// not_found for a file that is not there, and with invalid_argument for an empty file or a size that
/// is not a whole number of sectors.
[[nodiscard]] Result<DataImage> read_data_image(const std::filesystem::path& file);

/// Tells if a file name has an extension of a data image (.iso or .udf, in any case).
[[nodiscard]] bool is_data_image_name(const std::filesystem::path& file);

/// The layer break of DataBurnSettings that puts half of the data on each layer of a DVD-R DL or DVD+R DL.
inline constexpr s32 kBalancedLayerBreak = -1;

/// The settings of a data burn.
struct DataBurnSettings {
    u16 write_kbps{0xFFFF};                                ///< The write speed in kB/s. 0xFFFF is the maximum.
    bool test_write{false};                                ///< Simulate the write (CD and DVD-R only).
    cd::DataWriteMode mode{cd::DataWriteMode::automatic};  ///< The write type.
    bool keep_appendable{false};                           ///< Close the session but not the disc.
    int copies{1};                                         ///< The number of discs to write, 1 to 99.
    bool eject_when_done{false};                           ///< Open the tray after the last disc.
    bool verify{
        false};  ///< Read each disc again after the write and compare it with the image (not after a test write).
    /// DVD-R DL and DVD+R DL: the sectors on layer 0 (a multiple of 16). 0 keeps the value of the drive, and
    /// kBalancedLayerBreak puts half of the data on each layer (only when the disc takes a layer break and
    /// the data does not fit on layer 0). A DVD-Video image gets its own break on a VOBU of a title in place of
    /// the half (DataImage::dvd_layer_break).
    s32 layer_break{0};
};

/// Sets the write of a disc for MP3 players: one closed session, so that the disc is finalized. On a CD the write is
/// track at once with one Mode 1 data track; DVD media use their own type. Other settings stay the same.
void apply_mp3_disc_preset(DataBurnSettings& settings);

/// The verification of a data disc: each sector of the image read back and compared.
struct DataVerify {
    s64 sectors{0};              ///< The sectors of the image that were compared.
    std::vector<s32> different;  ///< The LBAs of the sectors that are not the same (at most 100).
    s64 different_count{0};      ///< The number of sectors that are not the same.
    s64 unreadable{0};           ///< The number of sectors that the drive could not read (also in different).
    std::string image_md5;       ///< The MD5 of the image file.
    std::string disc_md5;        ///< The MD5 of the sectors read from the disc (zeros for a sector that did not read).

    /// Tells if each sector is the same as the image.
    [[nodiscard]] bool ok() const noexcept { return different_count == 0; }
};

/// Reads sectors sectors from the LBA start of the disc in the drive and compares them with the image
/// file. A read that fails is read again one sector at a time; a sector that still fails counts as
/// unreadable. The progress gives 0 to 1. It fails with io for a read error of the file, and with
/// conflict when cancel becomes true.
[[nodiscard]] Result<DataVerify> verify_data_disc(cd::Drive& drive, const std::filesystem::path& file, s32 start,
                                                  s64 sectors, const std::function<void(f64)>& progress = {},
                                                  const std::atomic<bool>* cancel = nullptr);

/// Gives one line for a verification, for example "Verify: the disc is the same as the image".
[[nodiscard]] std::string describe_data_verify(const DataVerify& verify);

/// The result of a data burn.
struct DataBurnResult {
    DataImage image;                        ///< The image.
    int copies{0};                          ///< The discs that were written (or simulated).
    bool stopped{false};                    ///< True when next_disc() stopped the copies before the last one.
    std::vector<cd::DataBurnReport> discs;  ///< The result of each disc, in order.
    std::vector<DataVerify> verified;       ///< With DataBurnSettings::verify, the verification of each disc.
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
