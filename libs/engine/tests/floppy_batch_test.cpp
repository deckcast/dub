// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <gtest/gtest.h>

#include <deckcast/dub/drive_image.hpp>
#include <deckcast/dub/floppy_batch.hpp>
#include <deckcast/dub/floppy_image.hpp>

#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include "test_dir.hpp"

namespace dc::dub {
namespace {

/// A drive whose bytes are the disk that the test put in it. No disk gives not_found at the open.
class DiskDrive final : public fs::RawDrive {
public:
    /// Keeps the disk.
    explicit DiskDrive(std::shared_ptr<std::vector<u8>> disk) : disk_(std::move(disk)) {}
    /// Gives the size.
    [[nodiscard]] u64 size() const noexcept override { return disk_->size(); }
    /// Gives 512.
    [[nodiscard]] u32 sector_size() const noexcept override { return 512; }
    /// Copies bytes out of the disk.
    Result<void> read(u64 offset, std::span<u8> data) override {
        std::copy_n(disk_->begin() + static_cast<std::ptrdiff_t>(offset), static_cast<std::ptrdiff_t>(data.size()),
                    data.begin());
        return {};
    }
    /// Refuses writes.
    Result<void> write(u64 /*offset*/, std::span<const u8> /*data*/) override {
        return fail(ErrorCode::io, "The disk is write protected");
    }
    /// Does nothing.
    Result<void> flush() override { return {}; }

private:
    std::shared_ptr<std::vector<u8>> disk_;  ///< The bytes of the disk.
};

/// Gives the bytes of a new 720 KB FAT image with a label.
std::vector<u8> fat_disk(const char* label) {
    auto image = FloppyImage::create("720 KB", {label, 0x10, "MSDOS5.0"});
    EXPECT_TRUE(image.ok());
    return image.value().bytes();
}

/// Makes the names from patterns with digits, labels and no digits.
TEST(FloppyBatch, MakesNames) {
    EXPECT_EQ(batch_image_name("disk###.img", 7, ""), std::filesystem::path("disk007.img"));
    EXPECT_EQ(batch_image_name("disk#.img", 1234, ""), std::filesystem::path("disk1234.img"));
    EXPECT_EQ(batch_image_name("out/{label}-##.msa", 3, "GAME: 1/2"), std::filesystem::path("out/GAME_ 1_2-03.msa"));
    EXPECT_EQ(batch_image_name("{label}_#.img", 2, ""), std::filesystem::path("NO_NAME_2.img"));
    EXPECT_EQ(batch_image_name("backup/disk.img", 5, ""), std::filesystem::path("backup/disk-5.img"));
}

/// Reads three disks into files: a missing disk is asked again, a disk that is not FAT is saved as its sectors, and a
/// file that is there already is not replaced.
TEST(FloppyBatch, ReadsManyDisks) {
    test::TestDir dir;
    std::vector<std::shared_ptr<std::vector<u8>>> disks{std::make_shared<std::vector<u8>>(fat_disk("ONE")), nullptr,
                                                        std::make_shared<std::vector<u8>>(fat_disk("TWO")),
                                                        std::make_shared<std::vector<u8>>(737280, 0x5A)};
    usize next_disk = 0;
    std::shared_ptr<std::vector<u8>> in_drive;
    set_raw_drive_opener(
        /// Gives the disk that is in the drive, or not_found.
        [&in_drive](const std::string& /*device*/) -> Result<std::unique_ptr<fs::RawDrive>> {
            if (!in_drive) {
                return fail(ErrorCode::not_found, "No disk in the drive");
            }
            return std::unique_ptr<fs::RawDrive>(std::make_unique<DiskDrive>(in_drive));
        });
    FloppyBatchSettings settings;
    settings.drive.device = "/dev/fd0";
    settings.pattern = dir.path() / "disk##-{label}.img";
    std::vector<u32> asked;
    std::vector<std::string> told;
    auto batch = run_floppy_batch(
        settings,
        /// Puts the next disk in the drive, until there are no more.
        [&](u32 number) {
            asked.push_back(number);
            if (next_disk == disks.size()) {
                return false;
            }
            in_drive = disks[next_disk++];
            return true;
        },
        /// Keeps the line of each disk.
        [&told](const FloppyBatchDisk& d) { told.push_back(describe_batch_disk(d)); });
    ASSERT_TRUE(batch.ok()) << batch.error().message;
    EXPECT_EQ(asked, (std::vector<u32>{1, 2, 2, 3, 4}));
    ASSERT_EQ(batch.value().size(), 4U);
    EXPECT_EQ(batch.value()[0].file, dir.path() / "disk01-ONE.img");
    EXPECT_EQ(batch.value()[0].label, "ONE");
    EXPECT_TRUE(batch.value()[0].ok());
    EXPECT_EQ(batch.value()[1].error, "No disk in the drive");
    EXPECT_EQ(batch.value()[2].file, dir.path() / "disk02-TWO.img");
    EXPECT_EQ(batch.value()[3].file, dir.path() / "disk03-NO_NAME.img");
    EXPECT_EQ(test::read_file(dir.path() / "disk03-NO_NAME.img"), std::vector<u8>(737280, 0x5A));
    EXPECT_EQ(test::read_file(dir.path() / "disk02-TWO.img"), *disks[2]);
    ASSERT_EQ(told.size(), 4U);
    EXPECT_EQ(told[1], "Disk 2: not saved: No disk in the drive");

    // A second batch of one disk does not replace the file of disk 1.
    next_disk = 0;
    asked.clear();
    settings.count = 1;
    disks.resize(1);
    auto again = run_floppy_batch(settings,
                                  /// Puts the first disk in the drive once.
                                  [&](u32 number) {
                                      asked.push_back(number);
                                      if (next_disk == disks.size()) {
                                          return false;
                                      }
                                      in_drive = disks[next_disk++];
                                      return true;
                                  });
    ASSERT_TRUE(again.ok());
    ASSERT_EQ(again.value().size(), 1U);
    EXPECT_NE(again.value()[0].error.find("is there already"), std::string::npos);
    settings.pattern.clear();
    EXPECT_EQ(run_floppy_batch(settings, {}).error().code, ErrorCode::invalid_argument);
    set_raw_drive_opener({});
}

}  // namespace
}  // namespace dc::dub
