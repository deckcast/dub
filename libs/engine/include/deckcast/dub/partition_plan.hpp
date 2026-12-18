// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The queue of partition operations of Dub, as in GNU GParted: the user adds operations (a new table, a new
/// partition, delete, move or resize, copy, a change of the type, the name or the flags, a new file system, and an
/// erase or a secure erase), sees the
/// result at once, and writes all of them with one Apply. Undo removes the last operation and Clear removes all.
/// Nothing touches the drive before apply().

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/dub/partition_tools.hpp>
#include <deckcast/fs/partition_layout.hpp>
#include <deckcast/fs/volume_format.hpp>

#include <atomic>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace dc::dub {

/// The kind of a partition operation.
enum class PartitionOpKind : u8 {
    new_table,  ///< Replaces the table with an empty table of a scheme.
    create,     ///< Adds a partition.
    remove,     ///< Removes a partition from the table. Its data stays on the drive.
    move,       ///< Moves or resizes a partition. Apply copies the data to a new first sector. The file system
                ///< keeps its size.
    change,     ///< Changes the fields of a partition other than its place: the type, the name and the flags.
    format,     ///< Writes a new, empty file system on a partition and gives the partition its type.
    copy,       ///< Adds a partition in free space with the type, the name and the data of another partition.
    erase,      ///< Removes the data of a partition, or of the whole drive (number 0), with an EraseMode.
};

/// How an erase removes the data.
enum class EraseMode : u8 {
    signatures,  ///< Writes zeros over the first and the last MiB: the boot sectors and the signatures of the file
                 ///< systems and the tables. The rest of the data stays, so it is fast, and tools can find files.
    zeros,       ///< Writes zeros over all sectors (secure erase, one pass), then reads them back to check.
    random,      ///< Writes random bytes over all sectors (secure erase, one pass).
    three_pass,  ///< Writes random bytes two times, then zeros, then reads them back to check (secure erase).
};

/// Gives the name of an erase mode: "quick", "zeros", "random" or "3pass".
[[nodiscard]] const char* to_string(EraseMode mode) noexcept;
/// Reads an erase mode from its name, in any case. "signatures" is quick and "three-pass" is 3pass. Other text fails
/// with invalid_argument.
[[nodiscard]] Result<EraseMode> parse_erase_mode(std::string_view name);

/// One operation of a PartitionPlan. Make it with one of the static functions.
struct PartitionOp {
    PartitionOpKind kind{PartitionOpKind::create};          ///< The kind.
    u32 number{0};                                          ///< The partition. create: push() sets it.
    fs::PartitionScheme scheme{fs::PartitionScheme::none};  ///< new_table: the scheme.
    fs::LayoutEntry entry;                                  ///< create: the new entry. change: the new fields.
    u64 first{0};                                           ///< move and copy: the new first sector.
    u64 sectors{0};                                         ///< move and copy: the new number of sectors.
    fs::FormatOptions format;                               ///< format: the file system and its label.
    u32 source{0};                                          ///< copy: the partition to copy.
    EraseMode erase_mode{EraseMode::signatures};            ///< erase: how.
    bool fit_volume{false};  ///< move: also make the file system (FAT, exFAT, NTFS) larger or smaller, as the
                             ///< partition. Apply skips it when the partition then has no such file system.
    std::string text;        ///< The text for people. push() sets it.

    /// Gives an operation that replaces the table with an empty table of a scheme.
    [[nodiscard]] static PartitionOp new_table(fs::PartitionScheme scheme);
    /// Gives an operation that adds an entry (see dc::fs::PartitionLayout::add(): 0 sectors is the rest of the
    /// first free range, and a first sector of 0 is the start of that range).
    [[nodiscard]] static PartitionOp create(const fs::LayoutEntry& entry);
    /// Gives an operation that removes a partition.
    [[nodiscard]] static PartitionOp remove(u32 number);
    /// Gives an operation that moves a partition to a first sector and gives it a number of sectors. With
    /// fit_volume, apply also grows or shrinks the file system in it (dc::fs::resize_volume()).
    [[nodiscard]] static PartitionOp move(u32 number, u64 first, u64 sectors, bool fit_volume = false);
    /// Gives an operation that sets the fields of a partition other than its place (see
    /// dc::fs::PartitionLayout::update()).
    [[nodiscard]] static PartitionOp change(u32 number, const fs::LayoutEntry& fields);
    /// Gives an operation that formats a partition.
    [[nodiscard]] static PartitionOp format_as(u32 number, const fs::FormatOptions& options);
    /// Gives an operation that copies a partition to a new partition at a first sector (0: the first free range that
    /// holds it) with a number of sectors (0: the size of the source). The new partition must not be smaller.
    [[nodiscard]] static PartitionOp copy(u32 source, u64 first, u64 sectors = 0);
    /// Gives an operation that erases a partition, or the whole drive with number 0 (the table too).
    [[nodiscard]] static PartitionOp erase(u32 number, EraseMode mode);
};

/// A queue of partition operations on the table of one drive, and the table that they give.
class PartitionPlan {
public:
    /// Makes an empty plan with no drive. preview() is empty.
    PartitionPlan() = default;
    /// Makes an empty plan for a drive: its table (empty for a drive with no table), its bytes and its sector size.
    PartitionPlan(std::optional<fs::PartitionLayout> disk, u64 disk_bytes, u32 sector_bytes);

    /// Does an operation on the preview and adds it to the queue. It gives the partition of the operation (create:
    /// the number of the new partition; new_table: 0). It fails, and changes nothing, with conflict for an
    /// operation on a partition when there is no table, with not_found for an unknown partition, and with the
    /// errors of dc::fs::PartitionLayout.
    Result<u32> push(PartitionOp op);
    /// Removes the last operation and shows the preview from before it. It gives false when the queue is empty.
    bool undo();
    /// Removes all operations.
    void clear();

    /// Gives the operations, in their order.
    [[nodiscard]] const std::vector<PartitionOp>& operations() const noexcept { return ops_; }
    /// Tells if the queue is empty.
    [[nodiscard]] bool empty() const noexcept { return ops_.empty(); }
    /// Gives the table of the drive, as the plan got it.
    [[nodiscard]] const std::optional<fs::PartitionLayout>& disk() const noexcept { return disk_; }
    /// Gives the table after all operations.
    [[nodiscard]] const std::optional<fs::PartitionLayout>& preview() const noexcept { return preview_; }
    /// Gives the last format operation of a partition of the preview, or nullptr. A partition with no such
    /// operation keeps the file system that is on the drive (when it was not made by the plan).
    [[nodiscard]] const fs::FormatOptions* pending_format(u32 number) const noexcept;
    /// Tells if a partition of the preview has the data of the partition of the drive with the same number: no new
    /// table, create, remove, format, erase or copy to it is in the queue (a move copies the data).
    [[nodiscard]] bool keeps_data(u32 number) const noexcept;
    /// Gives the partition of the drive whose data a partition of the preview has, through copies and moves, or 0
    /// when it has none (new, formatted or erased). A partition that keeps_data() gives its own number.
    [[nodiscard]] u32 data_source(u32 number) const noexcept;
    /// Tells if the last operation that gave a partition its data is an erase (of it or of the whole drive).
    [[nodiscard]] bool erased(u32 number) const noexcept;

    /// Does the operations on the drive, in their order: a move or a copy copies the data of the partition and tells
    /// a FAT, NTFS or exFAT volume its new start (dc::fs::relocate_volume()), an erase writes over it, a format writes
    /// the file system, and the table is written at the end (see PartitionEditor::write()). The drive must have the
    /// table of disk(). The progress gives 0 to 1. Cancel stops before the next operation, in a format and in an
    /// erase; the table
    /// is then not written. It fails with the errors of the drive, of PartitionEditor::write() and of
    /// dc::fs::format_partition(), and with conflict when cancel becomes true.
    [[nodiscard]] Result<void> apply(PartitionEditor& editor, const std::function<void(f64)>& progress = {},
                                     const std::atomic<bool>* cancel = nullptr) const;

private:
    /// Does one operation on a table and sets the number and the text of the operation. It is the work of push() and
    /// apply(), so that the two agree.
    [[nodiscard]] Result<u32> step(std::optional<fs::PartitionLayout>& layout, PartitionOp& op) const;
    /// Moves the data of a move from the old entry to the new one, and grows or shrinks its file system when the
    /// operation asks for it.
    [[nodiscard]] static Result<void> move_data(fs::RawDrive& drive, const PartitionOp& op, const fs::LayoutEntry& old,
                                                const fs::LayoutEntry& now, const std::function<void(f64)>& progress,
                                                const std::atomic<bool>* cancel);

    std::optional<fs::PartitionLayout> disk_;     ///< The table of the drive.
    std::optional<fs::PartitionLayout> preview_;  ///< The table after all operations.
    std::vector<PartitionOp> ops_;                ///< The operations.
    /// The preview before each operation, for undo() with no new work on the table.
    std::vector<std::optional<fs::PartitionLayout>> history_;
    u64 disk_bytes_{0};      ///< The bytes of the drive.
    u32 sector_bytes_{512};  ///< The sector size of the drive.
};

/// Copies sectors of a drive to another place of the same drive, in the order that is safe when the two ranges
/// overlap (from the end when the data moves to a higher sector). The progress gives 0 to 1. It fails with the
/// errors of the drive.
[[nodiscard]] Result<void> copy_sectors(fs::RawDrive& drive, u64 from, u64 to, u64 sectors,
                                        const std::function<void(f64)>& progress = {});

/// A run of sectors of a drive.
struct SectorRange {
    u64 first{0};    ///< The first sector.
    u64 sectors{0};  ///< The count of sectors.
};

/// Erases runs of sectors of a drive with a mode (see EraseMode): each pass goes over all runs. A signatures erase
/// writes zeros once over each whole run, without a check. Random bytes come from a xoshiro256** generator with a
/// seed from std::random_device. The modes that end with zeros read the sectors back and fail with io when one is not
/// zero. The progress gives 0 to 1. It fails with the errors of the drive, and with conflict when cancel becomes true.
[[nodiscard]] Result<void> erase_sector_ranges(fs::RawDrive& drive, const std::vector<SectorRange>& ranges,
                                               EraseMode mode, const std::function<void(f64)>& progress = {},
                                               const std::atomic<bool>* cancel = nullptr);

/// Erases sectors of a drive with a mode (see EraseMode). Random bytes come from a xoshiro256** generator with a
/// seed from std::random_device. The modes that end with zeros read the sectors back and fail with io when one is not
/// zero. The progress gives 0 to 1. It fails with the errors of the drive, and with conflict when cancel becomes true
/// (the sectors before the stop are erased).
[[nodiscard]] Result<void> erase_sectors(fs::RawDrive& drive, u64 first, u64 sectors, EraseMode mode,
                                         const std::function<void(f64)>& progress = {},
                                         const std::atomic<bool>* cancel = nullptr);

}  // namespace dc::dub
