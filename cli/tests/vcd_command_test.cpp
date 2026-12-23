// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "vcd_command.hpp"
#include "options.hpp"

#include <deckcast/dub/vcd_project.hpp>

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace dc::dub::cli {
namespace {

/// Parses the arguments and runs the command. Gives -100 when the arguments are not correct.
int run(const std::vector<std::string>& args) {
    auto o = parse_options(args);
    return o.ok() ? run_vcd(o.value()) : -100;
}

/// Reads the actions and their options.
TEST(VcdCommand, ParsesTheCommand) {
    auto o = parse_options({"vcd", "new", "a.dubvcd", "--svcd", "--standard", "pal", "--album", "TRIP", "--cdi-player",
                            "off", "--video-kbps", "1800"});
    ASSERT_TRUE(o.ok()) << o.error().message;
    EXPECT_EQ(o.value().command, Command::vcd);
    EXPECT_TRUE(o.value().vcd_super);
    EXPECT_EQ(o.value().dvd_standard, "pal");
    EXPECT_EQ(o.value().vcd_album, "TRIP");
    EXPECT_EQ(o.value().vcd_cdi_player, false);
    EXPECT_EQ(o.value().dvd_video_kbps, 1800U);
    auto make = parse_options({"vcd", "make", "out.bin", "a.mpg", "b.mpg", "--no-menu", "--files", "extra"});
    ASSERT_TRUE(make.ok()) << make.error().message;
    EXPECT_EQ(make.value().dvd_args.size(), 2U);
    EXPECT_FALSE(make.value().vcd_menu);
    EXPECT_EQ(make.value().vcd_files, "extra");
    EXPECT_FALSE(parse_options({"vcd"}).ok());
    EXPECT_FALSE(parse_options({"vcd", "script", "a.dubvcd", "x"}).ok());
    EXPECT_FALSE(parse_options({"vcd", "image", "a.dubvcd"}).ok());
    EXPECT_FALSE(parse_options({"vcd", "make"}).ok());
    EXPECT_FALSE(parse_options({"vcd", "set", "a.dubvcd", "--cdi-player", "maybe"}).ok());
    EXPECT_FALSE(parse_options({"vcd", "set", "a.dubvcd", "--video-kbps", "6000"}).ok());
}

/// Makes a project, changes it, checks it and makes its image.
TEST(VcdCommand, MakesADisc) {
    const auto dir = std::filesystem::temp_directory_path() / "dub_vcd_command_test";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    // A picture of 2 x 2 pixels: a 54-byte header and two rows of 8 bytes.
    std::string bmp("BM\x46\0\0\0\0\0\0\0\x36\0\0\0\x28\0\0\0\2\0\0\0\2\0\0\0\1\0\x18\0", 30);
    bmp.resize(70, '\x40');
    std::fill(bmp.begin() + 30, bmp.begin() + 54, '\0');
    std::ofstream(dir / "a.bmp", std::ios::binary) << bmp;
    const std::string project = (dir / "trip.dubvcd").string();
    const std::string bin = (dir / "trip.bin").string();
    EXPECT_EQ(run({"vcd", "new", project, "--name", "Trip"}), 0);
    EXPECT_EQ(run({"vcd", "new", project}), 1);
    EXPECT_EQ(run({"vcd", "check", project}), 2);  // It has no title.
    EXPECT_EQ(run({"vcd", "add-slideshow", project, "a.bmp", "--name", "Slides"}), 0);
    EXPECT_EQ(run({"vcd", "set", project, "--album", "TRIP"}), 0);
    EXPECT_EQ(run({"vcd", "info", project}), 0);
    EXPECT_EQ(run({"vcd", "check", project}), 0);
    auto read = read_vcd_project(project);
    ASSERT_TRUE(read.ok());
    EXPECT_EQ(read.value().settings.album, "TRIP");
    EXPECT_EQ(read.value().content.titles.size(), 1U);
    EXPECT_EQ(run({"vcd", "image", project, bin}), 0);
    EXPECT_TRUE(std::filesystem::exists(bin));
    EXPECT_TRUE(std::filesystem::exists(dir / "trip.cue"));
    EXPECT_EQ(run({"vcd", "image", project, bin}), 1);
    EXPECT_EQ(run({"vcd", "set", project, "--files", "missing"}), 0);
    EXPECT_EQ(run({"vcd", "image", project, bin, "--overwrite"}), 1);
    EXPECT_EQ(run({"vcd", "make", (dir / "quick.bin").string(), (dir / "missing.mpg").string()}), 1);
    EXPECT_EQ(run({"vcd", "info", (dir / "none.dubvcd").string()}), 1);
    std::filesystem::remove_all(dir);
}

}  // namespace
}  // namespace dc::dub::cli
