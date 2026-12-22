// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <gtest/gtest.h>

#include <deckcast/dsp/dsd.hpp>
#include <deckcast/dsp/dst.hpp>
#include <deckcast/formats/dsd.hpp>
#include <deckcast/formats/wav.hpp>

#include <atomic>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <numbers>
#include <vector>

#include "deckcast/dub/dsd_project.hpp"
#include "test_dir.hpp"

namespace dc::dub {
namespace {

/// Makes interleaved stereo PCM of a 1 kHz sine at 0.25 for a number of SACD frames at a rate.
std::vector<f32> sine(u64 frames, u32 rate) {
    const u64 n = frames * rate / sacd::kFramesPerSecond;
    std::vector<f32> out(n * 2);
    for (u64 i = 0; i < n; ++i) {
        const auto v = static_cast<f32>(0.25 * std::sin(2.0 * std::numbers::pi * 1000.0 * static_cast<f64>(i) / rate));
        out[2 * i] = v;
        out[2 * i + 1] = v;
    }
    return out;
}

/// Writes a DSF file of a sine for a number of SACD frames and gives its audio.
formats::DsdAudio write_dsf(const std::filesystem::path& file, u64 frames) {
    auto conv = dsp::PcmToDsd::make(88'200, sacd::kSacdDsdRate, 2);
    formats::DsdAudio audio;
    audio.channels.resize(2);
    conv.value().process(sine(frames, 88'200), audio.channels);
    conv.value().finish(audio.channels);
    audio.samples = frames * sacd::kFrameBytes * 8;
    EXPECT_TRUE(formats::write_dsf(file, audio).ok());
    return audio;
}

/// Writes a 24-bit WAV file of a sine for a number of SACD frames at a rate.
void write_wav(const std::filesystem::path& file, u64 frames, u32 rate) {
    formats::PcmAudio pcm;
    pcm.sample_rate = rate;
    pcm.channels = 2;
    pcm.samples = sine(frames, rate);
    EXPECT_TRUE(formats::write_wav(file, pcm, formats::SampleFormat::int24).ok());
}

/// The PCM rates of PCM to DSD.
TEST(DsdProject, PicksPcmRates) {
    EXPECT_EQ(dsd_pcm_rate(44'100), 44'100U);
    EXPECT_EQ(dsd_pcm_rate(176'400), 176'400U);
    EXPECT_EQ(dsd_pcm_rate(48'000), 88'200U);
    EXPECT_EQ(dsd_pcm_rate(96'000), 88'200U);
    EXPECT_EQ(dsd_pcm_rate(192'000), 176'400U);
}

/// Files make clips and tracks; the check passes; the master has the DSD bits, the markers and the text.
TEST(DsdProject, MakesAMasterFromFiles) {
    test::TestDir dir;
    const auto dsf = dir.path() / "One.dsf";
    const auto wav = dir.path() / "Two.wav";
    const auto audio = write_dsf(dsf, 150);
    write_wav(wav, 90, 96'000);

    auto probe = probe_dsd_audio(wav.string());
    ASSERT_TRUE(probe.has_value());
    EXPECT_FALSE(probe->dsd);
    EXPECT_EQ(probe->frames, 90U);

    auto p = sacd::new_project("Album");
    sacd::set_text(p.texts, 0, sacd::TextType::performer, "Band");
    p.discs[0].image_name = "ALBUM";
    auto& area = *p.discs[0].stereo;
    ASSERT_TRUE(add_dsd_files(p, area, {dsf, wav}).ok());
    ASSERT_EQ(area.tracks.size(), 2U);
    EXPECT_EQ(sacd::text_of(area.tracks[1].texts, 0, sacd::TextType::title), "Two");
    EXPECT_EQ(area.tracks[1].start, 150U);
    area.tracks[0].indexes.push_back(75);
    const auto issues = check_dsd_project(p);
    for (const auto& i : issues) {
        ADD_FAILURE() << i.message;
    }

    const auto out = dir.path() / "master.dff";
    u64 last = 0;
    auto report = write_dsd_master(p, p.discs[0], area, out, [&](u64 done, u64) {
        /// Keeps the last progress.
        last = done;
    });
    ASSERT_TRUE(report.ok()) << report.error().message;
    EXPECT_EQ(last, 240U);
    EXPECT_EQ(report.value().render.clips, 2U);
    EXPECT_EQ(report.value().render.kept_clips, 2U);
    EXPECT_GT(report.value().bytes, 240 * sacd::kFrameBytes * 2);

    const auto bytes = test::read_file(out);
    const std::span<const std::byte> span{reinterpret_cast<const std::byte*>(bytes.data()), bytes.size()};
    auto master = formats::decode_dsdiff(span);
    ASSERT_TRUE(master.ok()) << master.error().message;
    EXPECT_EQ(master.value().samples, 240 * sacd::kFrameBytes * 8);
    EXPECT_TRUE(std::equal(audio.channels[0].begin(), audio.channels[0].end(), master.value().channels[0].begin()));
    auto meta = formats::read_dsdiff_metadata(span);
    ASSERT_TRUE(meta.ok());
    EXPECT_EQ(meta.value().title, "Album");
    EXPECT_EQ(meta.value().artist, "Band");
    EXPECT_EQ(meta.value().master_id.rfind("ALBUM-D1-ST-", 0), 0U);
    ASSERT_EQ(meta.value().markers.size(), 4U);
    const u64 fs = formats::sacd_frame_samples(sacd::kSacdDsdRate);
    EXPECT_EQ(meta.value().markers[0].type, formats::DsdMarkType::program_start);
    EXPECT_EQ(meta.value().markers[1].text, "One");
    EXPECT_EQ(meta.value().markers[2].type, formats::DsdMarkType::index);
    EXPECT_EQ(meta.value().markers[2].position, 75 * fs);
    EXPECT_EQ(meta.value().markers[3].position, 150 * fs);
    EXPECT_EQ(meta.value().markers[3].text, "Two");
}

/// A DST master has one DST frame for each SACD frame, and the frames decode to the bits of the plain master.
TEST(DsdProject, WritesADstMaster) {
    test::TestDir dir;
    const auto dsf = dir.path() / "One.dsf";
    write_dsf(dsf, 90);
    auto p = sacd::new_project("Album");
    p.discs[0].image_name = "ALBUM";
    auto& area = *p.discs[0].stereo;
    ASSERT_TRUE(add_dsd_files(p, area, {dsf}).ok());
    const auto plain = dir.path() / "plain.dff";
    const auto dst = dir.path() / "dst.dff";
    ASSERT_TRUE(write_dsd_master(p, p.discs[0], area, plain).ok());
    auto r = write_dsd_master(p, p.discs[0], area, dst, DsdMasterOptions{true});
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_EQ(r.value().coded_frames + r.value().plain_frames, 90U);
    EXPECT_GT(r.value().coded_frames, 0U);
    EXPECT_LT(r.value().bytes, std::filesystem::file_size(plain));

    auto audio = formats::read_dsd(plain);
    ASSERT_TRUE(audio.ok());
    std::ifstream in(dst, std::ios::binary);
    std::vector<char> raw((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    const auto bytes = std::as_bytes(std::span(raw));
    auto frames = formats::read_dst_frames(bytes);
    ASSERT_TRUE(frames.ok()) << frames.error().message;
    ASSERT_EQ(frames.value().size(), 90U);
    auto meta = formats::read_dsdiff_metadata(bytes);
    ASSERT_TRUE(meta.ok());
    EXPECT_FALSE(meta.value().markers.empty());
    dsp::DstDecoder decoder(2);
    std::vector<u8> out(decoder.output_bytes());
    for (usize f = 0; f < 90; ++f) {
        const auto& frame = frames.value()[f];
        ASSERT_TRUE(decoder.decode(std::span(reinterpret_cast<const u8*>(frame.data()), frame.size()), out).ok());
        for (usize k = 0; k < sacd::kFrameBytes; ++k) {
            for (usize c = 0; c < 2; ++c) {
                ASSERT_EQ(out[k * 2 + c], audio.value().channels[c][f * sacd::kFrameBytes + k]) << "frame " << f;
            }
        }
    }
}

/// Bad files change nothing; a project with errors, a cancel or a failed render leave no master.
TEST(DsdProject, RefusesBadInput) {
    test::TestDir dir;
    const auto dsf = dir.path() / "One.dsf";
    write_dsf(dsf, 150);
    auto p = sacd::new_project("Album");
    auto& area = *p.discs[0].stereo;
    EXPECT_FALSE(add_dsd_files(p, area, {dsf, dir.path() / "missing.wav"}).ok());
    EXPECT_TRUE(area.clips.empty());
    ASSERT_TRUE(add_dsd_files(p, area, {dsf}).ok());

    const auto out = dir.path() / "master.dff";
    auto r = write_dsd_master(p, p.discs[0], area, out);
    ASSERT_FALSE(r.ok());
    EXPECT_NE(r.error().message.find("image name"), std::string::npos);
    p.discs[0].image_name = "ALBUM";
    std::atomic<bool> cancel{true};
    EXPECT_EQ(write_dsd_master(p, p.discs[0], area, out, {}, &cancel).error().code, ErrorCode::conflict);
    EXPECT_FALSE(std::filesystem::exists(out));
    EXPECT_FALSE(std::filesystem::exists(dir.path() / "master.dff.part"));

    EXPECT_EQ(find_dsd_disc(p, 1), &p.discs[0]);
    EXPECT_EQ(find_dsd_disc(p, 2), nullptr);
    EXPECT_EQ(dsd_area(p.discs[0], false), &*p.discs[0].stereo);
    EXPECT_EQ(dsd_area(p.discs[0], true), nullptr);
}

/// The PCM reader gives the asked frames at the rate of PCM to DSD, from a place in the file.
TEST(DsdProject, ReadsPcmClips) {
    test::TestDir dir;
    const auto wav = dir.path() / "master.wav";
    write_wav(wav, 150, 48'000);
    auto block = dsd_pcm_reader()(wav.string(), 75, 30);
    ASSERT_TRUE(block.ok()) << block.error().message;
    EXPECT_EQ(block.value().sample_rate, 88'200U);
    EXPECT_EQ(block.value().channels, 2U);
    EXPECT_EQ(block.value().samples.size(), 30U * 1176U * 2U);
    f64 peak = 0;
    for (const f32 s : block.value().samples) {
        peak = std::max(peak, static_cast<f64>(std::abs(s)));
    }
    EXPECT_NEAR(peak, 0.25, 0.01);
    auto clip = dsd_clip_reader()({1, wav.string(), 0, 20, 0.0F, 0, 0, dsp::FadeCurve::linear}, 2);
    ASSERT_TRUE(clip.ok()) << clip.error().message;
    EXPECT_EQ(clip.value()[0].size(), 20 * sacd::kFrameBytes);
}

}  // namespace
}  // namespace dc::dub
