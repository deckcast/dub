// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "capture_command.hpp"
#include "options.hpp"

#include <gtest/gtest.h>

#include <atomic>
#include <filesystem>
#include <string>
#include <vector>

#include "capture_set.hpp"

namespace dc::dub::cli {
namespace {

/// The parser keeps all arguments after "capture" for the command.
TEST(CaptureCommand, ParsesTheCommand) {
    auto o = parse_options({"capture", "info", "disc.tbc"});
    ASSERT_TRUE(o.ok());
    EXPECT_EQ(o.value().command, Command::capture);
    EXPECT_EQ(o.value().capture_args, (std::vector<std::string>{"info", "disc.tbc"}));
}

/// Shows a capture and writes the exports.
TEST(CaptureCommand, ShowsAndExports) {
    analog::test::ScratchFolder folder;
    const std::string capture = test::write_capture(folder).string();
    EXPECT_EQ(run_capture({"info", capture}), 0);
    EXPECT_EQ(run_capture({"chapters", capture}), 0);
    const auto video = folder / "a.mkv";
    EXPECT_EQ(run_capture({"export", capture, video.string(), "--picture", "103", "--count", "2", "--quiet"}), 0);
    EXPECT_TRUE(std::filesystem::exists(video));
    EXPECT_EQ(run_capture({"export", capture, video.string()}), 1);  // The file exists.
    const auto picture = folder / "a.tiff";
    EXPECT_EQ(run_capture({"export", capture, picture.string(), "--first", "3", "--no-colour"}), 0);
    EXPECT_TRUE(std::filesystem::exists(picture));
    const std::atomic<bool> stop{true};
    EXPECT_EQ(run_capture({"export", capture, video.string(), "--overwrite", "--quiet"}, &stop), 1);
}

/// Refuses arguments that are not correct.
TEST(CaptureCommand, RefusesWrongArguments) {
    analog::test::ScratchFolder folder;
    const std::string capture = test::write_capture(folder).string();
    const std::string wav = (folder / "a.wav").string();
    EXPECT_EQ(run_capture({}), 1);
    EXPECT_EQ(run_capture({"play", capture}), 1);
    EXPECT_EQ(run_capture({"info"}), 1);
    EXPECT_EQ(run_capture({"info", (folder / "none.tbc").string()}), 1);
    EXPECT_EQ(run_capture({"export", capture}), 1);
    EXPECT_EQ(run_capture({"export", capture, (folder / "a.avi").string()}), 1);
    EXPECT_EQ(run_capture({"export", capture, wav, "--first"}), 1);
    EXPECT_EQ(run_capture({"export", capture, wav, "--count", "0"}), 1);
    EXPECT_EQ(run_capture({"export", capture, wav, "--sound", "2"}), 1);
    EXPECT_EQ(run_capture({"export", capture, wav, "--digital"}), 1);
    EXPECT_EQ(run_capture({"export", capture, wav, "--picture", "9999"}), 1);
    EXPECT_EQ(run_capture({"export", capture, wav, "--speed"}), 1);
    EXPECT_EQ(run_capture({"export", capture, (folder / "a.cue").string(), "--digital"}), 1);
    EXPECT_FALSE(std::filesystem::exists(wav));
}

}  // namespace
}  // namespace dc::dub::cli
