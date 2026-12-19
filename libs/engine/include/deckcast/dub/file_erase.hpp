// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#pragma once

/// @file
/// The secure erase of files (Explore › Files and "dub explore erase"): ImageBrowser::plan_erase(),
/// plan_recovered_erase() and plan_free_space_erase() give what to write, at byte offsets of the whole disk
/// (dc::fs::ErasePlan). write_erase_plan() writes it to the drive: each data range with an EraseMode, then the patches
/// that delete the entries and free their clusters. The browser must be closed (or opened again after) because the
/// drive changes under it.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/dub/partition_plan.hpp>
#include <deckcast/fs/removable_drive.hpp>
#include <deckcast/fs/volume.hpp>

#include <atomic>
#include <functional>
#include <string>
#include <vector>

namespace dc::dub {

/// The result of write_erase_plan().
struct FileEraseReport {
    u64 files{0};                   ///< The files in the plan.
    u64 folders{0};                 ///< The folders in the plan.
    u64 bytes{0};                   ///< The bytes of the files (their sizes).
    u64 overwritten{0};             ///< The bytes written over in each pass: whole sectors, with the slack.
    bool removed{false};            ///< The entries were deleted (FAT and exFAT); false when they stay (NTFS).
    std::vector<std::string> kept;  ///< The paths whose data the plan does not reach, with the reason.
};

/// Gives the whole sectors that hold byte ranges, joined where they touch. A range past the end of a drive of
/// drive_sectors sectors is cut at the end.
[[nodiscard]] std::vector<SectorRange> sectors_of(const std::vector<fs::Extent>& ranges, u32 sector_bytes,
                                                  u64 drive_sectors);

/// Writes a plan to a drive: the data ranges (as whole sectors) with the mode (see erase_sector_ranges()), then the
/// patches, each sector read once, changed and written. The progress gives 0 to 1. It fails with invalid_argument for
/// a patch past the end of the drive, with the errors of the drive, and with conflict when cancel becomes true (then
/// the patches are not written, so the files stay with the part of their data that was not written over).
[[nodiscard]] Result<FileEraseReport> write_erase_plan(fs::RawDrive& drive, const fs::ErasePlan& plan, EraseMode mode,
                                                       const std::function<void(f64)>& progress = {},
                                                       const std::atomic<bool>* cancel = nullptr);

}  // namespace dc::dub
