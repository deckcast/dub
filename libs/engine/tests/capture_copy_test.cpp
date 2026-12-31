// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/dub/capture_copy.hpp>
#include <deckcast/media/decoder.hpp>
#include <deckcast/media/video_reader.hpp>

#include <gtest/gtest.h>

#include <atomic>
#include <filesystem>

#include "capture_set.hpp"

namespace dc::dub {
namespace {

using analog::test::ScratchFolder;
using test::write_capture;

/// The facts, the frames, the codes and the chapters of a capture.
TEST(CaptureCopy, ShowsACapture) {
    ScratchFolder folder;
    auto opened = CaptureViewer::open(write_capture(folder));
    ASSERT_TRUE(opened.ok()) << opened.error().message;
    CaptureViewer& capture = *opened.value();
    EXPECT_EQ(capture.info().frames, test::kCaptureFrames);
    EXPECT_NEAR(capture.seconds(), 0.48, 1e-9);

    const auto facts = describe_capture(capture);
    ASSERT_GE(facts.size(), 4U);
    EXPECT_EQ(facts[0].second, "LaserDisc");
    EXPECT_EQ(facts[1].second, "PAL");
    EXPECT_EQ(facts[2].second, "0:00:00, 12 frames");
    EXPECT_EQ(facts[3].second, "44100 Hz, 16 bits, 2 channels");

    auto frame = capture.frame(6);
    ASSERT_TRUE(frame.ok()) << frame.error().message;
    const auto& picture = frame.value().picture;
    EXPECT_EQ(picture.width, 767U);  // 922 samples with a pixel of 0.8317.
    EXPECT_EQ(picture.height, 576U);
    EXPECT_TRUE(frame.value().colour.colour);
    const u8* left = picture.rgb.data() + (usize{288} * picture.width + 100) * 3;
    EXPECT_NEAR(left[0], 204, 6);
    EXPECT_NEAR(left[2], 26, 6);
    const u8* right = left + usize{560} * 3;
    EXPECT_NEAR(right[0], 26, 6);
    EXPECT_NEAR(right[2], 204, 6);
    EXPECT_EQ(describe_disc_codes(frame.value().codes), "Picture 107, chapter 2");
    EXPECT_FALSE(capture.frame(test::kCaptureFrames).ok());

    auto chapters = capture.chapters();
    ASSERT_TRUE(chapters.ok());
    ASSERT_EQ(chapters.value().size(), 2U);
    EXPECT_EQ(chapters.value()[0].frame, 0U);
    EXPECT_EQ(chapters.value()[1].number, 2U);
    EXPECT_EQ(chapters.value()[1].frame, test::kSecondChapter);

    EXPECT_EQ(capture.find_picture(105).value_or(99), 4U);
    EXPECT_EQ(capture.find_picture(500).error().code, ErrorCode::not_found);
    const std::atomic<bool> stop{true};
    EXPECT_EQ(capture.find_picture(105, JobControl({}, &stop)).error().code, ErrorCode::conflict);
}

/// The text of the disc codes, and of times.
TEST(CaptureCopy, DescribesCodes) {
    analog::DiscCodes codes;
    EXPECT_EQ(describe_disc_codes(codes), "");
    codes.chapter = 7;
    EXPECT_EQ(describe_disc_codes(codes), "Chapter 7");
    codes.hours = 1;
    codes.minutes = 2;
    codes.seconds = 3;
    EXPECT_EQ(describe_disc_codes(codes), "Disc time 1:02:03, chapter 7");
    EXPECT_EQ(capture_time(3725.9), "1:02:05");
}

/// The extension selects the output.
TEST(CaptureCopy, SelectsOutputs) {
    EXPECT_EQ(capture_outputs("a.MKV"), std::vector{CaptureOutput::video});
    EXPECT_EQ(capture_outputs("a.tiff"), std::vector{CaptureOutput::frame});
    EXPECT_EQ(capture_outputs("a.wav").size(), 2U);
    EXPECT_EQ(capture_outputs("a.cue"), std::vector{CaptureOutput::disc_image});
    EXPECT_TRUE(capture_outputs("a.avi").empty());
}

/// Each export writes a file that other code of core can read.
TEST(CaptureCopy, Exports) {
    ScratchFolder folder;
    const auto capture = write_capture(folder);
    CaptureExportSettings settings;
    settings.file = folder / "part.mkv";
    settings.range = {2, 4};
    auto video = export_capture(capture, settings);
    ASSERT_TRUE(video.ok()) << video.error().message;
    EXPECT_EQ(video.value().summary, "4 frames, 1 sound track");
    EXPECT_TRUE(video.value().warnings.empty());
    auto reader = media::VideoReader::open(settings.file);
    ASSERT_TRUE(reader.ok());
    EXPECT_EQ(reader.value()->info().height, 576U);
    EXPECT_EQ(export_capture(capture, settings).error().code, ErrorCode::conflict);

    settings.output = CaptureOutput::analogue_sound;
    settings.file = folder / "sound.flac";
    auto sound = export_capture(capture, settings);
    ASSERT_TRUE(sound.ok()) << sound.error().message;
    EXPECT_EQ(sound.value().summary, "7056 samples");
    EXPECT_TRUE(media::decode_file(settings.file).ok());

    settings.output = CaptureOutput::frame;
    settings.file = folder / "frame.png";
    auto frame = export_capture(capture, settings);
    ASSERT_TRUE(frame.ok()) << frame.error().message;
    EXPECT_EQ(frame.value().summary, "Frame 3, 767 x 576");
    EXPECT_GT(std::filesystem::file_size(settings.file), 1000U);
    EXPECT_EQ(export_capture(capture, settings).error().code, ErrorCode::conflict);
    settings.overwrite = true;
    EXPECT_TRUE(export_capture(capture, settings).ok());
}

/// An export that the capture or the extension does not permit gives an error and no file.
TEST(CaptureCopy, RefusesWrongExports) {
    ScratchFolder folder;
    const auto capture = write_capture(folder);
    CaptureExportSettings settings;
    settings.file = folder / "a.wav";
    EXPECT_EQ(export_capture(capture, settings).error().code, ErrorCode::invalid_argument);
    settings.output = CaptureOutput::digital_sound;
    EXPECT_FALSE(export_capture(capture, settings).ok());
    EXPECT_FALSE(std::filesystem::exists(settings.file));
    settings.output = CaptureOutput::disc_image;
    settings.file = folder / "a.cue";
    EXPECT_EQ(export_capture(capture, settings).error().code, ErrorCode::not_found);
    EXPECT_FALSE(CaptureViewer::open(folder / "none.tbc").ok());
}

}  // namespace
}  // namespace dc::dub
