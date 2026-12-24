// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Reads a USB drive or a memory card by its device name into an image file (DriveReadJob of core). The tests can
/// replace the function that opens the drive.

#include <deckcast/base/result.hpp>
#include <deckcast/dub/fs_jobs.hpp>
#include <deckcast/fs/removable_drive.hpp>

#include <functional>
#include <memory>
#include <string>

namespace dc::dub {

/// Opens a drive with the opener (dc::fs::open_removable_drive() when it is not set) and gives it to a job.
using RawDriveOpener = std::function<Result<std::unique_ptr<fs::RawDrive>>(const std::string& device)>;

/// Sets the opener of read_drive_device(), for tests. An empty opener restores
/// dc::fs::open_removable_drive().
void set_raw_drive_opener(RawDriveOpener opener);

/// Opens a removable drive by its device name with the opener that is set (see set_raw_drive_opener()).
[[nodiscard]] Result<std::unique_ptr<fs::RawDrive>> open_raw_drive(const std::string& device);

/// Opens a removable drive by its device name and reads it with DriveReadJob.
[[nodiscard]] Result<DriveImageResult> read_drive_device(const std::string& device, DriveReadSettings settings,
                                                         const JobControl& control = {});

}  // namespace dc::dub
