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
#include "raw_capture_set.hpp"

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

/// Shows and decodes a raw capture, and refuses wrong arguments.
TEST(CaptureCommand, DecodesARawCapture) {
    analog::test::ScratchFolder folder;
    const std::string raw = test::write_raw_capture(folder).string();
    const auto video = folder / "disc.tbc";
    EXPECT_EQ(run_capture({"info", raw}), 0);
    EXPECT_EQ(run_capture({"chapters", raw}), 1);
    EXPECT_EQ(run_capture({"decode", raw}), 1);
    EXPECT_EQ(run_capture({"decode", raw, (folder / "disc.mkv").string()}), 1);
    for (const std::vector<std::string>& wrong : std::vector<std::vector<std::string>>{{"--start"},
                                                                                       {"--length", "0"},
                                                                                       {"--rate", "inf"},
                                                                                       {"--rate", "1"},
                                                                                       {"--system", "secam"},
                                                                                       {"--medium", "video8"},
                                                                                       {"--threads", "0"},
                                                                                       {"--first", "1"}}) {
        std::vector<std::string> args{"decode", raw, video.string(), "--quiet"};
        args.insert(args.end(), wrong.begin(), wrong.end());
        EXPECT_EQ(run_capture(args), 1) << wrong.front();
    }
    EXPECT_FALSE(std::filesystem::exists(video));
    EXPECT_EQ(run_capture({"decode", raw, video.string(), "--system", "pal", "--start", "0.01", "--length", "0.1",
                           "--rate", "40", "--threads", "2", "--no-sound", "--no-digital"}),
              0);
    EXPECT_TRUE(std::filesystem::exists(video));
    EXPECT_FALSE(std::filesystem::exists(folder / "disc.pcm"));
    EXPECT_EQ(run_capture({"decode", raw, video.string(), "--quiet"}), 1);  // The file exists.
    EXPECT_EQ(run_capture({"decode", raw, video.string(), "--quiet", "--overwrite"}), 0);
    EXPECT_TRUE(std::filesystem::exists(folder / "disc.pcm"));
    EXPECT_EQ(run_capture({"info", video.string()}), 0);
}

/// Decodes the raw capture of a tape with a selected medium.
TEST(CaptureCommand, DecodesARawTape) {
    analog::test::ScratchFolder folder;
    const std::string raw = test::write_raw_tape(folder).string();
    const auto video = folder / "tape.tbc";
    EXPECT_EQ(
        run_capture({"decode", raw, video.string(), "--quiet", "--medium", "vhs", "--system", "ntsc", "--long-play"}),
        0);
    EXPECT_TRUE(std::filesystem::exists(folder / "tape_chroma.tbc"));
    EXPECT_FALSE(std::filesystem::exists(folder / "tape.pcm"));
    EXPECT_EQ(run_capture({"info", video.string()}), 0);
}

}  // namespace
}  // namespace dc::dub::cli
