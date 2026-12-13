// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <gtest/gtest.h>

#include <deckcast/base/types.hpp>
#include <deckcast/cd/crc.hpp>
#include <deckcast/fs/removable_drive.hpp>

#include <atomic>
#include <fstream>
#include <string>
#include <vector>

#include "deckcast/dub/usb_write.hpp"
#include "test_dir.hpp"

namespace dc::dub {
namespace {

/// A drive in memory that changes one byte of each write at an offset, as a bad flash drive does.
class FlakyDrive final : public fs::RawDrive {
public:
    /// Makes a drive of a size that changes the byte at bad_offset.
    FlakyDrive(u64 size, u64 bad_offset) : inner_(size), bad_offset_(bad_offset) {}
    /// Gives the size.
    [[nodiscard]] u64 size() const noexcept override { return inner_.size(); }
    /// Gives the sector size.
    [[nodiscard]] u32 sector_size() const noexcept override { return inner_.sector_size(); }
    /// Writes, then changes the bad byte when the write has it.
    Result<void> write(u64 offset, std::span<const u8> data) override {
        auto written = inner_.write(offset, data);
        if (written.ok() && bad_offset_ >= offset && bad_offset_ < offset + data.size()) {
            inner_.bytes()[bad_offset_] ^= 0xFF;
        }
        return written;
    }
    /// Reads.
    Result<void> read(u64 offset, std::span<u8> data) override { return inner_.read(offset, data); }
    /// Flushes.
    Result<void> flush() override { return inner_.flush(); }

private:
    fs::MemoryDrive inner_;
    u64 bad_offset_;
};

/// Writes an image of bytes bytes with a pattern and gives its bytes.
std::vector<u8> make_image(const std::filesystem::path& file, usize bytes) {
    std::vector<u8> data(bytes);
    for (usize i = 0; i < bytes; ++i) {
        data[i] = static_cast<u8>(i * 7 + i / 4096);
    }
    std::ofstream(file, std::ios::binary).write(reinterpret_cast<const char*>(data.data()),
                                                static_cast<std::streamsize>(data.size()));
    return data;
}

/// Writes an image that is not whole sectors to two drives (512 and 4096-byte sectors), verifies both,
/// and checks the bytes, the zeros after the image and the MD5 values.
TEST(UsbWrite, WritesAndVerifiesTwoDrives) {
    test::TestDir dir;
    const auto image = dir.path() / "stick.img";
    const auto bytes = make_image(image, (5U << 20U) + 100);
    fs::MemoryDrive one(8U << 20U, 512, 0xEE);
    fs::MemoryDrive two(8U << 20U, 4096, 0xEE);
    f64 last = 0.0;
    auto result = write_usb_image(image, {{"/dev/sdb", &one}, {"/dev/sdc", &two}}, {}, [&](f64 p) {
        EXPECT_GE(p, last);
        last = p;
    });
    ASSERT_TRUE(result.ok()) << result.error().message;
    EXPECT_TRUE(result.value().ok());
    EXPECT_DOUBLE_EQ(last, 1.0);
    cd::Md5 md5;
    md5.update(bytes);
    const std::string expected = md5.finish_hex();
    EXPECT_EQ(result.value().image_md5, expected);
    ASSERT_EQ(result.value().drives.size(), 2U);
    for (const auto* drive : {&one, &two}) {
        EXPECT_TRUE(std::equal(bytes.begin(), bytes.end(), drive->bytes().begin()));
        EXPECT_EQ(drive->bytes()[bytes.size()], 0);  // The zeros to the end of the last sector.
        EXPECT_EQ(drive->bytes().back(), 0xEE);     // The rest of the drive is not written.
        EXPECT_EQ(drive->flushes(), 1);
    }
    EXPECT_EQ(result.value().drives[0].written, (5U << 20U) + 512U);
    EXPECT_EQ(result.value().drives[1].written, (5U << 20U) + 4096U);
    EXPECT_EQ(result.value().drives[1].drive_md5, expected);
    EXPECT_EQ(describe_usb_drive(result.value().drives[0], true), "/dev/sdb: written and verified, MD5 " + expected);
}

/// Finds a drive that changes a byte, notes a drive that cannot be read back, and keeps the good drive.
TEST(UsbWrite, FindsBadDrives) {
    test::TestDir dir;
    const auto image = dir.path() / "stick.img";
    (void)make_image(image, 1U << 20U);
    FlakyDrive flaky(2U << 20U, 300000);
    fs::MemoryDrive unreadable(2U << 20U);
    unreadable.fail_reads_of(10);
    fs::MemoryDrive good(2U << 20U);
    auto result = write_usb_image(image, {{"a", &flaky}, {"b", &unreadable}, {"c", &good}});
    ASSERT_TRUE(result.ok()) << result.error().message;
    EXPECT_FALSE(result.value().ok());
    EXPECT_EQ(result.value().drives[0].first_difference, 300000);
    EXPECT_EQ(describe_usb_drive(result.value().drives[0], true),
              "a: written, but the verify found a difference at byte 300000");
    EXPECT_FALSE(result.value().drives[1].error.empty());
    EXPECT_EQ(describe_usb_drive(result.value().drives[1], true).rfind("b: failed: Verify:", 0), 0U);
    EXPECT_TRUE(result.value().drives[2].ok());

    // Without the verification, the changed byte is not found.
    FlakyDrive again(2U << 20U, 300000);
    auto unverified = write_usb_image(image, {{"a", &again}}, UsbWriteSettings{false});
    ASSERT_TRUE(unverified.ok());
    EXPECT_TRUE(unverified.value().ok());
    EXPECT_FALSE(unverified.value().drives[0].verified);
}

/// Refuses no drives, an empty image, a missing image and a drive that is too small, and stops at a cancel.
TEST(UsbWrite, Refusals) {
    test::TestDir dir;
    const auto image = dir.path() / "stick.img";
    (void)make_image(image, 1U << 20U);
    fs::MemoryDrive small(512U << 10U);
    fs::MemoryDrive large(2U << 20U);
    EXPECT_EQ(write_usb_image(image, {}).error().code, ErrorCode::invalid_argument);
    EXPECT_EQ(write_usb_image(image, {{"small", &small}}).error().code, ErrorCode::invalid_argument);
    EXPECT_EQ(write_usb_image(dir.path() / "none.img", {{"large", &large}}).error().code, ErrorCode::not_found);
    std::ofstream(dir.path() / "empty.img").close();
    EXPECT_EQ(write_usb_image(dir.path() / "empty.img", {{"large", &large}}).error().code,
              ErrorCode::invalid_argument);
    std::atomic<bool> cancel{true};
    EXPECT_EQ(write_usb_image(image, {{"large", &large}}, {}, {}, &cancel).error().code, ErrorCode::conflict);
    EXPECT_FALSE(write_usb_devices(image, {"/dev/not-a-drive"}).ok());
}

/// Describes a removable drive with its bus, size and volumes.
TEST(UsbWrite, DescribesDrives) {
    fs::RemovableDrive drive;
    drive.device = "/dev/sdb";
    drive.model = "SanDisk Ultra";
    drive.bus = fs::DriveBus::usb;
    drive.size = 32'000'000'000ULL;
    drive.volumes = {"/media/x"};
    EXPECT_EQ(describe_removable_drive(drive), "/dev/sdb: SanDisk Ultra, USB, 32.0 GB (mounted at /media/x)");
}

}  // namespace
}  // namespace dc::dub
