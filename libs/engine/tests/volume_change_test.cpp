// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/dub/image_browse.hpp>
#include <deckcast/dub/volume_change.hpp>
#include <deckcast/fs/block_source.hpp>
#include <deckcast/fs/fat32.hpp>
#include <deckcast/fs/removable_drive.hpp>

#include <gtest/gtest.h>

#include <atomic>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

namespace dc::dub {
namespace {

/// The first sector of the partition of the test disk (1 MiB).
constexpr u32 kFirst = 2048;

/// Gives size bytes of a pattern that depends on seed.
std::vector<u8> pattern(usize size, u8 seed) {
    std::vector<u8> out(size);
    u32 x = 0x9E3779B9U ^ seed;
    for (auto& b : out) {
        x = x * 1664525U + 1013904223U;
        b = static_cast<u8>(x >> 24U);
    }
    return out;
}

/// Makes a disk of 64 MiB with an MBR and one empty FAT32 partition from sector 2048.
fs::MemoryDrive make_disk() {
    fs::MemoryDrive drive(64U << 20U);
    const u32 sectors = static_cast<u32>(drive.size() / 512) - kFirst;
    const fs::MbrPartition part{0x0C, false, kFirst, sectors};
    auto mbr = fs::make_mbr(std::span<const fs::MbrPartition>(&part, 1), fs::no_bios_boot_code(), 0x12345678);
    EXPECT_TRUE(mbr.ok());
    EXPECT_TRUE(drive.write(0, mbr.value()).ok());
    fs::Fat32Options options;
    options.hidden_sectors = kFirst;
    EXPECT_TRUE(fs::write_fat32(drive, u64{kFirst} * 512, u64{sectors} * 512, {}, options).ok());
    return drive;
}

/// Opens the browser on a copy of the bytes of a drive, as on a USB drive.
std::unique_ptr<ImageBrowser> browse(const fs::MemoryDrive& drive) {
    auto browser = open_disk_browser(std::make_unique<fs::MemorySource>(drive.bytes(), 512));
    EXPECT_TRUE(browser.ok()) << browser.error().message;
    return std::move(browser.value());
}

/// Gives the names of a folder of the browser.
std::vector<std::string> names(ImageBrowser& browser, const std::string& folder) {
    std::vector<std::string> out;
    auto listed = browser.list(folder);
    EXPECT_TRUE(listed.ok());
    for (const auto& e : listed.value()) {
        out.push_back(e.name);
    }
    return out;
}

/// Gives the data of a file of the browser.
std::vector<u8> read_back(ImageBrowser& browser, const std::string& path, usize size) {
    std::vector<u8> out(size);
    auto n = browser.read(path, 0, out);
    EXPECT_TRUE(n.ok());
    return out;
}

/// Writes bytes to a file of the computer.
void write_bytes(const std::filesystem::path& file, const std::vector<u8>& data) {
    std::ofstream out(file, std::ios::binary);
    out.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
}

/// A folder of the computer with a file and a folder tree for the copies.
class VolumeChangeTest : public ::testing::Test {
protected:
    /// Makes the source files.
    void SetUp() override {
        base_ = std::filesystem::temp_directory_path() / "dub_test_volume_change";
        std::filesystem::remove_all(base_);
        std::filesystem::create_directories(base_ / "Album" / "Disc 2");
        write_bytes(base_ / "song.flac", pattern(5U << 20U, 1));
        write_bytes(base_ / "Album" / "01.flac", pattern(70000, 2));
        write_bytes(base_ / "Album" / "Disc 2" / "01.flac", pattern(1234, 3));
        write_bytes(base_ / "Album" / "empty.txt", {});
    }
    /// Deletes the source files.
    void TearDown() override { std::filesystem::remove_all(base_); }

    std::filesystem::path base_;  ///< The folder of the source files.
};

/// Copies a file and a folder tree into a partition, then makes a folder, renames and deletes, and the browser reads
/// the result.
TEST_F(VolumeChangeTest, ChangesTheFilesOfAPartition) {
    auto drive = make_disk();
    auto browser = browse(drive);
    ASSERT_TRUE(browser->can_write());
    const u64 offset = browser->volume_offset();
    const u64 bytes = browser->volume_bytes();
    EXPECT_EQ(offset, u64{kFirst} * 512);
    EXPECT_EQ(bytes, drive.size() - offset);
    browser.reset();

    auto add = volume_add({base_ / "song.flac", base_ / "Album"}, "/");
    f64 last = 0;
    f64 previous = 0;
    bool ordered = true;
    add.progress = [&](f64 p) {
        ordered = ordered && p >= previous;
        previous = p;
        last = p;
    };
    auto added = apply_volume_change(drive, offset, bytes, add);
    ASSERT_TRUE(added.ok()) << added.error().message;
    EXPECT_EQ(added.value().file_system, "FAT32");
    EXPECT_EQ(added.value().files, 4U);
    EXPECT_EQ(added.value().folders, 2U);
    EXPECT_EQ(added.value().bytes, (5U << 20U) + 70000U + 1234U);
    EXPECT_DOUBLE_EQ(last, 1.0);
    EXPECT_TRUE(ordered);

    VolumeChange folder;
    folder.kind = VolumeChangeKind::make_folder;
    folder.paths = {"/New/Inner"};
    ASSERT_TRUE(apply_volume_change(drive, offset, bytes, folder).ok());
    VolumeChange rename;
    rename.kind = VolumeChangeKind::rename;
    rename.paths = {"/song.flac"};
    rename.new_name = "Song One.flac";
    ASSERT_TRUE(apply_volume_change(drive, offset, bytes, rename).ok());
    VolumeChange remove;
    remove.kind = VolumeChangeKind::remove;
    remove.paths = {"/Album/Disc 2"};
    auto removed = apply_volume_change(drive, offset, bytes, remove);
    ASSERT_TRUE(removed.ok());
    EXPECT_EQ(removed.value().files, 1U);

    browser = browse(drive);
    EXPECT_EQ(names(*browser, "/"), (std::vector<std::string>{"Album", "New", "Song One.flac"}));
    EXPECT_EQ(names(*browser, "/Album"), (std::vector<std::string>{"01.flac", "empty.txt"}));
    EXPECT_EQ(names(*browser, "/New"), std::vector<std::string>{"Inner"});
    EXPECT_EQ(read_back(*browser, "/Song One.flac", 5U << 20U), pattern(5U << 20U, 1));
    EXPECT_EQ(read_back(*browser, "/Album/01.flac", 70000), pattern(70000, 2));
}

/// A second add of the same file fails unless it replaces, and a cancel stops the copy.
TEST_F(VolumeChangeTest, RefusesAndCancels) {
    auto drive = make_disk();
    const u64 offset = u64{kFirst} * 512;
    const u64 bytes = drive.size() - offset;
    ASSERT_TRUE(apply_volume_change(drive, offset, bytes, volume_add({base_ / "Album"}, "/")).ok());
    auto again = apply_volume_change(drive, offset, bytes, volume_add({base_ / "Album"}, "/"));
    ASSERT_FALSE(again.ok());
    EXPECT_EQ(again.error().code, ErrorCode::conflict);
    EXPECT_TRUE(apply_volume_change(drive, offset, bytes, volume_add({base_ / "Album"}, "/", true)).ok());

    std::atomic<bool> cancel{true};
    auto add = volume_add({base_ / "song.flac"}, "/");
    add.cancel = &cancel;
    auto stopped = apply_volume_change(drive, offset, bytes, add);
    ASSERT_FALSE(stopped.ok());
    EXPECT_EQ(stopped.error().code, ErrorCode::conflict);

    auto missing = apply_volume_change(drive, offset, bytes, volume_add({base_ / "nothing.bin"}, "/"));
    ASSERT_FALSE(missing.ok());
    EXPECT_EQ(missing.error().code, ErrorCode::not_found);
    VolumeChange empty;
    empty.kind = VolumeChangeKind::rename;
    EXPECT_EQ(apply_volume_change(drive, offset, bytes, empty).error().code, ErrorCode::invalid_argument);

    auto browser = browse(drive);
    EXPECT_EQ(names(*browser, "/"), std::vector<std::string>{"Album"});
}

}  // namespace
}  // namespace dc::dub
