// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <gtest/gtest.h>

#include <deckcast/base/types.hpp>
#include <deckcast/dsp/dsd.hpp>
#include <deckcast/formats/dsd.hpp>
#include <deckcast/formats/wav.hpp>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <numbers>
#include <string>
#include <vector>

#include "deckcast/dub/cd_master.hpp"
#include "deckcast/dub/dsd_input.hpp"
#include "test_dir.hpp"

namespace dc::dub {
namespace {

/// Makes interleaved PCM at 44.1 kHz: a sine of the given frequency on each channel, -12 dBFS.
std::vector<f32> sine(f64 seconds, usize channels, f64 hz) {
    const auto frames = static_cast<usize>(seconds * 44100.0);
    std::vector<f32> pcm(frames * channels);
    for (usize i = 0; i < frames; ++i) {
        const auto v = static_cast<f32>(0.25 * std::sin(2.0 * std::numbers::pi * hz * static_cast<f64>(i) / 44100.0));
        for (usize c = 0; c < channels; ++c) {
            pcm[i * channels + c] = v;
        }
    }
    return pcm;
}

/// Converts PCM to DSD64 with the modulator of core.
formats::DsdAudio to_dsd(const std::vector<f32>& pcm, usize channels) {
    auto modulator = dsp::PcmToDsd::make(44100, formats::kDsd64Rate, channels);
    EXPECT_TRUE(modulator.ok());
    formats::DsdAudio dsd;
    dsd.sample_rate = formats::kDsd64Rate;
    dsd.channels.resize(channels);
    modulator.value().process(pcm, dsd.channels);
    modulator.value().finish(dsd.channels);
    dsd.samples = dsd.channels.front().size() * 8;
    return dsd;
}

/// Gives the RMS difference of two interleaved signals over the frames from skip to the end of
/// the shorter one minus skip.
f64 rms_difference(const std::vector<f32>& a, const std::vector<f32>& b, usize skip) {
    const usize n = std::min(a.size(), b.size());
    f64 sum = 0.0;
    usize count = 0;
    for (usize i = skip; i + skip < n; ++i) {
        const f64 d = static_cast<f64>(a[i]) - static_cast<f64>(b[i]);
        sum += d * d;
        ++count;
    }
    return std::sqrt(sum / static_cast<f64>(count));
}

/// Reads a file of the DST test vectors of core.
std::vector<u8> dst_vector(const std::string& name) {
    std::ifstream in(std::filesystem::path(DUB_DST_VECTORS) / name, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

/// The DSD extensions are found in any letter case.
TEST(DsdInput, Extensions) {
    EXPECT_TRUE(is_dsd_file("a.dsf"));
    EXPECT_TRUE(is_dsd_file("A.DFF"));
    EXPECT_TRUE(is_dsd_file("x/y.DsDiff"));
    EXPECT_FALSE(is_dsd_file("a.flac"));
    EXPECT_FALSE(is_dsd_file("dsf"));
}

/// A stereo DSF file gives the PCM that went into the modulator, with the same length.
TEST(DsdInput, StereoDsfGivesThePcm) {
    test::TestDir dir;
    const auto pcm = sine(1.0, 2, 1000.0);
    const auto file = dir.path() / "tone.dsf";
    ASSERT_TRUE(formats::write_dsf(file, to_dsd(pcm, 2)).ok());
    auto out = read_dsd_as_pcm(file, 44100);
    ASSERT_TRUE(out.ok()) << out.error().message;
    EXPECT_EQ(out.value().dsd_rate, formats::kDsd64Rate);
    EXPECT_FALSE(out.value().dst);
    EXPECT_EQ(out.value().audio.channels, 2);
    EXPECT_EQ(out.value().audio.sample_rate, 44100U);
    EXPECT_EQ(out.value().audio.frames(), 44100U);
    EXPECT_LT(rms_difference(out.value().audio.samples, pcm, 2 * 441), 0.01);
}

/// A mono DSDIFF file gives the same signal on both channels, and its title and artist become tags.
TEST(DsdInput, MonoDsdiffWithMetadata) {
    test::TestDir dir;
    const auto pcm = sine(0.5, 1, 440.0);
    const auto file = dir.path() / "mono.dff";
    formats::DsdiffMetadata meta;
    meta.title = "Album";
    meta.artist = "Artist";
    ASSERT_TRUE(formats::write_dsdiff(file, to_dsd(pcm, 1), meta).ok());
    auto out = read_dsd_as_pcm(file, 88200);
    ASSERT_TRUE(out.ok()) << out.error().message;
    EXPECT_EQ(out.value().audio.sample_rate, 88200U);
    EXPECT_EQ(out.value().audio.frames(), 44100U);
    for (usize i = 0; i < out.value().audio.frames(); i += 97) {
        ASSERT_EQ(out.value().audio.samples[2 * i], out.value().audio.samples[2 * i + 1]);
    }
    const std::vector<std::pair<std::string, std::string>> tags{{"album", "Album"}, {"artist", "Artist"}};
    EXPECT_EQ(out.value().tags, tags);
}

/// A DSDIFF file with the DST frames of the core vectors decodes to the PCM of the plain DSD.
TEST(DsdInput, DstDsdiff) {
    test::TestDir dir;
    const auto dst = dst_vector("v03_sine1k_2ch_3frames.dst");
    const auto plain = dst_vector("v03_sine1k_2ch_3frames.dsd");
    ASSERT_EQ(dst.size(), 3153U + 3190U + 3186U);
    const auto dst_file = dir.path() / "dst.dff";
    formats::DsdFileFormat format;
    format.kind = formats::DsdFileKind::dsdiff_dst;
    auto writer = formats::DsdFileWriter::create(dst_file, format);
    ASSERT_TRUE(writer.ok()) << writer.error().message;
    usize at = 0;
    for (const usize size : {3153U, 3190U, 3186U}) {
        ASSERT_TRUE(writer.value().write_dst_frame(std::span<const u8>(dst).subspan(at, size)).ok());
        at += size;
    }
    ASSERT_TRUE(writer.value().finish().ok());

    // The same DSD, plain, in a DSF file.
    formats::DsdAudio dsd;
    dsd.channels.resize(2);
    for (usize k = 0; k < plain.size(); ++k) {
        dsd.channels[k % 2].push_back(plain[k]);
    }
    dsd.samples = dsd.channels[0].size() * 8;
    const auto plain_file = dir.path() / "plain.dsf";
    ASSERT_TRUE(formats::write_dsf(plain_file, dsd).ok());

    auto a = read_dsd_as_pcm(dst_file, 44100);
    ASSERT_TRUE(a.ok()) << a.error().message;
    EXPECT_TRUE(a.value().dst);
    EXPECT_EQ(a.value().bad_frames, 0U);
    EXPECT_EQ(a.value().audio.frames(), 3U * 588U);
    auto b = read_dsd_as_pcm(plain_file, 44100);
    ASSERT_TRUE(b.ok());
    EXPECT_EQ(a.value().audio.samples, b.value().audio.samples);
}

/// More than two channels, a file that is not DSD, a missing file, a bad rate and a cancel fail.
TEST(DsdInput, Errors) {
    test::TestDir dir;
    const auto six = dir.path() / "six.dsf";
    ASSERT_TRUE(formats::write_dsf(six, to_dsd(sine(0.1, 6, 440.0), 6)).ok());
    EXPECT_EQ(read_dsd_as_pcm(six, 44100).error().code, ErrorCode::unsupported);
    const auto text = dir.path() / "text.dsf";
    std::ofstream(text) << "not a DSD file at all, but long enough to be read as a header";
    EXPECT_FALSE(read_dsd_as_pcm(text, 44100).ok());
    EXPECT_EQ(read_dsd_as_pcm(dir.path() / "none.dsf", 44100).error().code, ErrorCode::not_found);
    const auto tone = dir.path() / "tone.dsf";
    ASSERT_TRUE(formats::write_dsf(tone, to_dsd(sine(0.2, 2, 440.0), 2)).ok());
    EXPECT_FALSE(read_dsd_as_pcm(tone, 48000).ok());
    const std::atomic<bool> cancel{true};
    EXPECT_EQ(read_dsd_as_pcm(tone, 44100, &cancel).error().code, ErrorCode::conflict);
}

/// A CD master takes a DSF file as a track, with its exact length.
TEST(DsdInput, CdMasterTakesDsf) {
    test::TestDir dir;
    const auto file = dir.path() / "Song.dsf";
    ASSERT_TRUE(formats::write_dsf(file, to_dsd(sine(5.0, 2, 440.0), 2)).ok());
    CdMasterSettings settings;
    settings.inputs = {file};
    settings.output_dir = dir.path() / "master";
    auto report = master_cd(settings);
    ASSERT_TRUE(report.ok()) << report.error().message;
    ASSERT_EQ(report.value().tracks.size(), 1U);
    auto wav = formats::read_wav(report.value().tracks[0].output);
    ASSERT_TRUE(wav.ok());
    EXPECT_EQ(wav.value().frames(), 5U * 44100U);
}

}  // namespace
}  // namespace dc::dub
