// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <gtest/gtest.h>

#include <deckcast/base/types.hpp>
#include <deckcast/formats/cue.hpp>
#include <deckcast/formats/wav.hpp>

#include <cmath>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <numbers>
#include <span>
#include <vector>

#include "deckcast/dub/cd_master.hpp"
#include "deckcast/dub/disc_jobs.hpp"
#include "test_dir.hpp"

namespace dc::dub {
namespace {

/// Writes a stereo 24-bit WAV file of music-like test audio: two sines with a slow level change.
std::filesystem::path write_input(const std::filesystem::path& file, f64 seconds, f64 level_db, f64 freq) {
    formats::PcmAudio audio;
    audio.sample_rate = 44100;
    audio.channels = 2;
    const auto frames = static_cast<usize>(seconds * 44100.0);
    audio.samples.resize(frames * 2);
    const f64 level = std::pow(10.0, level_db / 20.0);
    for (usize i = 0; i < frames; ++i) {
        const f64 t = static_cast<f64>(i) / 44100.0;
        const f64 swell = 0.6 + 0.4 * std::sin(2.0 * std::numbers::pi * 0.5 * t);
        const f64 v =
            level * swell *
            (std::sin(2.0 * std::numbers::pi * freq * t) + 0.5 * std::sin(2.0 * std::numbers::pi * 3.1 * freq * t));
        audio.samples[2 * i] = static_cast<f32>(v);
        audio.samples[2 * i + 1] = static_cast<f32>(v * 0.9);
    }
    EXPECT_TRUE(formats::write_wav(file, audio, formats::SampleFormat::int24).ok());
    return file;
}

/// Reads a whole file.
std::vector<u8> read_bytes(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

/// Checks an HDCD master of two tracks: the WAV files have HDCD codes that the rip scan finds, the CUE sheet names
/// them with the pause, the DDP fileset is there, and the decoder check is in the report.
TEST(CdMaster, HdcdAlbumWithDdp) {
    test::TestDir dir;
    CdMasterSettings settings;
    settings.inputs = {write_input(dir.path() / "Signal Orange.wav", 6.0, -26.0, 220.0),
                       write_input(dir.path() / "Neon.wav", 5.0, -12.0, 330.0)};
    settings.output_dir = dir.path() / "master";
    settings.album_title = "Rip. Tag. Mix.";
    settings.encoding = mastering::CdEncoding::hdcd;
    settings.target_lufs = -16.0;
    settings.ddp_dir = dir.path() / "ddp";
    f64 last = 0.0;
    auto report = master_cd(settings, [&](f64 p) {
        EXPECT_GE(p, last);
        last = p;
    });
    ASSERT_TRUE(report.ok()) << report.error().message;
    EXPECT_DOUBLE_EQ(last, 1.0);
    const auto& r = report.value();
    ASSERT_EQ(r.tracks.size(), 2U);
    EXPECT_EQ(r.tracks[0].output.filename(), "01 Signal Orange.wav");
    EXPECT_EQ(r.tracks[1].title, "Neon");
    ASSERT_TRUE(r.mastering.hdcd.has_value());
    EXPECT_TRUE(r.mastering.hdcd->detected);
    EXPECT_EQ(r.mastering.hdcd->decoder_errors, 0U);
    EXPECT_LT(r.mastering.hdcd->rms_error_db, -100.0);
    EXPECT_EQ(r.clipped, 0);
    EXPECT_NE(hdcd_check_summary(r.mastering).find("HDCD: "), std::string::npos);

    for (const auto& t : r.tracks) {
        const auto bytes = read_bytes(t.output);
        ASSERT_GT(bytes.size(), 44U);
        HdcdScan scan;
        scan.add(std::span<const u8>(bytes).subspan(44));
        EXPECT_TRUE(scan.report().detected) << t.output;
    }
    auto cue = formats::read_cue(r.cue);
    ASSERT_TRUE(cue.ok()) << cue.error().message;
    EXPECT_EQ(cue.value().title, "Rip. Tag. Mix.");
    ASSERT_EQ(cue.value().files.size(), 2U);
    EXPECT_EQ(cue.value().files[1].path, "02 Neon.wav");
    EXPECT_EQ(cue.value().files[1].tracks[0].pregap, 150U);
    EXPECT_TRUE(std::filesystem::exists(dir.path() / "ddp" / "DDPID"));
}

/// Checks a master with dither: no HDCD check, and the files are on the 16-bit grid.
TEST(CdMaster, DitherAlbum) {
    test::TestDir dir;
    CdMasterSettings settings;
    settings.inputs = {write_input(dir.path() / "a.wav", 5.0, -20.0, 440.0)};
    settings.output_dir = dir.path() / "master";
    auto report = master_cd(settings);
    ASSERT_TRUE(report.ok()) << report.error().message;
    EXPECT_FALSE(report.value().mastering.hdcd.has_value());
    EXPECT_TRUE(hdcd_check_summary(report.value().mastering).empty());
    auto wav = formats::read_wav(report.value().tracks[0].output);
    ASSERT_TRUE(wav.ok());
    EXPECT_EQ(wav.value().source_format, formats::SampleFormat::int16);
    EXPECT_NEAR(static_cast<f64>(wav.value().frames()), 5.0 * 44100.0, 1.0);
}

/// Checks the errors: no input, a track shorter than 4 s, a file that exists, a file that is not audio, and a cancel.
TEST(CdMaster, Errors) {
    test::TestDir dir;
    CdMasterSettings settings;
    settings.output_dir = dir.path() / "master";
    EXPECT_EQ(master_cd(settings).error().code, ErrorCode::invalid_argument);
    settings.inputs = {write_input(dir.path() / "short.wav", 2.0, -20.0, 440.0)};
    EXPECT_EQ(master_cd(settings).error().code, ErrorCode::invalid_argument);

    settings.inputs = {write_input(dir.path() / "ok.wav", 5.0, -20.0, 440.0)};
    ASSERT_TRUE(master_cd(settings).ok());
    EXPECT_EQ(master_cd(settings).error().code, ErrorCode::conflict);

    settings.overwrite = true;
    std::atomic<bool> cancel{true};
    EXPECT_EQ(master_cd(settings, {}, &cancel).error().code, ErrorCode::conflict);

    {
        std::ofstream bad(dir.path() / "bad.wav");
        bad << "not audio";
    }
    settings.inputs = {dir.path() / "bad.wav"};
    EXPECT_FALSE(master_cd(settings).ok());
}

}  // namespace
}  // namespace dc::dub
