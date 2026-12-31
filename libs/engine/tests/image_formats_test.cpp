// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <gtest/gtest.h>

#include <deckcast/base/types.hpp>
#include <deckcast/dub/fs_jobs.hpp>
#include <deckcast/dub/image_formats.hpp>
#include <deckcast/fs/block_sink.hpp>
#include <deckcast/fs/cd_sector.hpp>
#include <deckcast/fs/iso_builder.hpp>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <span>
#include <string>
#include <vector>

#include "test_dir.hpp"

namespace dc::dub {
namespace {

using test::read_file;
using test::TestDir;

/// Gives size bytes of a pattern.
std::vector<u8> pattern(usize size) {
    std::vector<u8> out(size);
    for (usize i = 0; i < size; ++i) {
        out[i] = static_cast<u8>(i * 11 + (i >> 9));
    }
    return out;
}

/// Writes an ISO file with one file, /DATA/TRACKS.BIN, of the pattern.
void write_iso(const std::filesystem::path& file, const std::vector<u8>& data) {
    auto sink = fs::FileSink::create(file, 2048);
    ASSERT_TRUE(sink.ok());
    fs::IsoBuilder builder;
    fs::DateTime date;
    date.year = 2026;
    date.month = 12;
    date.day = 14;
    ASSERT_TRUE(builder.add_file("/DATA/TRACKS.BIN", data.size(), date, fs::bytes_reader(data)).ok());
    fs::IsoBuildOptions options;
    options.header.label = "FORMATS";
    ASSERT_TRUE(builder.build(*sink.value(), options).ok());
}

using test::write_file;

/// The list knows the new containers and ignores case; other files are not disc images.
TEST(ImageFormats, KnowsTheExtensions) {
    EXPECT_TRUE(is_disc_image_file("disc.GDI"));
    EXPECT_TRUE(is_disc_image_file("disc.b6t"));
    EXPECT_TRUE(is_disc_image_file("disc.2448"));
    EXPECT_TRUE(is_disc_image_file("disc.scram"));
    EXPECT_TRUE(is_disc_image_file("disc.cue"));
    EXPECT_TRUE(is_disc_image_file("disc.CSO"));
    EXPECT_TRUE(is_disc_image_file("disk.qcow2"));
    EXPECT_TRUE(is_disc_image_file("disc.FCD"));
    EXPECT_TRUE(is_disc_image_file("disc.ibp"));
    EXPECT_TRUE(is_disc_image_file("disc.IBQ"));
    EXPECT_TRUE(is_disc_image_file("drive.ibdat"));
    EXPECT_TRUE(is_disc_image_file("disc.gcd"));
    EXPECT_TRUE(is_disc_image_file("disc.rmg"));
    EXPECT_FALSE(is_disc_image_file("notes.txt"));
    const auto patterns = disc_image_patterns();
    EXPECT_EQ(patterns.size(), disc_image_extensions().size());
    EXPECT_NE(std::find(patterns.begin(), patterns.end(), "*.pdi"), patterns.end());
}

/// Only an estimated layout has a note.
TEST(ImageFormats, NotesAnEstimatedLayout) {
    fs::DiscLayout layout;
    EXPECT_TRUE(layout_note(layout).empty());
    layout.estimated = true;
    EXPECT_EQ(layout_note(layout), "track layout estimated from the sectors");
}

/// Explore opens the volume in a Pinnacle container (a descriptor before the sectors) and marks it estimated.
TEST(ImageFormats, BrowsesAContainerReadFromItsSectors) {
    TestDir dir;
    const auto data = pattern(50000);
    write_iso(dir.path() / "in.iso", data);
    auto bytes = std::vector<u8>(777, 0x5A);
    const auto iso = read_file(dir.path() / "in.iso");
    bytes.insert(bytes.end(), iso.begin(), iso.end());
    write_file(dir.path() / "disc.pdi", bytes);

    auto browser = open_image_browser(dir.path() / "disc.pdi");
    ASSERT_TRUE(browser.ok()) << browser.error().message;
    EXPECT_EQ(browser.value()->info().format, fs::ImageFormat::pinnacle);
    EXPECT_TRUE(browser.value()->info().estimated);
    EXPECT_EQ(browser.value()->info().label, "FORMATS");
    ASSERT_TRUE(browser.value()->extract("/", dir.path() / "out").ok());
    EXPECT_EQ(read_file(dir.path() / "out" / "DATA" / "TRACKS.BIN"), data);
}

/// A BIN file without its CUE sheet, renamed to .tao, opens as raw sectors in Explore and converts to CloneCD.
TEST(ImageFormats, BrowsesAndConvertsARawTaoFile) {
    TestDir dir;
    const auto data = pattern(30000);
    write_iso(dir.path() / "in.iso", data);
    ImageConvertSettings to_bin;
    to_bin.input = dir.path() / "in.iso";
    to_bin.output = dir.path() / "copy.cue";
    to_bin.format = ImageOutput::bin_cue;
    ASSERT_TRUE(ImageConvertJob(to_bin).run().ok());
    std::filesystem::rename(dir.path() / "copy.bin", dir.path() / "copy.tao");

    auto browser = open_image_browser(dir.path() / "copy.tao");
    ASSERT_TRUE(browser.ok()) << browser.error().message;
    EXPECT_EQ(browser.value()->info().format, fs::ImageFormat::raw);
    EXPECT_FALSE(browser.value()->info().estimated);
    ASSERT_TRUE(browser.value()->extract("/", dir.path() / "out").ok());
    EXPECT_EQ(read_file(dir.path() / "out" / "DATA" / "TRACKS.BIN"), data);

    ImageConvertSettings to_ccd;
    to_ccd.input = dir.path() / "copy.tao";
    to_ccd.output = dir.path() / "again.ccd";
    to_ccd.format = ImageOutput::clonecd;
    auto converted = ImageConvertJob(to_ccd).run();
    ASSERT_TRUE(converted.ok()) << converted.error().message;
    EXPECT_EQ(converted.value().plan.input_format, fs::ImageFormat::raw);
    auto again = open_image_browser(dir.path() / "again.ccd");
    ASSERT_TRUE(again.ok()) << again.error().message;
    ASSERT_TRUE(again.value()->extract("/", dir.path() / "again").ok());
    EXPECT_EQ(read_file(dir.path() / "again" / "DATA" / "TRACKS.BIN"), data);
}

/// A scrambled dump without its TOC opens in Explore and converts to CloneCD without the scrambler.
TEST(ImageFormats, OpensAScrambledDump) {
    TestDir dir;
    const auto data = pattern(500000);
    write_iso(dir.path() / "disc.iso", data);
    ImageConvertSettings to_bin;
    to_bin.input = dir.path() / "disc.iso";
    to_bin.output = dir.path() / "disc.cue";
    to_bin.format = ImageOutput::bin_cue;
    ASSERT_TRUE(ImageConvertJob(to_bin).run().ok());
    auto bytes = read_file(dir.path() / "disc.bin");
    for (usize at = 0; at + fs::kRawSectorBytes <= bytes.size(); at += fs::kRawSectorBytes) {
        fs::scramble_cd_sector(std::span<u8, fs::kRawSectorBytes>(&bytes[at], fs::kRawSectorBytes));
    }
    write_file(dir.path() / "dump.scram", bytes);

    ImageConvertSettings to_ccd;
    to_ccd.input = dir.path() / "dump.scram";
    to_ccd.output = dir.path() / "copy.ccd";
    to_ccd.format = ImageOutput::clonecd;
    auto converted = ImageConvertJob(to_ccd).run();
    ASSERT_TRUE(converted.ok()) << converted.error().message;
    EXPECT_EQ(converted.value().plan.input_format, fs::ImageFormat::scrambled);
    for (const char* name : {"dump.scram", "copy.ccd"}) {
        auto browser = open_image_browser(dir.path() / name);
        ASSERT_TRUE(browser.ok()) << browser.error().message;
        const auto out = dir.path() / "out" / name;
        ASSERT_TRUE(browser.value()->extract("/", out).ok());
        EXPECT_EQ(read_file(out / "DATA" / "TRACKS.BIN"), data);
    }
}

/// A BlindWrite descriptor opens its .b6i data file; the convert plan has the estimated layout.
TEST(ImageFormats, PlansTheConversionOfABlindWriteImage) {
    TestDir dir;
    write_iso(dir.path() / "in.iso", pattern(20000));
    ImageConvertSettings to_bin;
    to_bin.input = dir.path() / "in.iso";
    to_bin.output = dir.path() / "copy.cue";
    to_bin.format = ImageOutput::bin_cue;
    ASSERT_TRUE(ImageConvertJob(to_bin).run().ok());
    std::filesystem::rename(dir.path() / "copy.bin", dir.path() / "disc.b6i");
    write_file(dir.path() / "disc.b6t", std::vector<u8>(64, 0x42));

    auto plan = plan_image_convert(dir.path() / "disc.b6t", ImageOutput::iso);
    ASSERT_TRUE(plan.ok()) << plan.error().message;
    EXPECT_EQ(plan.value().input_format, fs::ImageFormat::blindwrite);
    EXPECT_TRUE(plan.value().layout.estimated);
    EXPECT_EQ(layout_note(plan.value().layout), "track layout estimated from the sectors");
    ASSERT_TRUE(plan.value().data_track.has_value());
}

/// The list has the images of the game consoles.
TEST(ImageFormats, KnowsTheGameDiscImages) {
    for (const char* name : {"a.gcm", "a.gcz", "a.WBFS", "a.ciso", "a.wia", "a.rvz", "a.wud", "a.wux", "a.chd"}) {
        EXPECT_TRUE(is_disc_image_file(name)) << name;
    }
}

/// Joins the facts of a game disc, and names the keys that each console needs.
TEST(ImageFormats, DescribesAConsoleDisc) {
    fs::ConsoleDiscInfo console;
    EXPECT_EQ(describe_console(console), "");
    console.system = fs::ConsoleSystem::playstation;
    console.product = "SLUS-00001";
    EXPECT_EQ(describe_console(console), "PlayStation · SLUS-00001");
    console.title = "GAME";
    console.region = "USA";
    EXPECT_EQ(describe_console(console), "PlayStation · GAME · SLUS-00001 · USA");
    EXPECT_NE(missing_keys_text(fs::ConsoleSystem::wii).find("common key of the Wii."), std::string::npos);
    EXPECT_NE(missing_keys_text(fs::ConsoleSystem::wii_u).find("this disc"), std::string::npos);
    EXPECT_NE(missing_keys_text(fs::ConsoleSystem::playstation3).find("key of this disc"), std::string::npos);
}

}  // namespace
}  // namespace dc::dub
