// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <gtest/gtest.h>

#include <deckcast/base/types.hpp>
#include <deckcast/dub/floppy_drive.hpp>
#include <deckcast/dub/floppy_image.hpp>
#include <deckcast/dub/image_browse.hpp>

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

}  // namespace
}  // namespace dc::dub
