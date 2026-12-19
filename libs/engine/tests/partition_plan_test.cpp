// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <gtest/gtest.h>

#include <deckcast/base/types.hpp>
#include <deckcast/fs/block_source.hpp>
#include <deckcast/fs/fat32.hpp>
#include <deckcast/fs/fat_reader.hpp>
#include <deckcast/fs/removable_drive.hpp>

#include <algorithm>
#include <atomic>
#include <map>
#include <string>
#include <vector>

#include "deckcast/dub/partition_plan.hpp"

namespace dc::dub {
namespace {

constexpr u64 kMiB = 1024 * 1024;
constexpr u64 kSectorsPerMiB = kMiB / 512;

/// Gives an entry of an MBR type and a size in MiB (0 is the rest of the free range).
fs::LayoutEntry entry_of(u8 mbr_type, u64 mib) {
    fs::LayoutEntry e;
    e.mbr_type = mbr_type;
    e.sectors = mib * kSectorsPerMiB;
    return e;
}

/// Fills the sectors of a partition with a pattern of its sector numbers.
void fill_pattern(fs::MemoryDrive& drive, u64 first, u64 sectors) {
    for (u64 s = 0; s < sectors; ++s) {
        std::fill_n(drive.bytes().begin() + static_cast<std::ptrdiff_t>((first + s) * 512), 512,
                    static_cast<u8>(s * 7 + 1));
    }
}

/// Tells if the sectors from first have the pattern of fill_pattern().
bool has_pattern(const fs::MemoryDrive& drive, u64 first, u64 sectors) {
    for (u64 s = 0; s < sectors; ++s) {
        const auto* p = drive.bytes().data() + (first + s) * 512;
        if (!std::all_of(p, p + 512, [s](u8 b) { return b == static_cast<u8>(s * 7 + 1); })) {
            return false;
        }
    }
    return true;
}

/// Queues operations on a drive with no table: a partition fails before a table, the preview follows each push,
/// undo goes back one step and clear goes back to the drive. Nothing is written before apply().
TEST(PartitionPlan, QueuesAndUndoes) {
    fs::MemoryDrive drive(64 * kMiB);
    PartitionPlan plan(std::nullopt, drive.size(), 512);
    EXPECT_EQ(plan.push(PartitionOp::create(entry_of(0x0C, 8))).error().code, ErrorCode::conflict);
    EXPECT_TRUE(plan.empty());
    ASSERT_TRUE(plan.push(PartitionOp::new_table(fs::PartitionScheme::mbr)).ok());
    const auto first = plan.push(PartitionOp::create(entry_of(0x0C, 8)));
    ASSERT_TRUE(first.ok());
    EXPECT_EQ(first.value(), 1U);
    const auto second = plan.push(PartitionOp::create(entry_of(0x83, 0)));
    ASSERT_TRUE(second.ok());
    EXPECT_EQ(plan.preview()->entries().size(), 2U);
    EXPECT_EQ(plan.push(PartitionOp::remove(9)).error().code, ErrorCode::not_found);
    EXPECT_EQ(plan.operations().size(), 3U);
    EXPECT_EQ(plan.operations()[0].text, "Create a new MBR partition table");
    EXPECT_NE(plan.operations()[1].text.find("Create partition 1"), std::string::npos) << plan.operations()[1].text;

    ASSERT_TRUE(plan.undo());
    EXPECT_EQ(plan.preview()->entries().size(), 1U);
    EXPECT_FALSE(plan.keeps_data(1));
    plan.clear();
    EXPECT_FALSE(plan.preview().has_value());
    EXPECT_FALSE(plan.undo());
    EXPECT_TRUE(std::all_of(drive.bytes().begin(), drive.bytes().end(), [](u8 b) { return b == 0; }));
}

/// Applies a new GPT with two partitions, a format and a name in one go, then moves the second partition up and
/// down with its data in a second plan.
TEST(PartitionPlan, AppliesAndMovesData) {
    fs::MemoryDrive drive(96 * kMiB);
    PartitionEditor editor(drive);
    PartitionPlan plan(std::nullopt, drive.size(), 512);
    ASSERT_TRUE(plan.push(PartitionOp::new_table(fs::PartitionScheme::gpt)).ok());
    ASSERT_TRUE(plan.push(PartitionOp::create(entry_of(0x0C, 40))).ok());
    ASSERT_TRUE(plan.push(PartitionOp::create(entry_of(0x83, 16))).ok());
    fs::FormatOptions options;
    options.kind = fs::VolumeKind::fat32;
    options.label = "DUB";
    ASSERT_TRUE(plan.push(PartitionOp::format_as(1, options)).ok());
    ASSERT_NE(plan.pending_format(1), nullptr);
    EXPECT_EQ(plan.pending_format(2), nullptr);
    auto fields = *plan.preview()->find(2);
    fields.name = "music";
    ASSERT_TRUE(plan.push(PartitionOp::change(2, fields)).ok());
    f64 last = 0;
    ASSERT_TRUE(plan.apply(editor, [&last](f64 p) { last = p; }).ok());
    EXPECT_DOUBLE_EQ(last, 1.0);

    auto disk = editor.layout();
    ASSERT_TRUE(disk.ok()) << disk.error().message;
    EXPECT_EQ(disk.value().find(2)->name, "music");
    auto report = editor.report();
    ASSERT_TRUE(report.ok());
    ASSERT_TRUE(report.value().partitions[0].volume.has_value());
    EXPECT_EQ(report.value().partitions[0].volume->file_system, "FAT32");

    const auto part = *disk.value().find(2);
    fill_pattern(drive, part.first, part.sectors);
    PartitionPlan move(disk.value(), drive.size(), 512);
    EXPECT_TRUE(move.keeps_data(2));
    const u64 up = part.first + 4 * kSectorsPerMiB;
    ASSERT_TRUE(move.push(PartitionOp::move(2, up, part.sectors)).ok());
    EXPECT_TRUE(move.keeps_data(2));
    ASSERT_TRUE(move.push(PartitionOp::format_as(1, options)).ok());
    EXPECT_FALSE(move.keeps_data(1));
    ASSERT_TRUE(move.undo());
    ASSERT_TRUE(move.apply(editor).ok());
    EXPECT_TRUE(has_pattern(drive, up, part.sectors));
    EXPECT_EQ(editor.layout().value().find(2)->first, up);

    PartitionPlan back(editor.layout().value(), drive.size(), 512);
    ASSERT_TRUE(back.push(PartitionOp::move(2, part.first, part.sectors + 2 * kSectorsPerMiB)).ok());
    ASSERT_TRUE(back.apply(editor).ok());
    EXPECT_TRUE(has_pattern(drive, part.first, part.sectors));
    EXPECT_EQ(editor.layout().value().find(2)->sectors, part.sectors + 2 * kSectorsPerMiB);
}

/// Gives the files of the FAT volume of a partition, by path.
std::map<std::string, std::vector<u8>> fat_files(const fs::MemoryDrive& drive, const fs::LayoutEntry& part) {
    std::vector<u8> bytes(drive.bytes().begin() + static_cast<std::ptrdiff_t>(part.first * 512),
                          drive.bytes().begin() + static_cast<std::ptrdiff_t>(part.end() * 512));
    fs::MemorySource source(bytes, 512);
    std::map<std::string, std::vector<u8>> out;
    auto volume = fs::open_fat(source);
    EXPECT_TRUE(volume.ok());
    if (!volume.ok()) {
        return out;
    }
    EXPECT_TRUE(volume.value()
                    .walk([&](const std::string& path, const fs::Entry& e) {
                        if (!e.folder) {
                            std::vector<u8> data(static_cast<usize>(e.size));
                            EXPECT_TRUE(volume.value().read(e, 0, data).ok());
                            out[path] = std::move(data);
                        }
                        return true;
                    })
                    .ok());
    return out;
}

/// A FAT32 partition whose first file was erased: a resize with fit_volume shrinks the file system first (the file
/// at the end moves to the free start), and a move with a larger size copies the data, then grows the file system at
/// the new place.
TEST(PartitionPlan, ShrinksAndGrowsTheFileSystem) {
    fs::MemoryDrive drive(160 * kMiB);
    PartitionEditor editor(drive);
    PartitionPlan plan(std::nullopt, drive.size(), 512);
    ASSERT_TRUE(plan.push(PartitionOp::new_table(fs::PartitionScheme::gpt)).ok());
    ASSERT_TRUE(plan.push(PartitionOp::create(entry_of(0x0C, 64))).ok());
    ASSERT_TRUE(plan.apply(editor).ok());
    const auto part = *editor.layout().value().find(1);
    std::vector<u8> song(3 * kMiB);
    for (usize i = 0; i < song.size(); ++i) {
        song[i] = static_cast<u8>((i * 2654435761U) >> 13U);
    }
    std::vector<fs::FatNode> nodes(2);
    nodes[0].path = "filler.bin";
    nodes[0].size = 48 * kMiB;
    nodes[0].read = [](u64, std::span<u8> out) {
        std::fill(out.begin(), out.end(), u8{1});
        return Result<void>{};
    };
    nodes[1].path = "Music/song.wav";
    nodes[1].size = song.size();
    nodes[1].read = [&song](u64 offset, std::span<u8> out) {
        std::copy_n(song.begin() + static_cast<std::ptrdiff_t>(offset), out.size(), out.begin());
        return Result<void>{};
    };
    fs::Fat32Options fat;
    fat.cluster_bytes = 512;
    ASSERT_TRUE(fs::write_fat32(drive, part.first * 512, part.sectors * 512, nodes, fat).ok());
    {
        std::vector<u8> bytes(drive.bytes().begin() + static_cast<std::ptrdiff_t>(part.first * 512),
                              drive.bytes().begin() + static_cast<std::ptrdiff_t>(part.end() * 512));
        fs::MemorySource source(bytes, 512);
        auto volume = fs::open_fat(source);
        ASSERT_TRUE(volume.ok());
        auto erase = volume.value().erase_plan("/filler.bin");
        ASSERT_TRUE(erase.ok());
        for (const auto& patch : erase.value().remove) {
            std::copy(patch.bytes.begin(), patch.bytes.end(),
                      drive.bytes().begin() + static_cast<std::ptrdiff_t>(part.first * 512 + patch.offset));
        }
    }
    const auto before = fat_files(drive, part);
    ASSERT_EQ(before.size(), 1U);
    auto limits = editor.volume_limits(part);
    ASSERT_TRUE(limits.ok()) << limits.error().message;
    EXPECT_EQ(limits.value().file_system, "FAT32");
    EXPECT_EQ(limits.value().bytes, 64 * kMiB);

    const u64 small = 40 * kSectorsPerMiB;
    ASSERT_GE(small * 512, limits.value().min_bytes);
    PartitionPlan shrink(editor.layout().value(), drive.size(), 512);
    ASSERT_TRUE(shrink.push(PartitionOp::move(1, part.first, small, true)).ok());
    EXPECT_NE(shrink.operations().back().text.find("shrink its file system"), std::string::npos);
    ASSERT_TRUE(shrink.apply(editor).ok());
    const auto shrunk = *editor.layout().value().find(1);
    auto after = editor.volume_limits(shrunk);
    ASSERT_TRUE(after.ok()) << after.error().message;
    EXPECT_EQ(after.value().bytes, small * 512);
    EXPECT_EQ(fat_files(drive, shrunk), before);

    const u64 up = part.first + 8 * kSectorsPerMiB;
    PartitionPlan grow(editor.layout().value(), drive.size(), 512);
    ASSERT_TRUE(grow.push(PartitionOp::move(1, up, 90 * kSectorsPerMiB, true)).ok());
    EXPECT_NE(grow.operations().back().text.find("grow its file system"), std::string::npos);
    ASSERT_TRUE(grow.apply(editor).ok());
    const auto moved = *editor.layout().value().find(1);
    EXPECT_EQ(moved.first, up);
    auto grown = editor.volume_limits(moved);
    ASSERT_TRUE(grown.ok()) << grown.error().message;
    EXPECT_EQ(grown.value().bytes, 90 * kMiB);
    EXPECT_EQ(fat_files(drive, moved), before);
}

/// A cancel before apply() writes nothing.
TEST(PartitionPlan, StopsOnCancel) {
    fs::MemoryDrive drive(16 * kMiB);
    PartitionEditor editor(drive);
    PartitionPlan plan(std::nullopt, drive.size(), 512);
    ASSERT_TRUE(plan.push(PartitionOp::new_table(fs::PartitionScheme::mbr)).ok());
    const std::atomic<bool> cancel{true};
    EXPECT_EQ(plan.apply(editor, {}, &cancel).error().code, ErrorCode::conflict);
    EXPECT_TRUE(std::all_of(drive.bytes().begin(), drive.bytes().end(), [](u8 b) { return b == 0; }));
}

/// copy_sectors() keeps the data when the two ranges overlap, in both directions, and across chunks.
TEST(PartitionPlan, CopiesOverlappingSectors) {
    fs::MemoryDrive drive(32 * kMiB);
    const u64 sectors = 10 * kSectorsPerMiB + 3;
    fill_pattern(drive, 100, sectors);
    ASSERT_TRUE(copy_sectors(drive, 100, 1100, sectors).ok());
    EXPECT_TRUE(has_pattern(drive, 1100, sectors));
    ASSERT_TRUE(copy_sectors(drive, 1100, 50, sectors).ok());
    EXPECT_TRUE(has_pattern(drive, 50, sectors));
}

/// Copies a partition with its data to free space, then erases the copy quickly and the source securely.
TEST(PartitionPlan, CopiesAndErases) {
    fs::MemoryDrive drive(64 * kMiB);
    PartitionEditor editor(drive);
    PartitionPlan plan(std::nullopt, drive.size(), 512);
    ASSERT_TRUE(plan.push(PartitionOp::new_table(fs::PartitionScheme::gpt)).ok());
    auto fields = entry_of(0x83, 8);
    fields.name = "data";
    ASSERT_TRUE(plan.push(PartitionOp::create(fields)).ok());
    ASSERT_TRUE(plan.apply(editor).ok());
    const auto source = *editor.layout().value().find(1);
    fill_pattern(drive, source.first, source.sectors);

    PartitionPlan copy(editor.layout().value(), drive.size(), 512);
    EXPECT_EQ(copy.push(PartitionOp::copy(1, 0, 1)).error().code, ErrorCode::invalid_argument);
    const auto number = copy.push(PartitionOp::copy(1, 0));
    ASSERT_TRUE(number.ok()) << number.error().message;
    EXPECT_EQ(copy.data_source(number.value()), 1U);
    EXPECT_FALSE(copy.keeps_data(number.value()));
    EXPECT_EQ(copy.preview()->find(number.value())->name, "data");
    ASSERT_TRUE(copy.apply(editor).ok());
    const auto target = *editor.layout().value().find(number.value());
    EXPECT_TRUE(has_pattern(drive, target.first, source.sectors));

    PartitionPlan erase(editor.layout().value(), drive.size(), 512);
    ASSERT_TRUE(erase.push(PartitionOp::erase(number.value(), EraseMode::signatures)).ok());
    ASSERT_TRUE(erase.push(PartitionOp::erase(1, EraseMode::three_pass)).ok());
    EXPECT_TRUE(erase.erased(1));
    EXPECT_NE(erase.operations()[1].text.find("Secure erase partition 1 (3pass"), std::string::npos)
        << erase.operations()[1].text;
    ASSERT_TRUE(erase.apply(editor).ok());
    const auto zero_at = [&drive](u64 sector) { return drive.bytes()[static_cast<usize>(sector * 512 + 100)] == 0; };
    EXPECT_TRUE(zero_at(target.first));
    EXPECT_TRUE(zero_at(target.first + target.sectors - 1));
    EXPECT_FALSE(zero_at(target.first + kSectorsPerMiB + 5));  // A quick erase keeps the middle.
    const auto* first = drive.bytes().data() + source.first * 512;
    EXPECT_TRUE(std::all_of(first, first + source.sectors * 512, [](u8 b) { return b == 0; }));
    EXPECT_EQ(editor.layout().value().entries().size(), 2U);
}

/// Erases the whole drive: the table goes too, and a new table after the erase is written.
TEST(PartitionPlan, ErasesTheDrive) {
    fs::MemoryDrive drive(8 * kMiB);
    PartitionEditor editor(drive);
    PartitionPlan plan(std::nullopt, drive.size(), 512);
    ASSERT_TRUE(plan.push(PartitionOp::new_table(fs::PartitionScheme::mbr)).ok());
    ASSERT_TRUE(plan.push(PartitionOp::create(entry_of(0x0C, 0))).ok());
    ASSERT_TRUE(plan.apply(editor).ok());
    fill_pattern(drive, 4000, 100);

    PartitionPlan wipe(editor.layout().value(), drive.size(), 512);
    ASSERT_TRUE(wipe.push(PartitionOp::erase(0, EraseMode::random)).ok());
    EXPECT_FALSE(wipe.preview().has_value());
    EXPECT_TRUE(wipe.erased(1));
    ASSERT_TRUE(wipe.apply(editor).ok());
    EXPECT_FALSE(has_pattern(drive, 4000, 100));
    EXPECT_EQ(editor.layout().error().code, ErrorCode::not_found);

    PartitionPlan again(std::nullopt, drive.size(), 512);
    ASSERT_TRUE(again.push(PartitionOp::erase(0, EraseMode::zeros)).ok());
    ASSERT_TRUE(again.push(PartitionOp::new_table(fs::PartitionScheme::gpt)).ok());
    ASSERT_TRUE(again.apply(editor).ok());
    EXPECT_EQ(editor.layout().value().scheme(), fs::PartitionScheme::gpt);
}

/// Reads the erase modes, and stops an erase on cancel.
TEST(PartitionPlan, ReadsEraseModesAndCancels) {
    EXPECT_EQ(parse_erase_mode("QUICK").value(), EraseMode::signatures);
    EXPECT_EQ(parse_erase_mode("three-pass").value(), EraseMode::three_pass);
    EXPECT_EQ(parse_erase_mode("random").value(), EraseMode::random);
    EXPECT_STREQ(to_string(EraseMode::three_pass), "3pass");
    EXPECT_FALSE(parse_erase_mode("dod").ok());
    fs::MemoryDrive drive(16 * kMiB);
    const std::atomic<bool> cancel{true};
    EXPECT_EQ(erase_sectors(drive, 0, 1000, EraseMode::zeros, {}, &cancel).error().code, ErrorCode::conflict);
}

}  // namespace
}  // namespace dc::dub
