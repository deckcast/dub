// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <gtest/gtest.h>

#include <deckcast/cd/ddp.hpp>
#include <deckcast/dsp/dsd.hpp>
#include <deckcast/dsp/dst.hpp>
#include <deckcast/formats/cue.hpp>
#include <deckcast/formats/dsd.hpp>
#include <deckcast/fs/block_source.hpp>
#include <deckcast/fs/sacd.hpp>
#include <deckcast/tags/tags.hpp>

#include <cmath>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <numbers>
#include <vector>

#include "deckcast/dub/dsd_project.hpp"
#include "deckcast/dub/sacd_outputs.hpp"
#include "test_dir.hpp"

namespace dc::dub {
namespace {

/// Writes a DSF file of sines for a number of SACD frames (channel c at 500 × (c + 1) Hz, 0.25) and gives its audio.
formats::DsdAudio write_dsf(const std::filesystem::path& file, u64 frames, u32 channels = 2) {
    constexpr u32 rate = 88'200;
    const u64 n = frames * rate / sacd::kFramesPerSecond;
    std::vector<f32> pcm(n * channels);
    for (u64 i = 0; i < n; ++i) {
        for (u32 c = 0; c < channels; ++c) {
            pcm[i * channels + c] = static_cast<f32>(
                0.25 * std::sin(2.0 * std::numbers::pi * 500.0 * (c + 1) * static_cast<f64>(i) / rate));
        }
    }
    auto conv = dsp::PcmToDsd::make(rate, sacd::kSacdDsdRate, channels);
    formats::DsdAudio audio;
    audio.channels.resize(channels);
    conv.value().process(pcm, audio.channels);
    conv.value().finish(audio.channels);
    audio.samples = frames * sacd::kFrameBytes * 8;
    for (auto& ch : audio.channels) {
        ch.resize(frames * sacd::kFrameBytes, 0x69);
    }
    EXPECT_TRUE(formats::write_dsf(file, audio).ok());
    return audio;
}

/// Makes a project of one disc with a stereo area of two tracks (first and second frames long) from two DSF files,
/// with text.
sacd::Project stereo_project(const test::TestDir& dir, u64 first = 300, u64 second = 375) {
    write_dsf(dir.path() / "One.dsf", first);
    write_dsf(dir.path() / "Two.dsf", second);
    auto p = sacd::new_project("Signal Orange");
    sacd::set_text(p.texts, 0, sacd::TextType::performer, "The DeckCast Band");
    p.discs[0].image_name = "SIGNAL_ORANGE";
    p.discs[0].catalog = "1234567890123";
    auto& area = *p.discs[0].stereo;
    EXPECT_TRUE(add_dsd_files(p, area, {dir.path() / "One.dsf", dir.path() / "Two.dsf"}).ok());
    sacd::set_text(area.texts, 0, sacd::TextType::title, "Stereo");
    area.tracks[0].isrc = "ZZDC02600001";
    sacd::set_text(area.tracks[1].texts, 0, sacd::TextType::songwriter, "A. Writer");
    return p;
}

/// The image has a plain stereo area and a DST 6-channel area; the DST frames decode to the bits of the files.
TEST(SacdOutputs, WritesAnImageWithDst) {
    test::TestDir dir;
    auto p = stereo_project(dir, 75, 90);
    const auto mc1 = write_dsf(dir.path() / "Mc1.dsf", 75, 6);
    write_dsf(dir.path() / "Mc2.dsf", 90, 6);
    sacd::Area mc;
    mc.kind = sacd::AreaKind::six;
    ASSERT_TRUE(add_dsd_files(p, mc, {dir.path() / "Mc1.dsf", dir.path() / "Mc2.dsf"}).ok());
    sacd::set_text(mc.texts, 0, sacd::TextType::title, "5.1");
    for (auto& t : mc.tracks) {
        t.groups = sacd::area_groups(sacd::AreaKind::six);
    }
    for (usize i = 0; i < 2; ++i) {
        mc.tracks[i].texts = p.discs[0].stereo->tracks[i].texts;
        mc.tracks[i].isrc = p.discs[0].stereo->tracks[i].isrc;
    }
    p.discs[0].multichannel = mc;

    const auto iso = dir.path() / "album.iso";
    auto r = write_sacd_disc_image(p, p.discs[0], iso);
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_TRUE(r.value().image.multichannel.dst);
    EXPECT_FALSE(r.value().image.stereo.dst);
    EXPECT_EQ(r.value().coded_frames, 165U);
    EXPECT_LT(r.value().image.multichannel.frame_bytes, 165U * 6U * sacd::kFrameBytes * 7U / 10U);
    EXPECT_FALSE(std::filesystem::exists(dir.path() / "album.iso.part"));

    auto source = fs::FileSource::open(iso, 2048);
    ASSERT_TRUE(source.ok()) << source.error().message;
    auto disc = fs::read_sacd(*source.value());
    ASSERT_TRUE(disc.ok()) << disc.error().message;
    ASSERT_TRUE(disc.value().multichannel.has_value());
    const auto& area = *disc.value().multichannel;
    EXPECT_EQ(area.format, fs::SacdFrameFormat::dst);
    auto frames = fs::read_sacd_frames(*source.value(), disc.value(), area, 0, 10);
    ASSERT_TRUE(frames.ok()) << frames.error().message;
    ASSERT_EQ(frames.value().size(), 10U);
    dsp::DstDecoder decoder(6);
    std::vector<u8> out(decoder.output_bytes());
    for (u64 f = 0; f < 10; ++f) {
        ASSERT_TRUE(decoder.decode(frames.value()[f].bytes, out).ok());
        for (u64 k = 0; k < sacd::kFrameBytes; k += 97) {
            for (u32 c = 0; c < 6; ++c) {
                ASSERT_EQ(out[k * 6 + c], mc1.channels[c][f * sacd::kFrameBytes + k]) << "frame " << f;
            }
        }
    }
}

/// The CD layer has one WAV file of whole sectors for each track, a CUE sheet with the text and a DDP fileset.
TEST(SacdOutputs, WritesTheCdLayer) {
    test::TestDir dir;
    const auto p = stereo_project(dir);
    CdLayerSettings settings;
    settings.output_dir = dir.path() / "cd";
    settings.ddp_dir = dir.path() / "ddp";
    auto r = write_sacd_cd_layer(p, p.discs[0], settings);
    ASSERT_TRUE(r.ok()) << r.error().message;
    EXPECT_EQ(r.value().sectors, 675U);
    EXPECT_EQ(r.value().clipped, 0U);
    ASSERT_EQ(r.value().tracks.size(), 2U);
    EXPECT_EQ(r.value().tracks[0].filename(), "01 One.wav");
    EXPECT_EQ(std::filesystem::file_size(r.value().tracks[0]), 44U + 300U * 2352U);
    EXPECT_EQ(std::filesystem::file_size(r.value().tracks[1]), 44U + 375U * 2352U);

    std::ifstream in(r.value().tracks[0], std::ios::binary);
    const std::vector<char> wav{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    f64 peak = 0;
    for (usize i = 44 + 2352 * 75; i + 1 < wav.size(); i += 2) {
        const auto v = static_cast<s16>(static_cast<u16>(static_cast<u8>(wav[i])) |
                                        static_cast<u16>(static_cast<u16>(static_cast<u8>(wav[i + 1])) << 8U));
        peak = std::max(peak, std::abs(static_cast<f64>(v)) / 32768.0);
    }
    EXPECT_GT(peak, 0.2);
    EXPECT_LT(peak, 0.6);

    auto cue = formats::read_cue(r.value().cue);
    ASSERT_TRUE(cue.ok()) << cue.error().message;
    EXPECT_EQ(cue.value().catalog, "1234567890123");
    EXPECT_EQ(cue.value().title, "Signal Orange");
    ASSERT_EQ(cue.value().files.size(), 2U);
    EXPECT_EQ(cue.value().files[0].tracks[0].isrc, "ZZDC02600001");
    EXPECT_EQ(cue.value().files[1].tracks[0].songwriter, "A. Writer");

    auto ddp = cd::read_ddp(dir.path() / "ddp");
    ASSERT_TRUE(ddp.ok()) << ddp.error().message;
    ASSERT_EQ(ddp.value().layout.tracks.size(), 2U);
    EXPECT_EQ(ddp.value().layout.tracks[1].sectors, 375);
    EXPECT_EQ(ddp.value().layout.mcn, "1234567890123");
    ASSERT_TRUE(ddp.value().layout.cd_text.has_value());
    auto sums = cd::verify_ddp_checksums(dir.path() / "ddp");
    ASSERT_TRUE(sums.ok());
    for (const auto& s : sums.value()) {
        EXPECT_TRUE(s.ok) << s.file;
    }
}

/// The CD layer refuses short tracks, a disc without a stereo area and files that exist.
TEST(SacdOutputs, RefusesBadCdLayers) {
    test::TestDir dir;
    auto p = stereo_project(dir);
    CdLayerSettings settings;
    settings.output_dir = dir.path() / "cd";
    ASSERT_TRUE(write_sacd_cd_layer(p, p.discs[0], settings).ok());
    EXPECT_EQ(write_sacd_cd_layer(p, p.discs[0], settings).error().code, ErrorCode::conflict);

    auto& area = *p.discs[0].stereo;
    area.tracks[1].start = 200;
    area.tracks[1].length = 475;
    settings.overwrite = true;
    EXPECT_EQ(write_sacd_cd_layer(p, p.discs[0], settings).error().code, ErrorCode::invalid_argument);

    p.discs[0].stereo.reset();
    EXPECT_EQ(write_sacd_cd_layer(p, p.discs[0], settings).error().code, ErrorCode::invalid_argument);
}

/// The audio DVD has a DSF file with an ID3v2.3 tag for each track of each area, with the DSD bits of the clips, and
/// an image of the album folder. A second run does not replace the files.
TEST(SacdOutputs, WritesTheAudioDvd) {
    test::TestDir dir;
    auto p = stereo_project(dir, 75, 90);
    const auto mc1 = write_dsf(dir.path() / "Mc1.dsf", 75, 6);
    sacd::Area mc;
    mc.kind = sacd::AreaKind::six;
    ASSERT_TRUE(add_dsd_files(p, mc, {dir.path() / "Mc1.dsf"}).ok());
    sacd::set_text(mc.texts, 0, sacd::TextType::title, "5.1");
    mc.tracks[0].groups = sacd::area_groups(sacd::AreaKind::six);
    p.discs[0].multichannel = std::move(mc);
    p.date = sacd::Date{2026, 12, 22};

    AudioDvdSettings settings;
    settings.output_dir = dir.path() / "dvd";
    settings.iso = dir.path() / "dvd.iso";
    auto r = write_sacd_audio_dvd(p, p.discs[0], settings);
    ASSERT_TRUE(r.ok()) << r.error().message;
    const auto& report = r.value();
    EXPECT_EQ(report.album_dir, dir.path() / "dvd" / "Signal Orange");
    ASSERT_EQ(report.stereo.size(), 2U);
    ASSERT_EQ(report.multichannel.size(), 1U);
    EXPECT_EQ(report.stereo[1], report.album_dir / "Stereo" / "02 - Two.dsf");
    EXPECT_EQ(report.multichannel[0], report.album_dir / "Multichannel" / "01 - Mc1.dsf");

    auto one = formats::read_dsd(report.stereo[0]);
    ASSERT_TRUE(one.ok()) << one.error().message;
    auto source = formats::read_dsd(dir.path() / "One.dsf");
    ASSERT_TRUE(source.ok());
    EXPECT_EQ(one.value().channels, source.value().channels) << "a clip with no edits keeps its DSD bits";
    auto six = formats::read_dsd(report.multichannel[0]);
    ASSERT_TRUE(six.ok());
    EXPECT_EQ(six.value().channels, mc1.channels);

    std::vector<char> head(96);
    {
        std::ifstream in(report.multichannel[0], std::ios::binary);
        in.read(head.data(), 96);
    }  // Windows cannot replace a file that is open, and the last run below replaces it.
    auto info = formats::probe_dsd(std::as_bytes(std::span(head)));
    ASSERT_TRUE(info.ok());
    EXPECT_EQ(info.value().dsf_channel_type, 7U) << "5.1";
    EXPECT_NE(info.value().metadata_offset, 0U);

    auto tags = tags::read_tags(report.stereo[0]);
    ASSERT_TRUE(tags.ok()) << tags.error().message;
    EXPECT_EQ(tags.value().title, "One");
    EXPECT_EQ(tags.value().artist, "The DeckCast Band");
    EXPECT_EQ(tags.value().album, "Signal Orange");
    EXPECT_EQ(tags.value().album_artist, "The DeckCast Band");
    EXPECT_EQ(tags.value().isrc, "ZZDC02600001");
    EXPECT_EQ(tags.value().track_number, 1);
    EXPECT_EQ(tags.value().track_total, 2);

    ASSERT_TRUE(report.iso.has_value());
    EXPECT_EQ(std::filesystem::file_size(*report.iso), report.iso_bytes);
    EXPECT_GT(report.iso_bytes, report.bytes);
    EXPECT_FALSE(report.dual_layer);

    auto again = write_sacd_audio_dvd(p, p.discs[0], settings);
    ASSERT_FALSE(again.ok());
    EXPECT_EQ(again.error().code, ErrorCode::conflict);
    settings.overwrite = true;
    settings.iso.reset();
    auto replaced = write_sacd_audio_dvd(p, p.discs[0], settings);
    EXPECT_TRUE(replaced.ok()) << replaced.error().message;
    EXPECT_EQ(audio_dvd_track_name(3, ""), "03.dsf");
    EXPECT_EQ(audio_dvd_track_name(12, "A/B").find('/'), std::string::npos);
}

}  // namespace
}  // namespace dc::dub
