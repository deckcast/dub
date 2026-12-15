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
#include <string_view>
#include <vector>

namespace dc::dub {

/// How Burn › USB drive puts an image on a drive.
enum class UsbWriteMode {
    as_is,  ///< Write the image as it is, from the first sector. For hybrid ISOs and drive images.
    uefi,   ///< Make an MBR with one FAT32 partition and copy the files of the ISO to it. UEFI boots from
            ///< \EFI\BOOT. For ISOs that are not hybrid. A Windows install.wim of 4 GiB or more is split into
            ///< .swm parts. An ISO with another file of 4 GiB or more also gets an NTFS partition with all the files.
};

/// Gives the name of a mode for the command line: "as-is" or "uefi".
[[nodiscard]] const char* usb_write_mode_name(UsbWriteMode mode) noexcept;

/// Reads a mode name of usb_write_mode_name(). It fails with invalid_argument for another name.
[[nodiscard]] Result<UsbWriteMode> parse_usb_write_mode(std::string_view name);

/// The settings of a write to USB drives.
struct UsbWriteSettings {
    bool verify{true};                       ///< Read each drive again after the write and compare it with the image.
    UsbWriteMode mode{UsbWriteMode::as_is};  ///< How the image goes on the drives.
    bool ntfs{false};  ///< uefi mode: also make the NTFS partition with all the files when no file is 4 GiB or more.
    bool split_wim{false};  ///< uefi mode: split sources/install.wim into .swm parts when it is less than 4 GiB too.
    u64 wim_part_bytes{u64{3800} << 20U};  ///< uefi mode: the largest part of a split install.wim.
};

/// The facts of an image for a USB drive.
struct UsbImageFacts {
    u64 bytes{0};                          ///< The size of the image file.
    bool volume{false};                    ///< The image has an ISO 9660 or UDF volume with files to copy.
    bool hybrid{false};                    ///< The image has an MBR partition table (a hybrid ISO or a drive image).
    bool udf{false};                       ///< The image has a UDF volume.
    bool from_udf{false};                  ///< The files and the label come from UDF, not from ISO 9660.
    std::string label;                     ///< The volume label.
    usize files{0};                        ///< The files of the volume.
    u64 file_bytes{0};                     ///< The bytes of the files.
    std::string efi_loader;                ///< The UEFI boot file, for example "EFI/BOOT/BOOTX64.EFI", or empty.
    bool bios_loader{false};               ///< The root folder has bootmgr, so a uefi drive also boots with BIOS.
    std::vector<std::string> large_files;  ///< The files of 4 GiB or more.
    usize wim_parts{0};  ///< The .swm parts of sources/install.wim in uefi mode, or 0 when the large files go to NTFS.
    std::string virtual_disk;  ///< The format of a virtual disk image (for example "VHD"), else empty. bytes is
                               ///< then the size of the disk, and the image is written as it is (its sectors).

    /// Gives the mode that fits the image: as_is for a hybrid image or an image without a volume of files, and uefi
    /// for an ISO with a UEFI boot file and no partition table.
    [[nodiscard]] UsbWriteMode suggested_mode() const noexcept;
};

/// Reads the facts of an image: the partition table, the ISO 9660 and UDF volumes and the files. It fails with
/// not_found and io for the file.
[[nodiscard]] Result<UsbImageFacts> inspect_usb_image(const std::filesystem::path& image);

/// Gives one line for the facts of an image, for example "ISO 9660 \"DEBIAN\", 812 files, 650 MB, hybrid".
[[nodiscard]] std::string describe_usb_image(const UsbImageFacts& facts);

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
    std::filesystem::path image;             ///< The image file.
    UsbWriteMode mode{UsbWriteMode::as_is};  ///< The mode of the write.
    bool split{false};                       ///< uefi mode: the drives have a FAT32 boot partition and an NTFS
                                             ///< partition, because the ISO has a file of 4 GiB or more.
    usize wim_parts{0};                      ///< uefi mode: sources/install.wim went to the drives as this many
                                             ///< .swm parts, or 0.
    bool bios_boot{false};                   ///< uefi mode: the drives also boot with BIOS (the ISO has bootmgr).
    u64 image_bytes{0};                      ///< The size of the image.
    std::string image_md5;                   ///< The MD5 of the image.
    std::vector<UsbDriveResult> drives;      ///< The result of each drive, in the order of the targets.

    /// Tells if each drive is good.
    [[nodiscard]] bool ok() const noexcept;
};

/// Writes the image to each drive with the mode of the settings. In uefi mode, each drive in turn gets a new MBR
/// with one active FAT32 partition (type 0Ch) from 1 MiB to the end, with the files and folders of the UDF volume
/// (when the image has one) or of the ISO 9660 volume, and the volume label. When the only file of 4 GiB or more is
/// sources/install.wim (or with split_wim), the image goes to the partition as sources/install.swm, install2.swm, ...
/// (dc::fs::split_wim()), which Windows Setup reads; the verify compares the parts. When the ISO has another file of
/// 4 GiB or more, an install.wim that cannot be split (solid resources), or with ntfs, the drive gets two partitions
/// instead: an active FAT32 boot partition with the files that boot (for a
/// Windows ISO, all except sources, and sources/boot.wim), then an NTFS partition (type 07h) to the end with all
/// the files. UEFI starts from the FAT32 partition, and Windows Setup finds install.wim on the NTFS partition. When
/// the root folder of the ISO has bootmgr (a Windows ISO), the MBR and the FAT32 partition also get the BIOS boot
/// code of core (dc::fs::bios_mbr_code() and Fat32Options::bios_boot), which starts bootmgr on a computer without
/// UEFI. The
/// verify then reads each file from each partition and compares it with the ISO; the MD5 values are of the files
/// in the order of the writes. uefi mode fails with invalid_argument for an image without an ISO 9660 or UDF
/// volume and for a drive that is too small for FAT32 or for the files.
///
/// In as_is mode, it writes the image to each drive from byte 0, in parts of 4 MiB. A virtual disk (VHD, VHDX, VMDK,
/// VDI or QCOW2, also differencing) is written as its sectors; a disk that is larger than the smallest drive is cut
/// to the drive when the bytes after it are zeros (a VHD rounds up to its geometry). Each part goes to each drive in
/// turn, so the image is read one time. The last part gets zeros to a whole sector. A drive that fails is noted in its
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
