// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/base/types.hpp>
#include <deckcast/fs/file_drive.hpp>

#include <gtest/gtest.h>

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

/// Reads the demo stick: one FAT32 partition with the label DEMO STICK, and the free space after it is not shown.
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
    EXPECT_EQ(cell(page, 0, 0), "1");
    EXPECT_EQ(cell(page, 0, 4), "FAT32");
    EXPECT_EQ(cell(page, 0, 5), "DEMO STICK");
    EXPECT_FALSE(page.changed());

    const auto text = f.dir.path() / "report.txt";
    const auto json = f.dir.path() / "report.json";
    ASSERT_TRUE(page.export_report(text, false).ok());
    ASSERT_TRUE(page.export_report(json, true).ok());
    std::ifstream in(json);
    const std::string body((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    EXPECT_NE(body.find("\"scheme\""), std::string::npos) << body.substr(0, 200);
}

/// Makes a GPT on the empty demo card with two partitions, writes it, then formats the second as exFAT.
TEST(PartitionPage, PartitionsAndFormatsTheDemoCard) {
    Fixture f;
    PartitionPage page(f.root, f.shell, f.posts.poster(), *f.source);
    page.choose_drive("demo-usb-2");
    EXPECT_EQ(page.add_partition("fat32", "").error().code, ErrorCode::conflict);
    page.start_report();
    f.settle(page);
    ASSERT_TRUE(page.report().has_value()) << page.notice_text();
    EXPECT_FALSE(page.layout().has_value());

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

    page.start_write();
    f.settle(page);
    EXPECT_NE(page.notice_text().find("Partition table written"), std::string::npos) << page.notice_text();
    EXPECT_FALSE(page.changed());
    ASSERT_TRUE(page.layout().has_value());
    EXPECT_EQ(page.layout()->scheme(), fs::PartitionScheme::gpt);
    EXPECT_EQ(page.layout()->entries().size(), 2U);

    fs::FormatOptions options;
    options.kind = fs::VolumeKind::exfat;
    options.label = "CARD";
    page.start_format(second.value(), options);
    f.settle(page);
    EXPECT_NE(page.notice_text().find("formatted as exFAT"), std::string::npos) << page.notice_text();
    bool found = false;
    for (usize r = 0; r < page.partitions_model().row_count(); ++r) {
        found = found || cell(page, r, 4) == "exFAT";
    }
    EXPECT_TRUE(found);

    // Delete the first partition and undo it.
    ASSERT_TRUE(page.remove_partition(first.value()).ok());
    EXPECT_EQ(page.layout()->entries().size(), 1U);
    page.discard_changes();
    EXPECT_EQ(page.layout()->entries().size(), 2U);
    EXPECT_FALSE(page.changed());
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

}  // namespace
}  // namespace dc::dub::app
