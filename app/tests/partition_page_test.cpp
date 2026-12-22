// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/base/types.hpp>
#include <deckcast/fs/file_drive.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>

#include "disc_source.hpp"
#include "partition_page.hpp"
#include "post_queue.hpp"
#include "shell.hpp"
#include "test_dir.hpp"

namespace dc::dub::app {
namespace {

constexpr u64 kMiB = 1024 * 1024;

/// The window parts that the page needs, with the demo USB drives.
struct Fixture {
    test::TestDir dir;
    ui::Root root{ui::Theme::make(ui::Product::dub, ui::Mode::light)};
    Shell shell{root, {}, true};
    test::PostQueue posts;
    std::unique_ptr<DiscSource> source{make_demo_source(0)};

    /// Runs the worker job and the posted functions.
    void settle(PartitionPage& page) {
        page.wait_for_worker();
        posts.drain();
    }
};

/// Gives the text of a cell of the partitions table, or an empty text when the row is not there.
std::string cell(const PartitionPage& page, usize row, usize column) {
    const auto& model = page.partitions_model();
    return row < model.row_count() ? std::string(model.cell(row, column)) : std::string();
}

/// Reads the demo stick: one FAT32 partition with the label DEMO STICK, in the list and in the disk map.
TEST(PartitionPage, ReadsTheDemoStick) {
    Fixture f;
    PartitionPage page(f.root, f.shell, f.posts.poster(), *f.source);
    ASSERT_EQ(page.drives().size(), 2U);
    page.choose_drive("demo-usb-1");
    page.start_report();
    f.settle(page);
    ASSERT_TRUE(page.report().has_value()) << page.notice_text();
    EXPECT_EQ(page.report()->table.scheme, fs::PartitionScheme::mbr);
    ASSERT_TRUE(page.layout().has_value());
    ASSERT_GE(page.partitions_model().row_count(), 1U);
    EXPECT_EQ(cell(page, 0, PartitionPage::col_partition), "#1");
    EXPECT_EQ(cell(page, 0, PartitionPage::col_file_system), "FAT32");
    EXPECT_EQ(cell(page, 0, PartitionPage::col_label), "DEMO STICK");
    EXPECT_FALSE(page.changed());
    ASSERT_EQ(page.map().blocks().size(), page.partitions_model().row_count());
    EXPECT_EQ(page.map().blocks()[0].file_system, "FAT32");

    page.select_partition(1);
    EXPECT_EQ(page.map().selected(), 0U);
    EXPECT_NE(page.partition_information(1).find("Label: DEMO STICK"), std::string::npos)
        << page.partition_information(1);
    const auto items = page.partition_menu_items();
    ASSERT_FALSE(items.empty());
    EXPECT_FALSE(items.front().enabled);  // New needs free space.
    EXPECT_TRUE(items[1].enabled);        // Delete.
    EXPECT_EQ(page.device_menu_items()[3].submenu.size(), 9U);
    const auto device = page.device_menu_items();
    const auto view = std::find_if(device.begin(), device.end(), [](const auto& i) { return i.text == "View MBR..."; });
    ASSERT_NE(view, device.end());
    EXPECT_TRUE(view->enabled);
    ASSERT_TRUE(page.mbr_view().has_value());
    EXPECT_TRUE(page.mbr_view()->facts.signature);
    EXPECT_EQ(page.mbr_view()->slots[0].type, page.report()->mbr->entries.at(0).type);
    EXPECT_EQ(page.mbr_view()->boot_code.family, fs::BootCodeFamily::deckcast) << page.mbr_view()->boot_code.name;

    const auto text = f.dir.path() / "report.txt";
    const auto json = f.dir.path() / "report.json";
    ASSERT_TRUE(page.export_report(text, false).ok());
    ASSERT_TRUE(page.export_report(json, true).ok());
    std::ifstream in(json);
    const std::string body((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    EXPECT_NE(body.find("\"scheme\""), std::string::npos) << body.substr(0, 200);
}

/// Queues a GPT on the empty demo card with two partitions, a resize, a format and a name, undoes and clears, then
/// applies the queue in one go and reads the card again.
TEST(PartitionPage, PartitionsAndFormatsTheDemoCard) {
    Fixture f;
    PartitionPage page(f.root, f.shell, f.posts.poster(), *f.source);
    page.choose_drive("demo-usb-2");
    EXPECT_EQ(page.add_partition("fat32", "").error().code, ErrorCode::conflict);
    page.start_report();
    f.settle(page);
    ASSERT_TRUE(page.report().has_value()) << page.notice_text();
    EXPECT_FALSE(page.layout().has_value());
    EXPECT_EQ(page.add_partition("fat32", "").error().code, ErrorCode::conflict);

    ASSERT_TRUE(page.new_table(fs::PartitionScheme::gpt).ok());
    auto first = page.add_partition("efi", "2M");
    ASSERT_TRUE(first.ok()) << first.error().message;
    auto second = page.add_partition("fat32", "");
    ASSERT_TRUE(second.ok()) << second.error().message;
    EXPECT_EQ(page.selected_partition(), second.value());
    EXPECT_TRUE(page.changed());
    EXPECT_EQ(page.add_partition("nope", "").error().code, ErrorCode::invalid_argument);

    // Shrink the second partition, then grow it again to the end of the free space.
    ASSERT_TRUE(page.resize_partition(second.value(), "2M").ok());
    EXPECT_EQ(page.layout()->find(second.value())->sectors, 2 * kMiB / 512);
    ASSERT_TRUE(page.resize_partition(second.value(), "").ok());
    EXPECT_GT(page.layout()->find(second.value())->sectors, 2 * kMiB / 512);

    fs::FormatOptions options;
    options.kind = fs::VolumeKind::exfat;
    options.label = "CARD";
    ASSERT_TRUE(page.format_partition(second.value(), options).ok());
    ASSERT_TRUE(page.set_partition_name(second.value(), "music").ok());
    ASSERT_TRUE(page.set_bootable(first.value(), true).ok());
    EXPECT_EQ(page.operations_model().row_count(), page.plan().operations().size());
    EXPECT_EQ(page.plan().operations().size(), 8U);
    bool shown = false;
    for (usize r = 0; r < page.partitions_model().row_count(); ++r) {
        shown = shown || (cell(page, r, PartitionPage::col_file_system) == "exFAT" &&
                          cell(page, r, PartitionPage::col_label) == "CARD");
    }
    EXPECT_TRUE(shown);

    // Delete the first partition, undo it, then clear and queue again.
    ASSERT_TRUE(page.remove_partition(first.value()).ok());
    EXPECT_EQ(page.layout()->entries().size(), 1U);
    ASSERT_TRUE(page.undo());
    EXPECT_EQ(page.layout()->entries().size(), 2U);
    page.clear_operations();
    EXPECT_FALSE(page.changed());
    EXPECT_FALSE(page.layout().has_value());
    ASSERT_TRUE(page.new_table(fs::PartitionScheme::gpt).ok());
    ASSERT_TRUE(page.add_partition("efi", "2M").ok());
    second = page.add_partition("fat32", "");
    ASSERT_TRUE(second.ok());
    ASSERT_TRUE(page.format_partition(second.value(), options).ok());
    ASSERT_TRUE(page.set_partition_name(second.value(), "music").ok());

    page.start_apply();
    f.settle(page);
    EXPECT_NE(page.notice_text().find("5 operations applied"), std::string::npos) << page.notice_text();
    EXPECT_FALSE(page.changed());
    ASSERT_TRUE(page.layout().has_value());
    EXPECT_EQ(page.layout()->scheme(), fs::PartitionScheme::gpt);
    ASSERT_EQ(page.layout()->entries().size(), 2U);
    EXPECT_EQ(page.layout()->find(second.value())->name, "music");
    bool found = false;
    for (usize r = 0; r < page.partitions_model().row_count(); ++r) {
        found = found || cell(page, r, PartitionPage::col_file_system) == "exFAT";
    }
    EXPECT_TRUE(found);
}

/// Makes a table of each type of GNU Parted on the demo card, with one partition, and reads it back.
TEST(PartitionPage, WritesEachTableType) {
    Fixture f;
    PartitionPage page(f.root, f.shell, f.posts.poster(), *f.source);
    page.choose_drive("demo-usb-2");
    for (const auto& k : partition_scheme_keys()) {
        page.start_report();
        f.settle(page);
        ASSERT_TRUE(page.report().has_value()) << page.notice_text();
        ASSERT_TRUE(page.new_table(k.scheme).ok()) << k.key;
        auto added = page.add_partition("linux", "4M");
        ASSERT_TRUE(added.ok()) << k.key << ": " << added.error().message;
        page.start_apply();
        f.settle(page);
        ASSERT_TRUE(page.layout().has_value()) << k.key << ": " << page.notice_text();
        EXPECT_EQ(page.layout()->scheme(), k.scheme) << k.key;
        EXPECT_EQ(page.layout()->entries().size(), 1U) << k.key;
        EXPECT_EQ(page.report()->table.scheme, k.scheme) << k.key;
    }
}

/// Moves a partition with the Resize/Move fields: the free space before and the new size.
TEST(PartitionPage, MovesAPartition) {
    Fixture f;
    PartitionPage page(f.root, f.shell, f.posts.poster(), *f.source);
    page.choose_drive("demo-usb-2");
    page.start_report();
    f.settle(page);
    ASSERT_TRUE(page.new_table(fs::PartitionScheme::mbr).ok());
    auto number = page.add_partition("fat32", "4M");
    ASSERT_TRUE(number.ok());
    const u64 first = page.layout()->find(number.value())->first;
    ASSERT_TRUE(page.move_partition(number.value(), "2M", "").ok());
    EXPECT_EQ(page.layout()->find(number.value())->first, first + 2 * kMiB / 512);
    EXPECT_EQ(page.layout()->find(number.value())->sectors, 4 * kMiB / 512);
    EXPECT_FALSE(page.move_partition(number.value(), "x", "").ok());
    ASSERT_TRUE(page.move_partition(number.value(), "0", "6M").ok());
    EXPECT_EQ(page.layout()->find(number.value())->first, first);
    EXPECT_EQ(page.layout()->find(number.value())->sectors, 6 * kMiB / 512);
    EXPECT_EQ(page.map().blocks().size(), page.partitions_model().row_count());
}

/// An exFAT partition of the drive: the Grow and Shrink commands queue sizes inside the limits of the file system,
/// and Apply resizes the file system with the partition.
TEST(PartitionPage, GrowsAndShrinksAFileSystem) {
    Fixture f;
    PartitionPage page(f.root, f.shell, f.posts.poster(), *f.source);
    page.choose_drive("demo-usb-2");
    page.start_report();
    f.settle(page);
    ASSERT_TRUE(page.new_table(fs::PartitionScheme::mbr).ok());
    auto number = page.add_partition("ntfs", "4M");
    ASSERT_TRUE(number.ok()) << number.error().message;
    fs::FormatOptions options;
    options.kind = fs::VolumeKind::exfat;
    ASSERT_TRUE(page.format_partition(number.value(), options).ok());
    EXPECT_FALSE(page.volume_limits(number.value()).has_value());  // The format is not on the drive yet.
    page.start_apply();
    f.settle(page);
    const auto limits = page.volume_limits(number.value());
    ASSERT_TRUE(limits.has_value()) << page.notice_text();
    EXPECT_EQ(limits->file_system, "exFAT");
    EXPECT_EQ(limits->bytes, 4 * kMiB);

    ASSERT_TRUE(page.shrink_partition(number.value()).ok());
    const u64 small = page.layout()->find(number.value())->sectors;
    EXPECT_LT(small, 4 * kMiB / 512);
    EXPECT_GE(small * 512, limits->min_bytes);
    EXPECT_NE(page.plan().operations().back().text.find("shrink its file system"), std::string::npos);
    EXPECT_FALSE(page.resize_partition(number.value(), "1s").ok());  // Smaller than the file system allows.
    page.start_apply();
    f.settle(page);
    ASSERT_TRUE(page.volume_limits(number.value()).has_value()) << page.notice_text();
    EXPECT_EQ(page.volume_limits(number.value())->bytes, small * 512);

    ASSERT_TRUE(page.resize_partition(number.value(), "").ok());
    const u64 big = page.layout()->find(number.value())->sectors;
    EXPECT_GT(big, 4 * kMiB / 512);
    page.start_apply();
    f.settle(page);
    ASSERT_TRUE(page.volume_limits(number.value()).has_value()) << page.notice_text();
    EXPECT_EQ(page.volume_limits(number.value())->bytes, big * 512);
}

/// Reads an image file, and says so when the image is not there.
TEST(PartitionPage, ReadsAnImageFile) {
    Fixture f;
    PartitionPage page(f.root, f.shell, f.posts.poster(), *f.source);
    page.set_image(f.dir.path() / "missing.img");
    page.start_report();
    f.settle(page);
    EXPECT_FALSE(page.report().has_value());
    EXPECT_NE(page.notice_text().find("could not be read"), std::string::npos) << page.notice_text();

    const auto file = f.dir.path() / "disk.img";
    ASSERT_TRUE(fs::FileDrive::create(file, 4 * kMiB).ok());
    page.set_image(file);
    page.set_deep_scan(true);
    page.start_report();
    f.settle(page);
    ASSERT_TRUE(page.report().has_value()) << page.notice_text();
    EXPECT_EQ(page.report()->disk_bytes, 4 * kMiB);
}

/// Refuses to make the FAT32 partition of the demo stick smaller than its file system allows, then copies a new
/// exFAT partition into free space with Copy and Paste, erases the copy, and queues a secure erase of the drive.
TEST(PartitionPage, CopiesAndErasesPartitions) {
    Fixture f;
    PartitionPage page(f.root, f.shell, f.posts.poster(), *f.source);
    page.choose_drive("demo-usb-1");
    page.start_report();
    f.settle(page);
    ASSERT_TRUE(page.layout().has_value()) << page.notice_text();
    EXPECT_EQ(page.paste_partition().error().code, ErrorCode::conflict);
    // FAT32 cannot be smaller than about 33 MB: the stick gets a small exFAT partition to copy.
    EXPECT_FALSE(page.resize_partition(1, "16M").ok());
    ASSERT_TRUE(page.new_table(fs::PartitionScheme::mbr).ok());
    ASSERT_TRUE(page.add_partition("ntfs", "16M").ok());
    fs::FormatOptions options;
    options.kind = fs::VolumeKind::exfat;
    options.label = "DEMO STICK";
    ASSERT_TRUE(page.format_partition(1, options).ok());
    page.start_apply();
    f.settle(page);
    ASSERT_TRUE(page.layout().has_value()) << page.notice_text();
    ASSERT_TRUE(page.copy_partition(1).ok());
    EXPECT_EQ(page.copied_partition(), 1U);
    EXPECT_EQ(page.paste_partition().error().code, ErrorCode::conflict);  // A partition is selected.
    ASSERT_TRUE(page.select_free_space());
    auto copy = page.paste_partition();
    ASSERT_TRUE(copy.ok()) << copy.error().message;
    bool shown = false;
    for (usize r = 0; r < page.partitions_model().row_count(); ++r) {
        shown = shown || (cell(page, r, PartitionPage::col_partition) == "#" + std::to_string(copy.value()) &&
                          cell(page, r, PartitionPage::col_file_system) == "exFAT");
    }
    EXPECT_TRUE(shown);

    page.start_apply();
    f.settle(page);
    ASSERT_TRUE(page.layout().has_value()) << page.notice_text();
    ASSERT_EQ(page.layout()->entries().size(), 2U);
    EXPECT_EQ(page.report()->partitions[1].volume->file_system, "exFAT");
    EXPECT_EQ(page.report()->partitions[1].volume->serial, page.report()->partitions[0].volume->serial);
    EXPECT_FALSE(page.copied_partition().has_value());

    ASSERT_TRUE(page.erase_partition(copy.value(), EraseMode::signatures).ok());
    page.select_partition(copy.value());
    EXPECT_NE(page.partition_information(copy.value()).find("File system: Erased"), std::string::npos);
    ASSERT_TRUE(page.erase_drive(EraseMode::zeros).ok());
    EXPECT_FALSE(page.layout().has_value());
    EXPECT_NE(page.plan().operations().back().text.find("Secure erase the whole drive"), std::string::npos);
    ASSERT_TRUE(page.undo());
    ASSERT_TRUE(page.layout().has_value());
    page.start_apply();
    f.settle(page);
    ASSERT_TRUE(page.report().has_value());
    EXPECT_FALSE(page.report()->partitions[1].volume.has_value());
}

/// Checks the file system of the demo stick (read-only), repairs it, and refuses the repair in forensic mode and while
/// operations wait for Apply. The menu offers the repair only for FAT, exFAT, ext, HFS+ and NTFS.
TEST(PartitionPage, ChecksAndRepairsAFileSystem) {
    Fixture f;
    PartitionPage page(f.root, f.shell, f.posts.poster(), *f.source);
    page.choose_drive("demo-usb-1");
    page.start_report();
    f.settle(page);
    ASSERT_TRUE(page.report().has_value()) << page.notice_text();
    page.select_partition(1);
    EXPECT_TRUE(page.repairable(1));
    const auto items = page.partition_menu_items();
    const auto find = [&](const char* text) {
        return std::find_if(items.begin(), items.end(), [&](const auto& i) { return i.text == text; });
    };
    ASSERT_NE(find("Check file system"), items.end());
    ASSERT_NE(find("Repair file system..."), items.end());
    EXPECT_TRUE(find("Check file system")->enabled);
    EXPECT_TRUE(find("Repair file system...")->enabled);

    ASSERT_TRUE(page.start_check(1).ok());
    f.settle(page);
    EXPECT_NE(page.check_text().find("FAT32"), std::string::npos) << page.check_text();
    EXPECT_NE(page.notice_text().find("The file system has no problems"), std::string::npos) << page.notice_text();

    ASSERT_TRUE(page.start_repair(1).ok());
    f.settle(page);
    EXPECT_NE(page.check_text().find("Changes"), std::string::npos) << page.check_text();
    EXPECT_NE(page.notice_text().find("needed no repair"), std::string::npos) << page.notice_text();

    ASSERT_TRUE(page.remove_partition(1).ok());
    EXPECT_EQ(page.start_check(1).error().code, ErrorCode::conflict);
    EXPECT_EQ(page.start_repair(1).error().code, ErrorCode::conflict);
    page.clear_operations();

    ASSERT_TRUE(f.source->set_forensic_mode(true).ok());
    EXPECT_EQ(page.start_repair(1).error().code, ErrorCode::unsupported);
    page.select_partition(1);
    const auto locked = page.partition_menu_items();
    const auto repair =
        std::find_if(locked.begin(), locked.end(), [](const auto& i) { return i.text == "Repair file system..."; });
    ASSERT_NE(repair, locked.end());
    EXPECT_FALSE(repair->enabled);
    ASSERT_TRUE(page.start_check(1).ok());  // The check only reads.
    f.settle(page);
    EXPECT_NE(page.check_text().find("FAT32"), std::string::npos);
    ASSERT_TRUE(f.source->set_forensic_mode(false).ok());
}

/// Formats a partition as NTFS and repairs it: the page names the file system, offers the repair, and the new volume
/// needs no change.
TEST(PartitionPage, RepairsNtfs) {
    Fixture f;
    PartitionPage page(f.root, f.shell, f.posts.poster(), *f.source);
    page.choose_drive("demo-usb-1");
    page.start_report();
    f.settle(page);
    ASSERT_TRUE(page.new_table(fs::PartitionScheme::mbr).ok());
    const auto number = page.add_partition("ntfs", "16M");
    ASSERT_TRUE(number.ok()) << number.error().message;
    fs::FormatOptions options;
    options.kind = fs::VolumeKind::ntfs;
    ASSERT_TRUE(page.format_partition(number.value(), options).ok());
    page.start_apply();
    f.settle(page);
    ASSERT_TRUE(page.repairable(number.value())) << page.notice_text();
    ASSERT_TRUE(page.start_repair(number.value()).ok());
    f.settle(page);
    EXPECT_NE(page.check_text().find("NTFS"), std::string::npos) << page.check_text();
    EXPECT_NE(page.notice_text().find("needed no repair"), std::string::npos) << page.notice_text();
}

}  // namespace
}  // namespace dc::dub::app
