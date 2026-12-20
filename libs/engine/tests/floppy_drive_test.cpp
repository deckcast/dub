// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <gtest/gtest.h>

#include <deckcast/base/types.hpp>
#include <deckcast/dub/drive_image.hpp>
#include <deckcast/dub/floppy_drive.hpp>
#include <deckcast/dub/floppy_image.hpp>
#include <deckcast/dub/image_browse.hpp>
#include <deckcast/fs/amiga.hpp>

#include <algorithm>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include "greaseweazle_emulator.hpp"
#include "test_dir.hpp"

namespace dc::dub {
namespace {

/// Puts an emulated board in place of the real ones for one test, and takes it away at the end.
class EmulatedBoard {
public:
    /// Lets the opener open the board on any port.
    EmulatedBoard() {
        set_greaseweazle_opener([this](const std::string&) {
            return fs::Greaseweazle::open(std::make_unique<fs::test::GwEmulatorPort>(state));
        });
    }
    EmulatedBoard(const EmulatedBoard&) = delete;
    EmulatedBoard& operator=(const EmulatedBoard&) = delete;

    /// Sets the default opener again.
    ~EmulatedBoard() { set_greaseweazle_opener({}); }

    /// Puts the tracks of an image on the disk of the board.
    void insert(const std::vector<u8>& image) {
        const auto* format = fs::find_floppy_format(u64{image.size()});
        ASSERT_NE(format, nullptr);
        fs::test::load_gw_disk(state, fs::track_geometry(*format).value(), image);
    }

    fs::test::GwEmulatorState state;  ///< The board and its disk.
};

/// Makes a formatted image of a format with a file in it.
std::vector<u8> formatted(std::string_view format) {
    auto image = FloppyImage::create(format, {"DRIVE", 0x1234, "MSDOS5.0"});
    EXPECT_TRUE(image.ok());
    return image.value().bytes();
}

/// Reads a 720 KB disk without a format: the boot sector gives the format.
TEST(FloppyDrive, ReadsADiskAndFindsTheFormat) {
    EmulatedBoard board;
    const auto image = formatted("720 KB");
    board.insert(image);
    u32 sides = 0;
    auto read = read_floppy_drive({},  /// Counts the track sides.
                                  [&sides](u32, u32) { ++sides; });
    ASSERT_TRUE(read.ok()) << read.error().message;
    ASSERT_NE(read.value().format, nullptr);
    EXPECT_EQ(read.value().format->name, "720 KB");
    EXPECT_EQ(read.value().report.image, image);
    EXPECT_TRUE(read.value().report.bad.empty());
    EXPECT_EQ(sides, 160U);
    EXPECT_FALSE(board.state.motor);

    auto opened = FloppyImage::from_sectors(read.value().report.image, "disk.ima");
    ASSERT_TRUE(opened.ok());
    EXPECT_EQ(opened.value().label(), "DRIVE");
    EXPECT_TRUE(opened.value().changed());
}

/// Finds the format from the sectors of the track when the boot sector has no BIOS parameter block.
TEST(FloppyDrive, FindsTheFormatWithoutABootSector) {
    EmulatedBoard board;
    board.insert(std::vector<u8>(1474560, 0xF6));
    auto gw = fs::Greaseweazle::open(std::make_unique<fs::test::GwEmulatorPort>(board.state));
    ASSERT_TRUE(gw.ok());
    auto found = detect_floppy_format(gw.value(), {});
    ASSERT_TRUE(found.ok()) << found.error().message;
    EXPECT_EQ(found.value()->sectors_per_track, 18);
    EXPECT_EQ(found.value()->heads, 2);

    fs::test::GwEmulatorState blank;
    auto empty = fs::Greaseweazle::open(std::make_unique<fs::test::GwEmulatorPort>(blank));
    ASSERT_TRUE(empty.ok());
    EXPECT_EQ(detect_floppy_format(empty.value(), {}).error().code, ErrorCode::not_found);
}

/// Writes a 1.44 MB image with verify and reads it back with the format given.
TEST(FloppyDrive, WritesAnImage) {
    EmulatedBoard board;
    const auto image = formatted("1.44 MB");
    auto written = write_floppy_drive({}, image);
    ASSERT_TRUE(written.ok()) << written.error().message;
    EXPECT_TRUE(written.value().bad.empty());
    EXPECT_EQ(board.state.writes, 160);

    FloppyDriveSettings settings;
    settings.format = "1.44 MB";
    auto read = read_floppy_drive(settings);
    ASSERT_TRUE(read.ok());
    EXPECT_EQ(read.value().report.image, image);

    board.state.write_protected = true;
    EXPECT_FALSE(write_floppy_drive({}, image).ok());
}

/// Writes an ADF image as an Amiga disk, reads it back without a format (Dub finds the Amiga disk) and with the
/// format name, and finds no disk on a blank board.
TEST(FloppyDrive, ReadsAndWritesAnAmigaDisk) {
    EmulatedBoard board;
    std::vector<u8> adf(fs::kAdfDoubleDensityBytes);
    for (usize i = 0; i < adf.size(); ++i) {
        adf[i] = static_cast<u8>(i * 7 + i / 512);
    }
    auto written = write_floppy_drive({}, adf);
    ASSERT_TRUE(written.ok()) << written.error().message;
    EXPECT_TRUE(written.value().bad.empty());
    EXPECT_EQ(board.state.writes, 160);

    FloppyDriveSettings quick;
    quick.revolutions = 1;
    auto read = read_floppy_drive(quick);
    ASSERT_TRUE(read.ok()) << read.error().message;
    EXPECT_EQ(read.value().format, nullptr);
    EXPECT_EQ(read.value().format_name, kAmigaDdFormat);
    EXPECT_EQ(read.value().report.image, adf);
    EXPECT_TRUE(read.value().report.bad.empty());

    auto gw = fs::Greaseweazle::open(std::make_unique<fs::test::GwEmulatorPort>(board.state));
    ASSERT_TRUE(gw.ok());
    auto found = detect_amiga_disk(gw.value(), {});
    ASSERT_TRUE(found.ok()) << found.error().message;
    EXPECT_EQ(found.value().sectors, 11U);

    fs::test::GwEmulatorState blank;
    auto empty = fs::Greaseweazle::open(std::make_unique<fs::test::GwEmulatorPort>(blank));
    ASSERT_TRUE(empty.ok());
    EXPECT_EQ(detect_amiga_disk(empty.value(), {}).error().code, ErrorCode::not_found);
}

/// Refuses a format that does not exist and an image of no floppy size, and describes bad sectors.
TEST(FloppyDrive, RefusesBadSettings) {
    EmulatedBoard board;
    FloppyDriveSettings settings;
    settings.format = "3 MB";
    EXPECT_EQ(read_floppy_drive(settings).error().code, ErrorCode::not_found);
    EXPECT_EQ(write_floppy_drive({}, std::vector<u8>(1000)).error().code, ErrorCode::invalid_argument);

    fs::FloppyReport report;
    report.bad.push_back({3, 1, 7, "bad data CRC"});
    EXPECT_EQ(describe_bad_sectors(report), std::vector<std::string>{"Cylinder 3, head 1, sector 7: bad data CRC"});
}

/// Saves an image as a KryoFlux dump, opens the dump as an image and browses it.
TEST(FloppyDrive, SavesAndOpensAKryoFluxDump) {
    test::TestDir dir;
    auto image = FloppyImage::create("720 KB", {"FLUX", 0x99, "MSDOS5.0"});
    ASSERT_TRUE(image.ok());
    const auto file = dir.path() / "track00.0.raw";
    EXPECT_EQ(floppy_file_kind(file), FloppyFileKind::kryoflux);
    EXPECT_TRUE(is_floppy_image_file(dir.path() / "TRACK79.1.RAW"));
    ASSERT_TRUE(image.value().save(file).ok());
    EXPECT_TRUE(std::filesystem::exists(dir.path() / "track79.1.raw"));

    auto opened = FloppyImage::open(dir.path() / "track42.1.raw");
    ASSERT_TRUE(opened.ok()) << opened.error().message;
    EXPECT_EQ(opened.value().bytes(), image.value().bytes());
    EXPECT_EQ(opened.value().label(), "FLUX");

    auto browser = open_image_browser(file, {});
    ASSERT_TRUE(browser.ok()) << browser.error().message;
}

/// Saves an image as an SCP file, opens the file as an image and browses it.
TEST(FloppyDrive, SavesAndOpensAnScpFile) {
    test::TestDir dir;
    auto image = FloppyImage::create("720 KB", {"SCPDISK", 0x77, "MSDOS5.0"});
    ASSERT_TRUE(image.ok());
    const auto file = dir.path() / "disk.SCP";
    EXPECT_EQ(floppy_file_kind(file), FloppyFileKind::scp);
    EXPECT_TRUE(is_floppy_image_file(file));
    ASSERT_TRUE(image.value().save(file).ok());

    auto opened = FloppyImage::open(file);
    ASSERT_TRUE(opened.ok()) << opened.error().message;
    EXPECT_EQ(opened.value().bytes(), image.value().bytes());
    EXPECT_EQ(opened.value().label(), "SCPDISK");

    auto browser = open_image_browser(file, {});
    ASSERT_TRUE(browser.ok()) << browser.error().message;
    EXPECT_EQ(browser.value()->info().label, "SCPDISK");
}

/// A floppy drive of the system in memory, whose sectors can fail: a read of a bad sector fails a number of times,
/// and a write to a broken sector changes one byte.
class FlakyDrive final : public fs::RawDrive {
public:
    /// Makes a drive of a size with a pattern.
    explicit FlakyDrive(u64 size) : bytes_(static_cast<usize>(size)) {
        for (usize i = 0; i < bytes_.size(); ++i) {
            bytes_[i] = static_cast<u8>(i * 5 + (i >> 9));
        }
    }

    /// Gives the size.
    [[nodiscard]] u64 size() const noexcept override { return bytes_.size(); }
    /// Gives 512.
    [[nodiscard]] u32 sector_size() const noexcept override { return 512; }

    /// Fails while a sector of the range still has failures, else copies the bytes.
    Result<void> read(u64 offset, std::span<u8> data) override {
        for (auto& [sector, left] : bad_reads) {
            const u64 at = sector * 512;
            if (at >= offset && at < offset + data.size() && left > 0) {
                --left;
                return fail(ErrorCode::io, "CRC error");
            }
        }
        std::copy_n(bytes_.begin() + static_cast<std::ptrdiff_t>(offset), data.size(), data.begin());
        return {};
    }

    /// Copies the bytes, and changes the first byte of a broken sector.
    Result<void> write(u64 offset, std::span<const u8> data) override {
        std::copy(data.begin(), data.end(), bytes_.begin() + static_cast<std::ptrdiff_t>(offset));
        for (const u64 sector : broken) {
            if (sector * 512 >= offset && sector * 512 < offset + data.size()) {
                bytes_[static_cast<usize>(sector * 512)] ^= 0xFF;
            }
        }
        return {};
    }

    /// Does nothing.
    Result<void> flush() override { return {}; }

    /// Gives the bytes.
    [[nodiscard]] const std::vector<u8>& bytes() const noexcept { return bytes_; }

    std::vector<std::pair<u64, u32>> bad_reads;  ///< The sectors (LBA) whose reads fail, and how many more times.
    std::vector<u64> broken;                     ///< The sectors (LBA) that a write changes.

private:
    std::vector<u8> bytes_;  ///< The data of the disk.
};

/// Gives the LBA of a sector of a 1.44 MB disk.
u64 lba(u32 cylinder, u32 head, u32 sector) {
    return (u64{cylinder} * 2 + head) * 18 + (sector - 1);
}

/// Tells which removable drives are floppy drives.
TEST(FloppyDrive, FindsSystemFloppyDrives) {
    EXPECT_TRUE(is_system_floppy_drive({"/dev/sdc", "TEAC FD-05PUB", fs::DriveBus::usb, 1474560, 512, {}}));
    EXPECT_TRUE(is_system_floppy_drive({"/dev/fd0", "", fs::DriveBus::unknown, 737280, 512, {}}));
    EXPECT_FALSE(is_system_floppy_drive({"/dev/sdb", "Stick", fs::DriveBus::usb, u64{8} << 30U, 512, {}}));
    EXPECT_FALSE(is_system_floppy_drive({"/dev/sdd", "", fs::DriveBus::usb, 1474560, 2048, {}}));
}

/// Reads a 1.44 MB disk of a system drive track by track: a sector that fails twice is read again, a sector that
/// always fails is in the report, and with stop_on_error the read stops there.
TEST(FloppyDrive, ReadsASystemDrive) {
    FlakyDrive drive(1474560);
    drive.bad_reads = {{lba(2, 1, 5), 2}, {lba(5, 0, 1), 1000}};
    FloppyDriveSettings settings;
    std::vector<std::pair<u32, u32>> sides;
    auto read = read_floppy_block(drive, settings,
                                  /// Keeps each track side.
                                  [&sides](u32 c, u32 h) { sides.emplace_back(c, h); });
    ASSERT_TRUE(read.ok()) << read.error().message;
    ASSERT_NE(read.value().format, nullptr);
    EXPECT_EQ(read.value().format->name, "1.44 MB");
    EXPECT_EQ(sides.size(), 160U);
    ASSERT_EQ(read.value().report.bad.size(), 1U);
    EXPECT_EQ(describe_bad_sectors(read.value().report),
              std::vector<std::string>{"Cylinder 5, head 0, sector 1: read error: CRC error"});
    EXPECT_EQ(read.value().report.retried_tracks, 2U);
    auto expected = drive.bytes();
    std::fill_n(expected.begin() + static_cast<std::ptrdiff_t>(lba(5, 0, 1) * 512), 512, u8{0});
    EXPECT_EQ(read.value().report.image, expected);

    drive.bad_reads = {{lba(5, 0, 1), 1000}};
    settings.stop_on_error = true;
    auto stopped = read_floppy_block(drive, settings);
    ASSERT_FALSE(stopped.ok());
    EXPECT_EQ(stopped.error().code, ErrorCode::io);
    EXPECT_EQ(stopped.error().message, "Cylinder 5, head 0, sector 1: CRC error");

    settings.format = "720 KB";
    settings.stop_on_error = false;
    drive.bad_reads.clear();
    auto small = read_floppy_block(drive, settings);
    ASSERT_TRUE(small.ok());
    EXPECT_EQ(small.value().report.image.size(), 737280U);
    settings.format = "2.88 MB";
    EXPECT_EQ(read_floppy_block(drive, settings).error().code, ErrorCode::invalid_argument);
}

/// Writes an image to a system drive with a verify: a sector that the drive changes is in the report.
TEST(FloppyDrive, WritesASystemDrive) {
    FlakyDrive drive(1474560);
    drive.broken = {lba(10, 1, 18)};
    std::vector<u8> image(1474560, 0x3C);
    FloppyDriveSettings settings;
    auto written = write_floppy_block(drive, settings, image);
    ASSERT_TRUE(written.ok()) << written.error().message;
    ASSERT_EQ(written.value().bad.size(), 1U);
    EXPECT_EQ(describe_bad_sectors(written.value()),
              std::vector<std::string>{"Cylinder 10, head 1, sector 18: verify: the data is different"});
    EXPECT_EQ(std::count(drive.bytes().begin(), drive.bytes().end(), u8{0x3C}), 1474560 - 1);

    settings.stop_on_error = true;
    EXPECT_EQ(write_floppy_block(drive, settings, image).error().code, ErrorCode::io);
    settings.verify = false;
    EXPECT_TRUE(write_floppy_block(drive, settings, image).value().bad.empty());
    EXPECT_EQ(write_floppy_block(drive, settings, std::vector<u8>(1000)).error().code, ErrorCode::invalid_argument);
}

/// A drive whose bytes live in a shared vector, so that they stay after the drive is closed.
class SharedDrive final : public fs::RawDrive {
public:
    /// Keeps the shared bytes.
    explicit SharedDrive(std::shared_ptr<std::vector<u8>> disk) : disk_(std::move(disk)) {}
    /// Gives the size.
    [[nodiscard]] u64 size() const noexcept override { return disk_->size(); }
    /// Gives 512.
    [[nodiscard]] u32 sector_size() const noexcept override { return 512; }
    /// Copies bytes out of the disk.
    Result<void> read(u64 offset, std::span<u8> data) override {
        std::copy_n(disk_->begin() + static_cast<std::ptrdiff_t>(offset), data.size(), data.begin());
        return {};
    }
    /// Copies bytes into the disk.
    Result<void> write(u64 offset, std::span<const u8> data) override {
        std::copy(data.begin(), data.end(), disk_->begin() + static_cast<std::ptrdiff_t>(offset));
        return {};
    }
    /// Does nothing.
    Result<void> flush() override { return {}; }

private:
    std::shared_ptr<std::vector<u8>> disk_;  ///< The bytes of the disk.
};

/// Writes and reads a system drive by its device name.
TEST(FloppyDrive, UsesTheDeviceOfTheSettings) {
    auto made = FloppyImage::create("720 KB", {"SYSTEM", 0x42, "MSDOS5.0"});
    ASSERT_TRUE(made.ok());
    auto disk = std::make_shared<std::vector<u8>>(737280, 0);
    set_raw_drive_opener(
        /// Gives a drive on the shared disk for "/dev/fd0".
        [disk](const std::string& device) -> Result<std::unique_ptr<fs::RawDrive>> {
            if (device != "/dev/fd0") {
                return fail(ErrorCode::not_found, "No drive " + device);
            }
            return std::unique_ptr<fs::RawDrive>(std::make_unique<SharedDrive>(disk));
        });
    FloppyDriveSettings settings;
    settings.device = "/dev/fd0";
    auto written = write_floppy_drive(settings, made.value().bytes());
    ASSERT_TRUE(written.ok()) << written.error().message;
    EXPECT_EQ(*disk, made.value().bytes());
    auto read = read_floppy_drive(settings);
    ASSERT_TRUE(read.ok()) << read.error().message;
    EXPECT_EQ(read.value().report.image, made.value().bytes());
    settings.device = "/dev/fd1";
    EXPECT_EQ(read_floppy_drive(settings).error().code, ErrorCode::not_found);
    set_raw_drive_opener({});
}

}  // namespace
}  // namespace dc::dub
