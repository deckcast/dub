// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/dub/drive_image.hpp>

#include <mutex>
#include <utility>

namespace dc::dub {

namespace {

/// Guards the opener of the device jobs.
std::mutex g_opener_mutex;
/// The opener of the device jobs, or empty for dc::fs::open_removable_drive().
RawDriveOpener g_opener;

/// Gives the opener that is set, or dc::fs::open_removable_drive().
RawDriveOpener current_opener() {
    std::lock_guard lock(g_opener_mutex);
    if (g_opener) {
        return g_opener;
    }
    return  /// Opens a removable drive of the system.
        [](const std::string& device) { return fs::open_removable_drive(device); };
}

}  // namespace

/// Keeps the opener under the mutex.
void set_raw_drive_opener(RawDriveOpener opener) {
    std::lock_guard lock(g_opener_mutex);
    g_opener = std::move(opener);
}

/// Opens the drive with the opener that is set.
Result<std::unique_ptr<fs::RawDrive>> open_raw_drive(const std::string& device) {
    return current_opener()(device);
}

/// Opens the device, then reads it.
Result<DriveImageResult> read_drive_device(const std::string& device, DriveReadSettings settings,
                                           const JobControl& control) {
    auto drive = open_raw_drive(device);
    if (!drive.ok()) {
        return drive.error();
    }
    return DriveReadJob(*drive.value(), std::move(settings)).run(control);
}

}  // namespace dc::dub
