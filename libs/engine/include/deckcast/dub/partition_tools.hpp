// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The partition tools of Dub: the forensic report of the partitions of a drive, a change of the partition table
/// (MBR, GPT, Apple, BSD, Sun, SGI, Amiga, Atari or PC-98), and a new file system (FAT32, exFAT or NTFS) on one
/// partition. The drive is a USB drive or a memory card from dc::fs::open_removable_drive(), or a disk image file (raw
/// sectors). The window (Explore › Partitions) and the command line (the partition command) both use
/// dc::dub::PartitionEditor. The work itself is in DeckCast core: dc::fs::analyze_partitions(), dc::fs::PartitionLayout
/// and dc::fs::format_partition().

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/fs/mbr_view.hpp>
#include <deckcast/fs/partition.hpp>
#include <deckcast/fs/partition_layout.hpp>
#include <deckcast/fs/partition_report.hpp>
#include <deckcast/fs/removable_drive.hpp>
#include <deckcast/fs/volume_check.hpp>
#include <deckcast/fs/volume_format.hpp>
#include <deckcast/fs/volume_resize.hpp>

#include <atomic>
#include <filesystem>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>

namespace dc::dub {

/// Reads and changes the partitions of one drive. Each call reads the drive again, so that the result agrees with
/// the drive after a change by another program. The editor is not safe for use from two threads at the same time.
class PartitionEditor {
public:
    /// Uses a drive that the caller keeps. The drive must live longer than the editor.
    explicit PartitionEditor(fs::RawDrive& drive) noexcept;
    /// Takes a drive. It must not be empty.
    explicit PartitionEditor(std::unique_ptr<fs::RawDrive> drive) noexcept;

    /// Opens a disk image file (raw sectors) with a sector size. With DriveAccess::read_only the editor cannot
    /// write. It fails with the errors of dc::fs::FileDrive::open().
    [[nodiscard]] static Result<PartitionEditor> open_image(const std::filesystem::path& file,
                                                            fs::DriveAccess access = fs::DriveAccess::read_only,
                                                            u32 sector_bytes = 512);

    /// Opens a target of the command line: a disk image file when a file has that path, else a removable drive by
    /// its device name (with or without "/dev/"), from dc::fs::list_removable_drives(). The system drive is never one
    /// of them. It fails with not_found when the target is neither, and with the errors of open_image() and
    /// dc::fs::open_removable_drive().
    [[nodiscard]] static Result<PartitionEditor> open_target(const std::string& target, fs::DriveAccess access);

    /// Gives the drive.
    [[nodiscard]] fs::RawDrive& drive() noexcept { return *drive_; }

    /// Makes the forensic report of the drive: the tables, the file systems, the map of the disk, the volumes in the
    /// unallocated space and the findings. It fails with the read errors of the drive.
    [[nodiscard]] Result<fs::PartitionReport> report(const fs::PartitionScanOptions& options = {});

    /// Reads the first sector of the drive for the MBR viewer: its fields and the name of its boot code.
    [[nodiscard]] Result<fs::MbrView> mbr_view();

    /// Reads the partition table of the drive as a layout that can change. It fails with not_found for a drive
    /// with no table, and with invalid_argument for a table that breaks the rules of its scheme (the report tells
    /// why).
    [[nodiscard]] Result<fs::PartitionLayout> layout();

    /// Makes an empty layout of a scheme (any scheme but none) for the size and the sector size of the drive. It writes
    /// nothing.
    [[nodiscard]] Result<fs::PartitionLayout> new_layout(fs::PartitionScheme scheme) const;

    /// Writes a layout to the drive. An MBR keeps the boot code that sector 0 has now. The other labels keep their
    /// boot code and the fields that a layout does not have (dc::fs::TableWriteOptions::previous gets the first
    /// 256 KiB of the drive). It fails with the errors of dc::fs::write_partition_layout().
    [[nodiscard]] Result<void> write(const fs::PartitionLayout& layout);

    /// Writes a new, empty file system on a partition of the table on the drive, then sets the type of the partition
    /// (the MBR type byte and the GPT type GUID) to agree with it and writes the table. It gives the new table entry.
    /// The progress gives 0 to 1. It fails with not_found for an unknown partition, with the errors of layout() and
    /// write(), and with the errors of dc::fs::format_partition().
    [[nodiscard]] Result<fs::LayoutEntry> format(u32 number, const fs::FormatOptions& options,
                                                 const std::function<void(f64)>& progress = {},
                                                 const std::atomic<bool>* cancel = nullptr);

    /// Gives the sizes that the file system in a partition can have: dc::fs::volume_resize_limits() at the place
    /// of the entry. It fails with unsupported for a file system that Dub cannot resize, and with the errors of the
    /// drive.
    [[nodiscard]] Result<fs::ResizeLimits> volume_limits(const fs::LayoutEntry& entry);

    /// Checks the file system of a partition of the table, read-only (dc::fs::check_volume()): NTFS, FAT, exFAT,
    /// ext, HFS and HFS+. It fails with not_found for an unknown partition, with unsupported for a file system without
    /// a check, and with the errors of layout() and of the check.
    [[nodiscard]] Result<fs::ConsistencyReport> check(u32 number, const fs::CheckOptions& options = {});
    /// Tells if repair() knows the file system of a partition of the table (FAT, exFAT, ext2, ext3, ext4, HFS+,
    /// HFSX and NTFS).
    [[nodiscard]] bool can_repair(u32 number);
    /// Repairs the file system of a partition of the table in place (dc::fs::repair_volume()). A repair can lose
    /// data: the caller must show dc::fs::repair_warning_text() and get a confirmation first. It fails like check(),
    /// and with the write errors of the drive.
    [[nodiscard]] Result<fs::RepairReport> repair(u32 number, const fs::RepairOptions& options = {});

private:
    /// Gives the byte offset and the bytes of a partition of the table.
    [[nodiscard]] Result<std::pair<u64, u64>> partition_bytes(u32 number);

    std::unique_ptr<fs::RawDrive> owned_;  ///< The drive, when the editor owns it.
    fs::RawDrive* drive_;                  ///< The drive.
};

/// Gives the sector after the end of the space after a place (end): the next partition of the same kind (primary or
/// logical) other than number, or the end of the usable sectors, rounded down to the alignment of the layout when
/// that is past the end.
[[nodiscard]] u64 end_of_space_after(const fs::PartitionLayout& layout, u32 number, u64 end, bool logical);

/// Gives the sector after the partition before a place (first), of the same kind and other than number, or the first
/// usable sector.
[[nodiscard]] u64 end_of_partition_before(const fs::PartitionLayout& layout, u32 number, u64 first, bool logical);

/// Reads a partition size as sectors. The text is a number with a unit: s (sectors), K, M, G or T (units of 1024
/// bytes; KiB, MiB, GiB and TiB are the same), or B (bytes). A number with no unit is MiB. "rest", "max" and an
/// empty text give 0, which PartitionLayout::add() reads as the rest of the free range. Bytes round down to whole
/// sectors. It fails with invalid_argument for other text and for a size that is not one sector or more.
[[nodiscard]] Result<u64> parse_partition_size(std::string_view text, u32 sector_bytes);

/// Gives the name of a scheme for people: the name of dc::fs::to_string(), for example "MBR" or "Amiga RDB", and
/// "no table" for none.
[[nodiscard]] const char* partition_scheme_name(fs::PartitionScheme scheme) noexcept;

/// One scheme of a new partition table: its key for the command line and its scheme.
struct PartitionSchemeKey {
    std::string_view key;        ///< The key, for example "gpt". GNU Parted uses the same keys, with "msdos" and "dvh"
                                 ///< as other names of "mbr" and "sgi".
    fs::PartitionScheme scheme;  ///< The scheme.
};

/// Gives the schemes of a new table, in the order of the user interface: gpt, mbr, apple, bsd, sun, sgi, amiga,
/// atari and pc98.
[[nodiscard]] std::span<const PartitionSchemeKey> partition_scheme_keys() noexcept;

/// Reads a scheme from its key, in any case. "msdos" and "dos" are mbr, "mac" is apple, "dvh" is sgi and "rdb" is
/// amiga. Other text fails with invalid_argument.
[[nodiscard]] Result<fs::PartitionScheme> parse_partition_scheme(std::string_view key);

/// Gives the type of a layout entry for people, for example "FAT32 (LBA)" or "EFI system".
[[nodiscard]] std::string layout_entry_type(const fs::PartitionLayout& layout, const fs::LayoutEntry& entry);

/// Gives a layout as text: the scheme, then one line for each partition (number, first sector, size, type, flags
/// and name), then the free ranges.
[[nodiscard]] std::string partition_layout_text(const fs::PartitionLayout& layout);

}  // namespace dc::dub
