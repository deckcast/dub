// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <gtest/gtest.h>

#include <deckcast/base/types.hpp>
#include <deckcast/cd/ddp.hpp>
#include <deckcast/formats/cue.hpp>
#include <deckcast/formats/wav.hpp>

#include <cmath>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <numbers>
#include <string>
#include <vector>

#include "deckcast/dub/cd_project.hpp"
#include "test_dir.hpp"

namespace dc::dub {
namespace {

/// Writes a stereo 16-bit WAV file of a sine of a number of seconds.
std::filesystem::path write_tone(const std::filesystem::path& file, f64 seconds, f64 freq) {
    formats::PcmAudio audio;
    audio.sample_rate = 44100;
    audio.channels = 2;
    const auto frames = static_cast<usize>(seconds * 44100.0);
    audio.samples.resize(frames * 2);
    for (usize i = 0; i < frames; ++i) {
        const auto v = static_cast<f32>(0.25 * std::sin(2.0 * std::numbers::pi * freq * static_cast<f64>(i) / 44100.0));
        audio.samples[2 * i] = v;
        audio.samples[2 * i + 1] = v;
    }
    EXPECT_TRUE(formats::write_wav(file, audio, formats::SampleFormat::int16).ok());
    return file;
}

/// Reads a whole text file.
std::string read_text(const std::filesystem::path& file) {
    std::ifstream in(file);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

/// Checks append, the track list, the remaining time, save and open with relative paths.
TEST(CdProject, AppendSaveOpen) {
    test::TestDir dir;
    CdProject p;
    const std::vector<std::filesystem::path> files{write_tone(dir.path() / "One.wav", 6.0, 440.0),
                                                   write_tone(dir.path() / "Two.wav", 5.0, 660.0)};
    ASSERT_TRUE(p.append_files(files).ok());
    EXPECT_EQ(p.timeline().undo_names().front(), "Add Audio Files");
    EXPECT_EQ(p.timeline().undo_names().size(), 1U);
    const auto rows = p.track_rows();
    ASSERT_EQ(rows.size(), 2U);
    EXPECT_EQ(rows[0].title, "One");
    EXPECT_EQ(rows[0].length, 450);
    EXPECT_EQ(rows[1].start, 600);
    EXPECT_EQ(rows[1].pause, 150);
    EXPECT_EQ(p.time_remaining_text(), "Project Time Remaining: 01:13:47");
    const auto list = format_track_list(p);
    EXPECT_NE(list.find("02  00:08:00  00:05:00  pause 00:02:00  Two"), std::string::npos) << list;
    EXPECT_TRUE(p.modified());

    const auto file = dir.path() / "album.dubcd";
    ASSERT_TRUE(p.save(file).ok());
    EXPECT_FALSE(p.modified());
    const auto text = read_text(file);
    EXPECT_NE(text.find("\"path\": \"One.wav\""), std::string::npos);
    auto opened = CdProject::open(file);
    ASSERT_TRUE(opened.ok()) << opened.error().message;
    EXPECT_EQ(opened.value().timeline().events().size(), 2U);
    EXPECT_EQ(opened.value().audio().size(), 2U);
    EXPECT_FALSE(opened.value().modified());
    std::filesystem::remove(files[1]);
    EXPECT_EQ(CdProject::open(file).error().code, ErrorCode::not_found);
}

/// Checks the CUE import and the DDP and WAV exports through the project.
TEST(CdProject, ImportCueAndExport) {
    test::TestDir dir;
    write_tone(dir.path() / "album.wav", 12.0, 440.0);
    {
        std::ofstream cue(dir.path() / "album.cue");
        cue << "TITLE \"Album\"\nFILE \"album.wav\" WAVE\n  TRACK 01 AUDIO\n    TITLE \"A\"\n    INDEX 01 00:00:00\n"
               "  TRACK 02 AUDIO\n    TITLE \"B\"\n    INDEX 00 00:05:00\n    INDEX 01 00:06:00\n";
    }
    CdProject p;
    ASSERT_TRUE(p.import_cue(dir.path() / "album.cue").ok());
    EXPECT_EQ(p.timeline().undo_names().front(), "Import CUE Sheet");
    const auto rows = p.track_rows();
    ASSERT_EQ(rows.size(), 2U);
    EXPECT_EQ(rows[1].start, 450);
    EXPECT_EQ(rows[1].pause, 75);
    EXPECT_EQ(p.timeline().disc().title, "Album");

    const auto ddp = p.export_ddp(dir.path() / "ddp");
    ASSERT_TRUE(ddp.ok()) << ddp.error().message;
    const auto image = cd::read_ddp(dir.path() / "ddp");
    ASSERT_TRUE(image.ok());
    EXPECT_EQ(image.value().layout.tracks[1].pregap, 75);

    const auto wav = p.export_wav_cue(dir.path() / "wav", "Album");
    ASSERT_TRUE(wav.ok()) << wav.error().message;
    const auto audio = formats::read_wav(dir.path() / "wav" / "Album.wav");
    ASSERT_TRUE(audio.ok());
    EXPECT_EQ(audio.value().frames(), 900U * 588U);

    auto burn = p.burn_source();
    ASSERT_TRUE(burn.ok());
    EXPECT_EQ(burn.value().first.sectors, 900);
    auto plan = p.plan();
    ASSERT_TRUE(plan.ok());
    auto again = p.plan();
    EXPECT_EQ(plan.value().get(), again.value().get());  // no change: the same plan
}

/// Checks that a file that is not audio stops an append, and that nothing changes.
TEST(CdProject, BadFile) {
    test::TestDir dir;
    {
        std::ofstream bad(dir.path() / "bad.wav");
        bad << "not audio";
    }
    CdProject p;
    EXPECT_FALSE(p.append_files({dir.path() / "bad.wav"}).ok());
    EXPECT_TRUE(p.timeline().events().empty());
    EXPECT_FALSE(p.timeline().can_undo());
}

}  // namespace
}  // namespace dc::dub
