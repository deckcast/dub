// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <gtest/gtest.h>

#include <deckcast/base/types.hpp>
#include <deckcast/fs/file_drive.hpp>
#include <deckcast/fs/removable_drive.hpp>

#include <algorithm>
#include <string>
#include <vector>

#include "deckcast/dub/partition_tools.hpp"
#include "test_dir.hpp"

namespace dc::dub {
namespace {

constexpr u64 kMiB = 1024 * 1024;

/// Reads sizes with each unit, and the empty, "rest" and "max" text as 0 (the rest of the free range).
TEST(PartitionTools, ParsesSizes) {
    EXPECT_EQ(parse_partition_size("100", 512).value(), 100 * kMiB / 512);
    EXPECT_EQ(parse_partition_size("100M", 512).value(), 100 * kMiB / 512);
    EXPECT_EQ(parse_partition_size("2 GiB", 4096).value(), 2 * 1024 * kMiB / 4096);
    EXPECT_EQ(parse_partition_size("64k", 512).value(), 128U);
    EXPECT_EQ(parse_partition_size("2048s", 512).value(), 2048U);
    EXPECT_EQ(parse_partition_size("1000b", 512).value(), 1U);
    EXPECT_EQ(parse_partition_size("", 512).value(), 0U);
    EXPECT_EQ(parse_partition_size("Rest", 512).value(), 0U);
    EXPECT_EQ(parse_partition_size("max", 512).value(), 0U);
    EXPECT_FALSE(parse_partition_size("12X", 512).ok());
    EXPECT_FALSE(parse_partition_size("M", 512).ok());
    EXPECT_FALSE(parse_partition_size("100b", 512).ok());
    EXPECT_FALSE(parse_partition_size("0s", 512).ok());
    EXPECT_FALSE(parse_partition_size("99999999999T", 512).ok());
}

/// Makes a GPT with two partitions, formats the second as exFAT, and reads the new type back from the drive. The
/// report then finds the exFAT volume and its serial number (an exFAT label is in the root folder, not the boot
/// sector).
TEST(PartitionTools, MakesFormatsAndReportsAPartition) {
    fs::MemoryDrive drive(64 * kMiB);
    PartitionEditor editor(drive);
    EXPECT_EQ(editor.layout().error().code, ErrorCode::not_found);

    auto layout = editor.new_layout(fs::PartitionScheme::gpt);
    ASSERT_TRUE(layout.ok()) << layout.error().message;
    fs::LayoutEntry efi;
    efi.sectors = 16 * kMiB / 512;
    efi.type_guid = *fs::parse_guid(fs::find_partition_kind("efi")->gpt_type);
    ASSERT_TRUE(layout.value().add(efi).ok());
    fs::LayoutEntry data;
    data.type_guid = *fs::parse_guid(fs::find_partition_kind("linux")->gpt_type);
    ASSERT_TRUE(layout.value().add(data).ok());
    ASSERT_TRUE(editor.write(layout.value()).ok());

    fs::FormatOptions options;
    options.kind = fs::VolumeKind::exfat;
    options.label = "DUB DATA";
    f64 last = 0;
    auto entry = editor.format(2, options, [&last](f64 p) { last = p; });
    ASSERT_TRUE(entry.ok()) << entry.error().message;
    EXPECT_DOUBLE_EQ(last, 1.0);

    auto again = editor.layout();
    ASSERT_TRUE(again.ok()) << again.error().message;
    ASSERT_EQ(again.value().entries().size(), 2U);
    EXPECT_EQ(again.value().find(2)->type_guid, entry.value().type_guid);
    EXPECT_EQ(layout_entry_type(again.value(), *again.value().find(2)), "Microsoft basic data");

    auto report = editor.report();
    ASSERT_TRUE(report.ok()) << report.error().message;
    ASSERT_EQ(report.value().partitions.size(), 2U);
    ASSERT_TRUE(report.value().partitions[1].volume.has_value());
    EXPECT_EQ(report.value().partitions[1].volume->file_system, "exFAT");
    EXPECT_FALSE(report.value().partitions[1].volume->serial.empty());

    const std::string text = partition_layout_text(again.value());
    EXPECT_NE(text.find("GPT, 67.1 MB, 512-byte sectors"), std::string::npos) << text;
    EXPECT_NE(text.find("EFI system"), std::string::npos) << text;
}

/// Checks the exFAT volume of a partition, damages its boot sector, then repairs it: the backup boot region goes back
/// to the main one and the volume is clean again. A partition without a file system has no check and no repair.
TEST(PartitionTools, ChecksAndRepairsAPartition) {
    fs::MemoryDrive drive(64 * kMiB);
    PartitionEditor editor(drive);
    auto layout = editor.new_layout(fs::PartitionScheme::gpt);
    ASSERT_TRUE(layout.ok()) << layout.error().message;
    fs::LayoutEntry empty;
    empty.sectors = 8 * kMiB / 512;
    empty.type_guid = *fs::parse_guid(fs::find_partition_kind("linux")->gpt_type);
    ASSERT_TRUE(layout.value().add(empty).ok());
    fs::LayoutEntry data = empty;
    data.sectors = 0;
    ASSERT_TRUE(layout.value().add(data).ok());
    ASSERT_TRUE(editor.write(layout.value()).ok());
    fs::FormatOptions options;
    options.kind = fs::VolumeKind::exfat;
    ASSERT_TRUE(editor.format(2, options).ok());

    auto clean = editor.check(2);
    ASSERT_TRUE(clean.ok()) << clean.error().message;
    EXPECT_EQ(clean.value().file_system, "exFAT");
    EXPECT_TRUE(clean.value().clean()) << fs::consistency_report_text(clean.value());
    EXPECT_TRUE(editor.can_repair(2));
    EXPECT_FALSE(editor.can_repair(1));
    EXPECT_EQ(editor.check(1).error().code, ErrorCode::unsupported);
    EXPECT_EQ(editor.check(9).error().code, ErrorCode::not_found);

    const u64 offset = editor.layout().value().find(2)->first * 512;
    drive.bytes()[static_cast<usize>(offset) + 100] ^= 0xFFU;
    auto damaged = editor.check(2);
    ASSERT_TRUE(damaged.ok());
    EXPECT_FALSE(damaged.value().clean());

    fs::RepairOptions dry;
    dry.dry_run = true;
    const auto before = drive.bytes();
    auto plan = editor.repair(2, dry);
    ASSERT_TRUE(plan.ok()) << plan.error().message;
    EXPECT_FALSE(plan.value().actions.empty());
    EXPECT_EQ(drive.bytes(), before);

    auto repaired = editor.repair(2);
    ASSERT_TRUE(repaired.ok()) << repaired.error().message;
    EXPECT_TRUE(repaired.value().repaired()) << fs::repair_report_text(repaired.value());
    EXPECT_TRUE(editor.check(2).value().clean());
}

/// An MBR keeps the boot code that sector 0 had before the write.
TEST(PartitionTools, KeepsTheBootCode) {
    fs::MemoryDrive drive(16 * kMiB);
    std::fill(drive.bytes().begin(), drive.bytes().begin() + 440, u8{0xEB});
    drive.bytes()[510] = 0x55;
    drive.bytes()[511] = 0xAA;
    PartitionEditor editor(drive);
    auto layout = editor.new_layout(fs::PartitionScheme::mbr);
    ASSERT_TRUE(layout.ok());
    fs::LayoutEntry entry;
    entry.mbr_type = 0x0C;
    ASSERT_TRUE(layout.value().add(entry).ok());
    ASSERT_TRUE(editor.write(layout.value()).ok());
    EXPECT_TRUE(std::all_of(drive.bytes().begin(), drive.bytes().begin() + 440, [](u8 b) { return b == 0xEB; }));
    EXPECT_EQ(editor.layout().value().entries().size(), 1U);
}

/// Opens an image file read-only: the report works, and a write fails.
TEST(PartitionTools, OpensAnImageFile) {
    const test::TestDir dir;
    const auto file = dir.path() / "disk.img";
    {
        auto drive = fs::FileDrive::create(file, 8 * kMiB);
        ASSERT_TRUE(drive.ok());
    }
    auto editor = PartitionEditor::open_image(file);
    ASSERT_TRUE(editor.ok()) << editor.error().message;
    EXPECT_EQ(editor.value().drive().size(), 8 * kMiB);
    auto report = editor.value().report();
    ASSERT_TRUE(report.ok());
    EXPECT_EQ(report.value().table.scheme, fs::PartitionScheme::none);
    auto layout = editor.value().new_layout(fs::PartitionScheme::mbr);
    ASSERT_TRUE(layout.ok());
    EXPECT_FALSE(editor.value().write(layout.value()).ok());
    EXPECT_EQ(PartitionEditor::open_image(dir.path() / "missing.img").error().code, ErrorCode::not_found);
}

/// Reads each scheme key and the GNU Parted names, in any case, and writes a table of each scheme that the editor
/// reads back. A Sun label keeps its label text through a second write (TableWriteOptions::previous).
TEST(PartitionTools, WritesEachScheme) {
    EXPECT_EQ(parse_partition_scheme("MSDOS").value(), fs::PartitionScheme::mbr);
    EXPECT_EQ(parse_partition_scheme("dvh").value(), fs::PartitionScheme::sgi);
    EXPECT_EQ(parse_partition_scheme("mac").value(), fs::PartitionScheme::apple);
    EXPECT_FALSE(parse_partition_scheme("loop").ok());
    EXPECT_EQ(partition_scheme_keys().size(), 9U);
    EXPECT_STREQ(partition_scheme_name(fs::PartitionScheme::none), "no table");
    for (const auto& k : partition_scheme_keys()) {
        EXPECT_EQ(parse_partition_scheme(k.key).value(), k.scheme);
        fs::MemoryDrive drive(64 * kMiB);
        PartitionEditor editor(drive);
        auto layout = editor.new_layout(k.scheme);
        ASSERT_TRUE(layout.ok()) << k.key << ": " << layout.error().message;
        fs::LayoutEntry entry;
        entry.sectors = 8 * kMiB / 512;
        entry.mbr_type = 0x83;
        ASSERT_TRUE(layout.value().add(entry).ok()) << k.key;
        ASSERT_TRUE(editor.write(layout.value()).ok()) << k.key;
        auto again = editor.layout();
        ASSERT_TRUE(again.ok()) << k.key << ": " << again.error().message;
        EXPECT_EQ(again.value().scheme(), k.scheme) << k.key;
        EXPECT_EQ(again.value().entries().size(), 1U) << k.key;
        EXPECT_NE(partition_layout_text(again.value()).find(fs::to_string(k.scheme)), std::string::npos) << k.key;
        if (k.scheme == fs::PartitionScheme::sun) {
            const std::vector<u8> label(drive.bytes().begin(), drive.bytes().begin() + 128);
            ASSERT_TRUE(editor.write(again.value()).ok());
            EXPECT_TRUE(std::equal(label.begin(), label.end(), drive.bytes().begin()));
        }
    }
}

}  // namespace
}  // namespace dc::dub
