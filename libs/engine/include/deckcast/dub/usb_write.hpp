// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Burn › USB drive: writes an image file to one or more removable drives as it is, from the first sector,
/// and verifies each drive. The drives come from dc::fs::list_removable_drives(); the system drive is never
/// one of them. The program asks the user before it calls write_usb_image().

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/fs/removable_drive.hpp>

#include <atomic>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace dc::dub {

/// The settings of a write to USB drives.
struct UsbWriteSettings {
    bool verify{true};  ///< Read each drive again after the write and compare it with the image.
};

/// One drive to write: its device name (for the result) and the open drive.
struct UsbTarget {
    std::string device;            ///< The device name, for example "/dev/sdb".
    fs::RawDrive* drive{nullptr};  ///< The open drive. It must live longer than the write.
};

/// The result of one drive.
struct UsbDriveResult {
    std::string device;        ///< The device name.
    u64 written{0};            ///< The bytes written, with the zeros to the end of the last sector.
    bool verified{false};      ///< The verification ran to the end.
    std::string drive_md5;     ///< The MD5 of the first image bytes of the drive, after the verification.
    s64 first_difference{-1};  ///< The byte offset of the first byte that differs from the image, or -1.
    std::string error;         ///< Why the write or the verification of this drive stopped. Empty when it worked.

    /// Tells if the drive was written, and verified with no difference when a verification ran.
    [[nodiscard]] bool ok() const noexcept { return error.empty() && first_difference < 0; }
};

/// The result of a write to USB drives.
struct UsbWriteResult {
    std::filesystem::path image;         ///< The image file.
    u64 image_bytes{0};                  ///< The size of the image.
    std::string image_md5;               ///< The MD5 of the image.
    std::vector<UsbDriveResult> drives;  ///< The result of each drive, in the order of the targets.

    /// Tells if each drive is good.
    [[nodiscard]] bool ok() const noexcept;
};

/// Writes the image to each drive from byte 0, in parts of 4 MiB: each part goes to each drive in turn, so
/// the image is read one time. The last part gets zeros to a whole sector. A drive that fails is noted in its
/// result and the others continue. Then each drive writes its cache, and with verify, each drive is read again
/// and compared with the image (MD5 and the first difference). The progress gives 0 to 1. It fails with
/// invalid_argument for no targets, an empty image or an image larger than a drive, with not_found and io
/// for the image file, and with conflict when cancel becomes true.
[[nodiscard]] Result<UsbWriteResult> write_usb_image(const std::filesystem::path& image,
                                                     const std::vector<UsbTarget>& targets,
                                                     const UsbWriteSettings& settings = {},
                                                     const std::function<void(f64)>& progress = {},
                                                     const std::atomic<bool>* cancel = nullptr);

/// Opens each device with dc::fs::open_removable_drive() and writes the image with write_usb_image(). It fails
/// with the error of the first device that does not open.
[[nodiscard]] Result<UsbWriteResult> write_usb_devices(const std::filesystem::path& image,
                                                       const std::vector<std::string>& devices,
                                                       const UsbWriteSettings& settings = {},
                                                       const std::function<void(f64)>& progress = {},
                                                       const std::atomic<bool>* cancel = nullptr);

/// Gives one line for a removable drive, for example "/dev/sdb: SanDisk Ultra, USB, 32.0 GB (mounted at /media/x)".
[[nodiscard]] std::string describe_removable_drive(const fs::RemovableDrive& drive);

/// Gives one line for the result of one drive, for example "/dev/sdb: written and verified, MD5 ...".
[[nodiscard]] std::string describe_usb_drive(const UsbDriveResult& drive, bool verify);

}  // namespace dc::dub
