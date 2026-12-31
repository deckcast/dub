// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/dub/capture_copy.hpp>
#include <deckcast/dub/raw_capture.hpp>

#include <gtest/gtest.h>

#include <atomic>
#include <filesystem>

#include "raw_capture_set.hpp"

namespace dc::dub {
namespace {

using analog::test::ScratchFolder;

/// The extension tells if a file is a raw capture.
TEST(RawCapture, KnowsTheExtensions) {
    for (const char* name : {"a.ldf", "a.LDS", "a.flac", "a.s16", "a.u8"}) {
        EXPECT_TRUE(is_raw_capture(name)) << name;
    }
    for (const char* name : {"a.tbc", "a.tbc.json", "a.cvbs", "a.wav", "a"}) {
        EXPECT_FALSE(is_raw_capture(name)) << name;
    }
}

/// The facts and the decode of a raw capture. The viewer opens the result.
TEST(RawCapture, DecodesADisc) {
    ScratchFolder folder;
    const auto file = test::write_raw_capture(folder);
    const auto info = examine_raw_capture(file);
    ASSERT_TRUE(info.ok()) << info.error().message;
    EXPECT_TRUE(info.value().decodable());
    EXPECT_NEAR(info.value().seconds, 0.12, 1e-6);
    const auto facts = describe_raw_capture(info.value());
    ASSERT_EQ(facts.size(), 5U);
    EXPECT_EQ(facts[1].second, "PAL");
    EXPECT_EQ(facts[2].second, "0:00:00");
    EXPECT_EQ(facts[3].second, "40.0 MHz");
    EXPECT_EQ(facts[4].second, "No signal");

    RawDecodeSettings settings;
    settings.video = folder / "side.1.tbc";
    f64 last = 0.0;
    const auto report =
        decode_raw_capture(file, settings, JobControl([&last](std::string_view, f64 fraction) { last = fraction; }));
    ASSERT_TRUE(report.ok()) << report.error().message;
    EXPECT_EQ(last, 1.0);
    EXPECT_EQ(report.value().video, settings.video);
    EXPECT_TRUE(report.value().summary.starts_with("LaserDisc PAL, ")) << report.value().summary;
    EXPECT_TRUE(report.value().warnings.empty());

    auto capture = CaptureViewer::open(report.value().video);
    ASSERT_TRUE(capture.ok()) << capture.error().message;
    EXPECT_EQ(capture.value()->files().sound.size(), 1U);
    EXPECT_EQ(describe_capture(*capture.value()).back().second, "DeckCast Dub");
    EXPECT_TRUE(capture.value()->find_picture(12345).ok());
    EXPECT_EQ(decode_raw_capture(file, settings).error().code, ErrorCode::conflict);
}

/// The decode of a tape gives a set with the colour in its own file, and no sound.
TEST(RawCapture, DecodesATape) {
    ScratchFolder folder;
    const auto file = test::write_raw_tape(folder);
    const auto info = examine_raw_capture(file);
    ASSERT_TRUE(info.ok()) << info.error().message;
    const auto facts = describe_raw_capture(info.value());
    ASSERT_EQ(facts.size(), 4U);
    EXPECT_EQ(facts[0].second, "VHS, raw capture");
    EXPECT_EQ(facts[1].second, "NTSC");

    RawDecodeSettings settings;
    settings.video = folder / "tape.tbc";
    const auto report = decode_raw_capture(file, settings);
    ASSERT_TRUE(report.ok()) << report.error().message;
    EXPECT_TRUE(report.value().summary.starts_with("VHS NTSC, ")) << report.value().summary;
    auto capture = CaptureViewer::open(report.value().video);
    ASSERT_TRUE(capture.ok()) << capture.error().message;
    EXPECT_EQ(capture.value()->info().tape_format, "VHS");
    EXPECT_EQ(capture.value()->files().chroma, folder / "tape_chroma.tbc");
    EXPECT_TRUE(capture.value()->files().sound.empty());
}

/// Files and settings that are not correct give an error and no files.
TEST(RawCapture, Refuses) {
    ScratchFolder folder;
    const auto empty = test::write_empty_raw_capture(folder);
    const auto info = examine_raw_capture(empty);
    ASSERT_TRUE(info.ok()) << info.error().message;
    EXPECT_FALSE(info.value().decodable());
    EXPECT_EQ(describe_raw_capture(info.value()).size(), 3U);
    RawDecodeSettings settings;
    settings.video = folder / "a.tbc";
    EXPECT_EQ(decode_raw_capture(empty, settings).error().code, ErrorCode::unsupported);
    const std::atomic<bool> stop{true};
    EXPECT_EQ(decode_raw_capture(empty, settings, JobControl({}, &stop)).error().code, ErrorCode::conflict);
    EXPECT_FALSE(std::filesystem::exists(settings.video));
    settings.video = folder / "a.mkv";
    EXPECT_EQ(decode_raw_capture(empty, settings).error().code, ErrorCode::invalid_argument);
    EXPECT_FALSE(examine_raw_capture(folder / "none.ldf").ok());
}

}  // namespace
}  // namespace dc::dub
