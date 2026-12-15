// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <gtest/gtest.h>

#include <deckcast/dub/drive_image.hpp>
#include <deckcast/dub/usb_write.hpp>
#include <deckcast/fs/removable_drive.hpp>

#include <atomic>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include "test_dir.hpp"

namespace dc::dub {
namespace {

/// Makes a drive in memory of 6 MiB with a pattern in the first 2 MiB and in the last sector (the rest is zeros).
std::unique_ptr<fs::MemoryDrive> pattern_drive() {
    auto drive = std::make_unique<fs::MemoryDrive>(u64{6} << 20U);
    auto& b = drive->bytes();
    for (usize i = 0; i < (usize{2} << 20U); ++i) {
        b[i] = static_cast<u8>(i * 7 + (i >> 12));
    }
    for (usize i = b.size() - 512; i < b.size(); ++i) {
        b[i] = 0xA5;
    }
    return drive;
}

/// Gives the names and the formats of the reads.
TEST(DriveImage, KnowsTheFormats) {
    EXPECT_EQ(drive_image_format_of("stick.IMG"), DriveImageFormat::raw);
    EXPECT_EQ(drive_image_format_of("stick.vhd"), DriveImageFormat::vhd_dynamic);
    EXPECT_EQ(drive_image_format_of("stick.VHDX"), DriveImageFormat::vhdx);
    EXPECT_EQ(drive_image_format_of("stick.qcow2"), DriveImageFormat::qcow2);
    EXPECT_EQ(parse_drive_image_format("VHD").value(), DriveImageFormat::vhd_dynamic);
    EXPECT_EQ(parse_drive_image_format("vhd-fixed").value(), DriveImageFormat::vhd_fixed);
    EXPECT_STREQ(drive_image_format_name(DriveImageFormat::vmdk), "vmdk");
    EXPECT_EQ(parse_drive_image_format("iso").error().code, ErrorCode::invalid_argument);
}

/// Reads a drive into each format, verifies the file, and writes each file to a new drive (as Burn › USB drive does)
/// and to a drive of the same size.
TEST(DriveImage, ReadsAndRestoresEachFormat) {
    test::TestDir dir;
    auto drive = pattern_drive();
    for (const auto format :
         {DriveImageFormat::raw, DriveImageFormat::vhd_fixed, DriveImageFormat::vhd_dynamic, DriveImageFormat::vhdx,
          DriveImageFormat::vmdk, DriveImageFormat::vdi, DriveImageFormat::qcow2}) {
        const std::string name = drive_image_format_name(format);
        const auto file = dir.path() / ("stick-" + name + ".img");
        f64 last = 0;
        auto read = read_drive_image(*drive, file, format, true,
                                     /// Keeps the last progress value.
                                     [&last](f64 v) { last = v; });
        ASSERT_TRUE(read.ok()) << name << ": " << read.error().message;
        EXPECT_TRUE(read.value().verified) << name;
        EXPECT_EQ(read.value().bytes, drive->size());
        EXPECT_EQ(read.value().drive_md5, read.value().image_md5);
        EXPECT_EQ(last, 1.0);
        EXPECT_FALSE(std::filesystem::exists(dir.path() / ("stick-" + name + ".img.part")));

        auto facts = inspect_usb_image(file);
        ASSERT_TRUE(facts.ok()) << name;
        EXPECT_EQ(facts.value().virtual_disk.empty(), format == DriveImageFormat::raw) << name;
        EXPECT_EQ(facts.value().suggested_mode(), UsbWriteMode::as_is);
        fs::MemoryDrive large(u64{8} << 20U, 512, 0x55);
        fs::MemoryDrive same(drive->size(), 512, 0x55);
        auto written = write_usb_image(file, {{"large", &large}, {"same", &same}});
        ASSERT_TRUE(written.ok()) << name << ": " << written.error().message;
        EXPECT_TRUE(written.value().ok()) << name;
        EXPECT_EQ(written.value().image_md5, read.value().drive_md5) << name;
        EXPECT_TRUE(std::equal(drive->bytes().begin(), drive->bytes().end(), large.bytes().begin())) << name;
        EXPECT_EQ(same.bytes(), drive->bytes()) << name;
    }
}

/// Refuses a virtual disk that is larger than the drive, and stops when cancel is set.
TEST(DriveImage, RefusesAndStops) {
    test::TestDir dir;
    auto drive = pattern_drive();
    const auto file = dir.path() / "stick.img";
    const auto vhd = dir.path() / "stick.vhd";
    ASSERT_TRUE(read_drive_image(*drive, file, DriveImageFormat::raw, false).ok());
    ASSERT_TRUE(read_drive_image(*drive, vhd, DriveImageFormat::vhd_dynamic, false).ok());
    fs::MemoryDrive small(u64{1} << 20U);
    EXPECT_EQ(write_usb_image(vhd, {{"small", &small}}).error().code, ErrorCode::invalid_argument);
    std::atomic<bool> stop{true};
    EXPECT_EQ(read_drive_image(*drive, dir.path() / "b.img", DriveImageFormat::raw, false, {}, &stop).error().code,
              ErrorCode::conflict);
    EXPECT_FALSE(std::filesystem::exists(dir.path() / "b.img"));
}

/// Opens a device with the opener of the tests.
TEST(DriveImage, UsesTheOpener) {
    test::TestDir dir;
    auto source = pattern_drive();
    set_raw_drive_opener(
        /// Gives a copy of the pattern drive for "/dev/a" and not_found else.
        [&source](const std::string& device) -> Result<std::unique_ptr<fs::RawDrive>> {
            if (device == "/dev/a") {
                auto copy = std::make_unique<fs::MemoryDrive>(source->size());
                copy->bytes() = source->bytes();
                return std::unique_ptr<fs::RawDrive>(std::move(copy));
            }
            return fail(ErrorCode::not_found, "No drive " + device);
        });
    const auto file = dir.path() / "a.vhd";
    auto read = read_drive_device("/dev/a", file, drive_image_format_of(file));
    ASSERT_TRUE(read.ok()) << read.error().message;
    EXPECT_TRUE(read.value().verified);
    EXPECT_EQ(read_drive_device("/dev/c", file, DriveImageFormat::raw).error().code, ErrorCode::not_found);
    set_raw_drive_opener({});
}

}  // namespace
}  // namespace dc::dub
