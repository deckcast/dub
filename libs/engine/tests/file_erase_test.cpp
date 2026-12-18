// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/dub/file_erase.hpp>
#include <deckcast/dub/image_browse.hpp>
#include <deckcast/fs/block_source.hpp>
#include <deckcast/fs/fat32.hpp>
#include <deckcast/fs/removable_drive.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace dc::dub {
namespace {

/// The first sector of the partition of the test disk (1 MiB).
constexpr u32 kFirst = 2048;

/// Gives size bytes of a pattern that depends on seed and does not repeat (a linear congruential generator), so that
/// the data of one file is not in another.
std::vector<u8> pattern(usize size, u8 seed) {
    std::vector<u8> out(size);
    u32 x = 0x9E3779B9U ^ seed;
    for (auto& b : out) {
        x = x * 1664525U + 1013904223U;
        b = static_cast<u8>(x >> 24U);
    }
    return out;
}

/// The files of the test disk.
const std::map<std::string, std::vector<u8>>& test_files() {
    static const std::map<std::string, std::vector<u8>> files{
        {"keep.bin", pattern(40000, 1)},
        {"secret.txt", pattern(3000, 2)},
        {"Private/photo.jpg", pattern(200000, 3)},
        {"Private/notes.txt", pattern(700, 4)},
    };
    return files;
}

/// Makes a disk of 64 MiB with an MBR and one FAT32 partition from sector 2048 with the test files.
fs::MemoryDrive make_disk() {
    fs::MemoryDrive drive(64U << 20U);
    const u32 sectors = static_cast<u32>(drive.size() / 512) - kFirst;
    const fs::MbrPartition part{0x0C, false, kFirst, sectors};
    auto mbr = fs::make_mbr(std::span<const fs::MbrPartition>(&part, 1), fs::no_bios_boot_code(), 0x12345678);
    EXPECT_TRUE(mbr.ok());
    EXPECT_TRUE(drive.write(0, mbr.value()).ok());
    std::vector<fs::FatNode> nodes;
    for (const auto& [path, data] : test_files()) {
        fs::FatNode n;
        n.path = path;
        n.size = data.size();
        const auto* d = &data;
        n.read = [d](u64 offset, std::span<u8> out) {
            std::copy_n(d->begin() + static_cast<std::ptrdiff_t>(offset), out.size(), out.begin());
            return Result<void>{};
        };
        nodes.push_back(std::move(n));
    }
    fs::Fat32Options options;
    options.hidden_sectors = kFirst;
    EXPECT_TRUE(fs::write_fat32(drive, u64{kFirst} * 512, u64{sectors} * 512, nodes, options).ok());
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
std::vector<u8> read_file(ImageBrowser& browser, const std::string& path, u64 size) {
    std::vector<u8> out(static_cast<usize>(size));
    auto n = browser.read(path, 0, out);
    EXPECT_TRUE(n.ok());
    return out;
}

/// Tells if the bytes of the drive have a run of data anywhere (the data of a file that should be gone).
bool has_bytes(const fs::MemoryDrive& drive, const std::vector<u8>& data) {
    const auto& b = drive.bytes();
    return std::search(b.begin(), b.end(), data.begin(), data.begin() + 512) != b.end();
}

/// Rounds byte ranges out to sectors and joins them.
TEST(FileErase, RoundsRangesToSectors) {
    const auto runs = sectors_of({{100, 10}, {512, 1}, {5000, 2000}, {9000, 0}, {1U << 20U, 4096}}, 512, 2050);
    ASSERT_EQ(runs.size(), 3U);
    EXPECT_EQ(runs[0].first, 0U);
    EXPECT_EQ(runs[0].sectors, 2U);
    EXPECT_EQ(runs[1].first, 9U);
    EXPECT_EQ(runs[1].sectors, 5U);
    EXPECT_EQ(runs[2].first, 2048U);
    EXPECT_EQ(runs[2].sectors, 2U);  // Cut at the end of the drive.
}

/// Erases a file and a folder of a FAT32 partition: they are gone, their data is nowhere on the disk, the other file
/// stays, and the free space grows.
TEST(FileErase, ErasesFilesOfAPartition) {
    auto drive = make_disk();
    auto browser = browse(drive);
    ASSERT_TRUE(browser->can_erase());
    EXPECT_EQ(browser->volume_offset(), u64{kFirst} * 512);
    auto free_before = browser->plan_free_space_erase();
    ASSERT_TRUE(free_before.ok());
    auto plan = browser->plan_erase({"/secret.txt", "/Private"});
    ASSERT_TRUE(plan.ok()) << plan.error().message;
    EXPECT_EQ(plan.value().files, 3U);
    EXPECT_EQ(plan.value().folders, 1U);
    EXPECT_GE(plan.value().data.front().block, u64{kFirst} * 512);
    browser.reset();
    std::atomic<bool> cancel{false};
    f64 last = 0;
    auto report = write_erase_plan(drive, plan.value(), EraseMode::random, [&](f64 p) { last = p; }, &cancel);
    ASSERT_TRUE(report.ok()) << report.error().message;
    EXPECT_DOUBLE_EQ(last, 1.0);
    EXPECT_TRUE(report.value().removed);
    EXPECT_GE(report.value().overwritten, 3000U + 200000U + 700U);
    EXPECT_FALSE(has_bytes(drive, test_files().at("secret.txt")));
    EXPECT_FALSE(has_bytes(drive, test_files().at("Private/photo.jpg")));

    browser = browse(drive);
    EXPECT_EQ(names(*browser, "/"), std::vector<std::string>{"keep.bin"});
    EXPECT_EQ(read_file(*browser, "/keep.bin", 40000), test_files().at("keep.bin"));
    auto free_after = browser->plan_free_space_erase();
    ASSERT_TRUE(free_after.ok());
    u64 before = 0;
    u64 after = 0;
    for (const auto& r : free_before.value().data) {
        before += r.length;
    }
    for (const auto& r : free_after.value().data) {
        after += r.length;
    }
    EXPECT_GE(after - before, 3000U + 200000U + 700U);
}

/// Writes over deleted files: the deleted-file scan finds a file whose entry was deleted, and its data goes; the
/// clusters that a live file uses are never in the plan.
TEST(FileErase, WritesOverDeletedFiles) {
    auto drive = make_disk();
    // Delete secret.txt as a system does: E5h over the first byte of its records, and its FAT entries to 0.
    {
        auto browser = browse(drive);
        auto plan = browser->plan_erase({"/secret.txt"});
        ASSERT_TRUE(plan.ok());
        for (const auto& p : plan.value().remove) {
            if (p.bytes.size() == 32) {
                drive.bytes()[p.offset] = 0xE5;
            } else {
                std::copy(p.bytes.begin(), p.bytes.end(),
                          drive.bytes().begin() + static_cast<std::ptrdiff_t>(p.offset));
            }
        }
    }
    ASSERT_TRUE(has_bytes(drive, test_files().at("secret.txt")));
    auto browser = browse(drive);
    auto scan = browser->find_recoverable(RecoverScan{});
    ASSERT_TRUE(scan.ok()) << scan.error().message;
    std::vector<usize> deleted;
    for (usize i = 0; i < scan.value().entries.size(); ++i) {
        deleted.push_back(i);
    }
    ASSERT_FALSE(deleted.empty());
    auto plan = browser->plan_recovered_erase(deleted);
    ASSERT_TRUE(plan.ok()) << plan.error().message;
    EXPECT_TRUE(plan.value().remove.empty());
    browser.reset();
    auto report = write_erase_plan(drive, plan.value(), EraseMode::zeros);
    ASSERT_TRUE(report.ok()) << report.error().message;
    EXPECT_FALSE(has_bytes(drive, test_files().at("secret.txt")));
    browser = browse(drive);
    EXPECT_EQ(read_file(*browser, "/keep.bin", 40000), test_files().at("keep.bin"));
    EXPECT_EQ(read_file(*browser, "/Private/photo.jpg", 200000), test_files().at("Private/photo.jpg"));
}

/// The plan of the free space covers no live file, and a drive that is too small refuses the patches.
TEST(FileErase, WritesOverFreeSpaceAndChecksTheDrive) {
    auto drive = make_disk();
    auto browser = browse(drive);
    auto plan = browser->plan_free_space_erase();
    ASSERT_TRUE(plan.ok());
    EXPECT_TRUE(plan.value().remove.empty());
    browser.reset();
    ASSERT_TRUE(write_erase_plan(drive, plan.value(), EraseMode::zeros).ok());
    browser = browse(drive);
    for (const auto& [path, data] : test_files()) {
        EXPECT_EQ(read_file(*browser, "/" + path, data.size()), data) << path;
    }
    fs::ErasePlan bad;
    bad.remove.push_back({drive.size() - 4, std::vector<u8>(8, 0)});
    EXPECT_EQ(write_erase_plan(drive, bad, EraseMode::zeros).error().code, ErrorCode::invalid_argument);
    std::atomic<bool> cancel{true};
    EXPECT_EQ(write_erase_plan(drive, plan.value(), EraseMode::random, {}, &cancel).error().code, ErrorCode::conflict);
}

/// Deleted files can be written over only after a scan of the open volume.
TEST(FileErase, NeedsAScanForDeletedFiles) {
    auto drive = make_disk();
    auto browser = browse(drive);
    ASSERT_TRUE(browser->can_erase());
    EXPECT_EQ(browser->plan_recovered_erase({0}).error().code, ErrorCode::unsupported);
}

}  // namespace
}  // namespace dc::dub
