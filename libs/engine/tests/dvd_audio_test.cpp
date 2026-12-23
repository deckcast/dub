// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "test_dir.hpp"

#include <deckcast/dub/dvd_audio.hpp>
#include <deckcast/fs/block_source.hpp>
#include <deckcast/fs/iso9660.hpp>
#include <deckcast/fs/udf_reader.hpp>

#include <gtest/gtest.h>

#include <array>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <iterator>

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

/// Writes a 16-bit WAVE_FORMAT_EXTENSIBLE file with a speaker mask and the test samples.
void write_wav_mask(const std::filesystem::path& file, u32 rate, u32 channels, u32 mask, u64 frames) {
    std::ofstream out(file, std::ios::binary);
    /// Writes a little-endian number of n bytes.
    const auto put = [&out](u64 v, int n) {
        for (int i = 0; i < n; ++i) {
            out.put(static_cast<char>((v >> (8 * i)) & 0xff));
        }
    };
    const u64 data = frames * channels * 2;
    out.write("RIFF", 4);
    put(60 + data, 4);
    out.write("WAVEfmt ", 8);
    put(40, 4);
    put(0xfffe, 2);
    put(channels, 2);
    put(rate, 4);
    put(u64{rate} * channels * 2, 4);
    put(channels * 2, 2);
    put(16, 2);
    put(22, 2);
    put(16, 2);
    put(mask, 4);
    // The PCM sub-format GUID.
    constexpr std::array<u8, 16> kPcm{0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x10, 0x00,
                                      0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71};
    for (const u8 b : kPcm) {
        out.put(static_cast<char>(b));
    }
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

/// Makes a 5.0 disc with the assignment L R Ls Rs | C (code 19) from a file in the order L R C Ls Rs (side speakers),
/// and checks that each speaker goes to its place in the groups. It also checks the suggested formats of 5.1 and 5.0.
TEST(DvdAudio, MapsSurroundSpeakers) {
    test::TestDir dir;
    write_wav_mask(dir.path() / "s.wav", 48'000, 5, 0x607, 9'600);
    write_wav_mask(dir.path() / "six.wav", 96'000, 6, 0x3f, 960);
    auto five = suggest_dvd_audio_format(dir.path() / "s.wav");
    ASSERT_TRUE(five.ok()) << five.error().message;
    EXPECT_EQ(five.value(), (dvd::DvdAudioFormat{48'000, 24, 5, 14, 0, 0}));
    auto six = suggest_dvd_audio_format(dir.path() / "six.wav");
    ASSERT_TRUE(six.ok()) << six.error().message;
    EXPECT_EQ(six.value(), (dvd::DvdAudioFormat{96'000, 24, 6, 17, 48'000, 16}));

    const dvd::DvdAudioFormat format{48'000, 24, 5, 19, 0, 0};
    const std::vector<DvdAudioGroupInput> groups{{format, {{dir.path() / "s.wav", "S"}}}};
    DvdAudioSettings settings;
    settings.output_dir = dir.path() / "disc";
    auto made = make_dvd_audio(groups, settings);
    ASSERT_TRUE(made.ok()) << made.error().message;
    std::ifstream in(dir.path() / "disc" / "AUDIO_TS" / "ATS_01_1.AOB", std::ios::binary);
    const std::vector<u8> aob{std::istreambuf_iterator<char>(in), {}};
    auto audio = dvd::read_aob_lpcm(aob);
    ASSERT_TRUE(audio.ok()) << audio.error().message;
    EXPECT_EQ(audio.value().format, format);
    // The file channel of each channel of code 19: L R Ls Rs C.
    const std::array<u32, 5> from{0, 1, 3, 4, 2};
    for (u64 f = 100; f < 9'000; f += 997) {
        for (usize c = 0; c < 5; ++c) {
            const s32 got = audio.value().samples[f * 5 + c];
            EXPECT_NEAR(got, test_sample(f, from[c]) * 256, 512) << "frame " << f << " channel " << c;
        }
    }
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
