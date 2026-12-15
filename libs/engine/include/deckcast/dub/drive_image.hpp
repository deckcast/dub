// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Images of whole drives (roadmap milestone 5, step 5): read a USB drive or a memory card into an image file. The
/// image is a file of sectors (IMG) or a virtual disk: VHD (fixed or dynamic), VHDX, VMDK, VDI or QCOW2. To restore
/// an image, write it to the drive with dc::dub::write_usb_image(), which also writes virtual disks (and differencing
/// disks with their parents). The drives come from dc::fs::list_removable_drives(); the system drive is never one
/// of them.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/fs/removable_drive.hpp>

#include <atomic>
#include <filesystem>
#include <functional>
#include <string>
#include <string_view>

namespace dc::dub {

/// The kinds of drive image file.
enum class DriveImageFormat {
    raw,          ///< The sectors as they are (.img, .bin, .dd, .raw).
    vhd_fixed,    ///< A fixed VHD: the sectors and a footer.
    vhd_dynamic,  ///< A dynamic VHD: only the blocks that are not zeros.
    vhdx,         ///< A dynamic VHDX.
    vmdk,         ///< A monolithic sparse VMDK.
    vdi,          ///< A dynamic VDI of VirtualBox.
    qcow2,        ///< A QCOW2 file of QEMU (version 3).
};

/// Gives the name of a format, for example "vhd-dynamic".
[[nodiscard]] const char* drive_image_format_name(DriveImageFormat format) noexcept;

/// Reads a format from its name (raw, vhd-fixed, vhd-dynamic, vhdx, vmdk, vdi or qcow2; vhd is vhd-dynamic). It
/// fails with invalid_argument for another name.
[[nodiscard]] Result<DriveImageFormat> parse_drive_image_format(std::string_view name);

/// Gives the format of a file name from its extension: .vhd is vhd_dynamic, .vhdx, .vmdk, .vdi and .qcow2 are those
/// formats, and other names are raw.
[[nodiscard]] DriveImageFormat drive_image_format_of(const std::filesystem::path& file);

/// What a read did.
struct DriveImageResult {
    u64 bytes{0};           ///< The bytes of the drive that were read.
    std::string drive_md5;  ///< The MD5 of the bytes of the drive.
    std::string image_md5;  ///< The MD5 of the same bytes in the image (after verify), else empty.
    bool verified{false};   ///< The verify ran and the two MD5 values are the same.
};

/// Reads all sectors of a drive into an image file of a format, in parts of 4 MiB. The file is written under a
/// temporary name and renamed at the end. With verify, it opens the new file again and compares the MD5 of its
/// sectors with the MD5 of the drive. The progress gives 0 to 1 (the verify is the last fifth). It fails with io for
/// an error of the drive or the file, with conflict when cancel becomes true, and with the errors of
/// dc::fs::write_virtual_disk().
[[nodiscard]] Result<DriveImageResult> read_drive_image(fs::RawDrive& drive, const std::filesystem::path& file,
                                                        DriveImageFormat format, bool verify = true,
                                                        const std::function<void(f64)>& progress = {},
                                                        const std::atomic<bool>* cancel = nullptr);

/// Opens a drive with the opener (dc::fs::open_removable_drive() when it is not set) and gives it to a job.
using RawDriveOpener = std::function<Result<std::unique_ptr<fs::RawDrive>>(const std::string& device)>;

/// Sets the opener of read_drive_device(), for tests. An empty opener restores
/// dc::fs::open_removable_drive().
void set_raw_drive_opener(RawDriveOpener opener);

/// Opens a removable drive by its device name with the opener that is set (see set_raw_drive_opener()).
[[nodiscard]] Result<std::unique_ptr<fs::RawDrive>> open_raw_drive(const std::string& device);

/// Opens a removable drive by its device name and calls read_drive_image().
[[nodiscard]] Result<DriveImageResult> read_drive_device(const std::string& device, const std::filesystem::path& file,
                                                         DriveImageFormat format, bool verify = true,
                                                         const std::function<void(f64)>& progress = {},
                                                         const std::atomic<bool>* cancel = nullptr);

}  // namespace dc::dub
