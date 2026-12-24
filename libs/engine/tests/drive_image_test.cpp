// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <gtest/gtest.h>

#include <deckcast/dub/drive_image.hpp>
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
    auto read = read_drive_device("/dev/a", {file, drive_image_format_of(file)});
    ASSERT_TRUE(read.ok()) << read.error().message;
    EXPECT_TRUE(read.value().verified);
    EXPECT_EQ(read_drive_device("/dev/c", {file, DriveImageFormat::raw}).error().code, ErrorCode::not_found);
    set_raw_drive_opener({});
}

}  // namespace
}  // namespace dc::dub
