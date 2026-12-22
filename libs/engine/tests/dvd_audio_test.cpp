// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "test_dir.hpp"

#include <deckcast/dub/dvd_audio.hpp>
#include <deckcast/fs/block_source.hpp>
#include <deckcast/fs/iso9660.hpp>
#include <deckcast/fs/udf_reader.hpp>

#include <gtest/gtest.h>

#include <cmath>
#include <cstdlib>
#include <fstream>

namespace dc::dub {
namespace {

/// Gives the test sample of a frame and a channel: a ramp that differs for each channel, in 16 bits.
s16 test_sample(u64 frame, u32 channel) {
    return static_cast<s16>(static_cast<s32>((frame * 37 + channel * 1000) % 40'000) - 20'000);
}

/// Writes a 16-bit PCM WAV file with the test samples.
void write_wav(const std::filesystem::path& file, u32 rate, u32 channels, u64 frames) {
    std::ofstream out(file, std::ios::binary);
    /// Writes a little-endian number of n bytes.
    const auto put = [&out](u64 v, int n) {
        for (int i = 0; i < n; ++i) {
            out.put(static_cast<char>((v >> (8 * i)) & 0xff));
        }
    };
    const u64 data = frames * channels * 2;
    out.write("RIFF", 4);
    put(36 + data, 4);
    out.write("WAVEfmt ", 8);
    put(16, 4);
    put(1, 2);
    put(channels, 2);
    put(rate, 4);
    put(u64{rate} * channels * 2, 4);
    put(channels * 2, 2);
    put(16, 2);
    out.write("data", 4);
    put(data, 4);
    for (u64 f = 0; f < frames; ++f) {
        for (u32 c = 0; c < channels; ++c) {
            put(static_cast<u16>(test_sample(f, c)), 2);
        }
    }
}

/// Gives the 32-bit big-endian number at p.
u64 get32(const u8* p) {
    return (u64{p[0]} << 24) | (u64{p[1]} << 16) | (u64{p[2]} << 8) | p[3];
}

/// Makes a disc with two groups (24-bit stereo at 48 kHz and 16-bit mono at 44.1 kHz), checks the samples of the
/// AOB files, and checks that the image holds the files one after the other with the absolute sectors of AUDIO_PP.IFO.
TEST(DvdAudio, MakesTheFolderAndTheImage) {
    test::TestDir dir;
    write_wav(dir.path() / "a.wav", 48'000, 2, 30'000);
    write_wav(dir.path() / "b.wav", 48'000, 2, 12'345);
    write_wav(dir.path() / "c.wav", 44'100, 1, 20'000);
    auto suggested = suggest_dvd_audio_format(dir.path() / "c.wav");
    ASSERT_TRUE(suggested.ok()) << suggested.error().message;
    EXPECT_EQ(suggested.value(), (dvd::DvdAudioFormat{44'100, 24, 1}));

    const std::vector<DvdAudioGroupInput> groups{
        {{48'000, 24, 2}, {{dir.path() / "a.wav", "A"}, {dir.path() / "b.wav", "B"}}},
        {{44'100, 16, 1}, {{dir.path() / "c.wav", "C"}}}};
    DvdAudioSettings settings;
    settings.output_dir = dir.path() / "disc";
    settings.iso = dir.path() / "disc.iso";
    settings.label = "Test Album";
    f64 last = 0.0;
    auto made = make_dvd_audio(groups, settings, [&](f64 p) { last = p; });
    ASSERT_TRUE(made.ok()) << made.error().message;
    EXPECT_DOUBLE_EQ(last, 1.0);
    const auto& r = made.value();
    ASSERT_EQ(r.folder.tracks.size(), 2U);
    EXPECT_EQ(r.folder.tracks[0].size(), 2U);
    EXPECT_TRUE(std::filesystem::is_directory(dir.path() / "disc" / "VIDEO_TS"));

    // The samples of group 1 are the WAV samples in 24 bits, within the dither.
    const auto aob = test::read_file(r.audio_ts / "ATS_01_1.AOB");
    auto audio = dvd::read_aob_lpcm(aob);
    ASSERT_TRUE(audio.ok()) << audio.error().message;
    ASSERT_GE(audio.value().samples.size(), (30'000U + 12'345U) * 2);
    for (u64 f = 0; f < 42'345; f += 97) {
        const u64 local = f < 30'000 ? f : f - 30'000;
        for (u32 c = 0; c < 2; ++c) {
            const s32 want = test_sample(local, c) * 256;
            EXPECT_LE(std::abs(audio.value().samples[static_cast<usize>(f * 2 + c)] - want), 2) << f;
        }
    }

    // The image: the files of AUDIO_TS follow one after the other from AUDIO_PP.IFO, whose records point at the AOBs.
    auto source = fs::FileSource::open(dir.path() / "disc.iso", 2048);
    ASSERT_TRUE(source.ok());
    auto iso = fs::open_iso9660(*source.value());
    ASSERT_TRUE(iso.ok()) << iso.error().message;
    EXPECT_EQ(iso.value().info().label, "TEST_ALBUM");
    EXPECT_TRUE(iso.value().find("/VIDEO_TS").ok());
    u64 next = r.first_sector;
    u64 aob1 = 0;
    for (const auto& f : r.folder.files) {
        auto e = iso.value().find("/AUDIO_TS/" + f.name);
        ASSERT_TRUE(e.ok()) << f.name;
        ASSERT_FALSE(e.value().extents.empty());
        EXPECT_EQ(e.value().extents.front().block, next) << f.name;
        if (f.name == "ATS_01_1.AOB") {
            aob1 = next;
        }
        next += f.sectors;
    }
    EXPECT_EQ(r.first_sector % 16, 0U);
    const auto samg = test::read_file(r.audio_ts / "AUDIO_PP.IFO");
    EXPECT_EQ(get32(samg.data() + 16 + 40), aob1);
    auto udf = fs::open_udf(*source.value());
    ASSERT_TRUE(udf.ok()) << udf.error().message;
    EXPECT_TRUE(udf.value().find("/AUDIO_TS/AUDIO_PP.IFO").ok());

    // A second run stops at the folder that exists, unless it may overwrite.
    auto again = make_dvd_audio(groups, settings);
    ASSERT_FALSE(again.ok());
    EXPECT_EQ(again.error().code, ErrorCode::conflict);
    settings.overwrite = true;
    settings.iso.reset();
    EXPECT_TRUE(make_dvd_audio(groups, settings).ok());
}

/// Refuses a format that DVD-Audio cannot hold, a file that does not decode, and a cancel.
TEST(DvdAudio, Refusals) {
    test::TestDir dir;
    write_wav(dir.path() / "a.wav", 48'000, 2, 1000);
    DvdAudioSettings settings;
    settings.output_dir = dir.path() / "out";
    auto bad = make_dvd_audio({{{48'000, 20, 2}, {{dir.path() / "a.wav", ""}}}}, settings);
    ASSERT_FALSE(bad.ok());
    EXPECT_EQ(bad.error().code, ErrorCode::invalid_argument);
    EXPECT_FALSE(make_dvd_audio({{{48'000, 24, 2}, {{dir.path() / "missing.wav", ""}}}}, settings).ok());
    std::atomic<bool> cancel{true};
    auto stopped = make_dvd_audio({{{48'000, 24, 2}, {{dir.path() / "a.wav", ""}}}}, settings, {}, &cancel);
    ASSERT_FALSE(stopped.ok());
    EXPECT_EQ(stopped.error().code, ErrorCode::conflict);
}

}  // namespace
}  // namespace dc::dub
