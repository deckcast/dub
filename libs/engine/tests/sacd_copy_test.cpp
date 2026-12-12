// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <gtest/gtest.h>

#include <deckcast/base/types.hpp>
#include <deckcast/formats/dsd.hpp>
#include <deckcast/fs/block_source.hpp>
#include <deckcast/tags/tags.hpp>

#include <algorithm>
#include <atomic>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "deckcast/dub/sacd_copy.hpp"
#include "sacd_image.hpp"
#include "test_dir.hpp"

namespace dc::dub {
namespace {

using fs::test::SacdTestDisc;
using fs::test::SacdTestTrack;

/// Gives a stereo image of two tracks of 150 and 80 frames with text and ISRCs.
SacdTestDisc two_tracks() {
    SacdTestDisc d;
    d.tracks.push_back({150, "Signal Orange", "The DeckCast Band", "ZZDC02600001"});
    d.tracks.push_back({80, "Neon", "Vox", "ZZDC02600002"});
    return d;
}

/// Gives the settings of a copy into a folder.
SacdCopySettings settings_for(const std::filesystem::path& dir, SacdOutput output) {
    SacdCopySettings s;
    s.output_dir = dir;
    s.output = output;
    return s;
}

/// Checks that each byte of each channel of a track is the byte of the test image.
void expect_track_bytes(const formats::DsdAudio& audio, u32 first_frame, u32 frames, u32 channels) {
    ASSERT_EQ(audio.channel_count(), channels);
    ASSERT_EQ(audio.samples, u64{frames} * fs::kSacdFrameBytes * 8);
    for (u32 c = 0; c < channels; ++c) {
        for (u32 f = 0; f < frames; ++f) {
            for (u32 k = 0; k < fs::kSacdFrameBytes; ++k) {
                if (audio.channels[c][static_cast<usize>(f) * fs::kSacdFrameBytes + k] !=
                    fs::test::test_dsd_byte(first_frame + f, k, c)) {
                    FAIL() << "channel " << c << " frame " << f << " byte " << k;
                }
            }
        }
    }
}

/// Checks the album data: the album text, the date and the text and ISRC of each track.
TEST(SacdCopy, AlbumFromTheImage) {
    fs::MemorySource src(fs::test::build_sacd(two_tracks()), 2048);
    auto disc = fs::read_sacd(src);
    ASSERT_TRUE(disc.ok()) << disc.error().message;
    const auto album = sacd_album(disc.value(), *disc.value().stereo);
    EXPECT_EQ(album.title, "Rip. Tag. Mix. Sing. Cast.");
    EXPECT_EQ(album.artist, "The DeckCast Band");
    EXPECT_EQ(album.date, "2026-12-12");
    ASSERT_EQ(album.tracks.size(), 2U);
    EXPECT_EQ(album.tracks[0].title, "Signal Orange");
    EXPECT_TRUE(album.tracks[0].artist.empty());
    EXPECT_EQ(album.tracks[1].artist, "Vox");
    EXPECT_EQ(album.tracks[1].isrc, "ZZDC02600002");
}

/// Checks DSF and DSDIFF copies of a plain stereo area: the bits of each track do not change, and the DSDIFF file
/// has the track title and a start marker.
TEST(SacdCopy, PlainAreaToDsfAndDsdiff) {
    for (const auto output : {SacdOutput::dsf, SacdOutput::dsdiff}) {
        SCOPED_TRACE(to_string(output));
        test::TestDir dir;
        fs::MemorySource src(fs::test::build_sacd(two_tracks()), 2048);
        std::vector<f64> seen;
        auto report = copy_sacd(src, settings_for(dir.path(), output), [&](int, f64 p) { seen.push_back(p); });
        ASSERT_TRUE(report.ok()) << report.error().message;
        ASSERT_EQ(report.value().tracks.size(), 2U);
        EXPECT_FALSE(report.value().dst);
        EXPECT_FALSE(seen.empty());
        EXPECT_EQ(seen.back(), 1.0);
        const auto& t1 = report.value().tracks[0];
        const auto& t2 = report.value().tracks[1];
        EXPECT_EQ(t1.output.filename(), output == SacdOutput::dsf ? "01 Signal Orange.dsf" : "01 Signal Orange.dff");
        EXPECT_EQ(t1.missing_frames, 0U);
        auto a1 = formats::read_dsd(t1.output);
        ASSERT_TRUE(a1.ok()) << a1.error().message;
        expect_track_bytes(a1.value(), 0, 150, 2);
        auto a2 = formats::read_dsd(t2.output);
        ASSERT_TRUE(a2.ok()) << a2.error().message;
        expect_track_bytes(a2.value(), 150, 80, 2);
        if (output == SacdOutput::dsdiff) {
            std::ifstream in(t2.output, std::ios::binary);
            std::vector<char> c((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
            std::vector<std::byte> bytes(c.size());
            std::memcpy(bytes.data(), c.data(), c.size());
            auto meta = formats::read_dsdiff_metadata(bytes);
            ASSERT_TRUE(meta.ok());
            EXPECT_EQ(meta.value().title, "Neon");
            EXPECT_EQ(meta.value().artist, "Vox");
            ASSERT_EQ(meta.value().markers.size(), 1U);
            EXPECT_EQ(meta.value().markers[0].type, formats::DsdMarkType::track_start);
        }
    }
}

/// Checks a multi-channel area: six channels, one track selected.
TEST(SacdCopy, MultichannelTrack) {
    SacdTestDisc d = two_tracks();
    d.channels = 6;
    d.multichannel = true;
    d.area_description = "Multi-channel";
    test::TestDir dir;
    fs::MemorySource src(fs::test::build_sacd(d), 2048);
    auto settings = settings_for(dir.path(), SacdOutput::dsdiff);
    auto stereo = copy_sacd(src, settings);
    ASSERT_FALSE(stereo.ok());
    EXPECT_EQ(stereo.error().code, ErrorCode::not_found);
    settings.multichannel = true;
    settings.tracks = {2};
    auto report = copy_sacd(src, settings);
    ASSERT_TRUE(report.ok()) << report.error().message;
    ASSERT_EQ(report.value().tracks.size(), 1U);
    auto audio = formats::read_dsd(report.value().tracks[0].output);
    ASSERT_TRUE(audio.ok()) << audio.error().message;
    expect_track_bytes(audio.value(), 150, 80, 6);
}

/// Checks a DST area: DSDIFF keeps each DST frame of the track; DSF and FLAC are not possible.
TEST(SacdCopy, DstAreaToDsdiff) {
    SacdTestDisc d;
    d.dst = true;
    d.tracks.push_back({3, "One", "", ""});
    d.tracks.push_back({2, "Two", "", ""});
    for (u32 f = 0; f < 5; ++f) {
        std::vector<u8> frame(100 + f * 37);
        for (usize i = 0; i < frame.size(); ++i) {
            frame[i] = static_cast<u8>((i * 13 + f * 7 + 1) | 0x80U);
        }
        d.dst_frames.push_back(std::move(frame));
    }
    test::TestDir dir;
    fs::MemorySource src(fs::test::build_sacd(d), 2048);
    // These frames are not real DST: a decoded copy counts them as bad frames and writes silence.
    auto decoded = copy_sacd(src, settings_for(dir.path() / "dsf", SacdOutput::dsf));
    ASSERT_TRUE(decoded.ok()) << decoded.error().message;
    EXPECT_EQ(decoded.value().tracks[0].bad_frames, 3U);
    EXPECT_EQ(decoded.value().tracks[1].bad_frames, 2U);
    auto report = copy_sacd(src, settings_for(dir.path(), SacdOutput::dsdiff));
    ASSERT_TRUE(report.ok()) << report.error().message;
    EXPECT_TRUE(report.value().dst);
    ASSERT_EQ(report.value().tracks.size(), 2U);
    std::ifstream in(report.value().tracks[1].output, std::ios::binary);
    std::vector<char> c((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    std::vector<std::byte> bytes(c.size());
    std::memcpy(bytes.data(), c.data(), c.size());
    auto frames = formats::read_dst_frames(bytes);
    ASSERT_TRUE(frames.ok()) << frames.error().message;
    ASSERT_EQ(frames.value().size(), 2U);
    for (usize i = 0; i < 2; ++i) {
        const auto& want = d.dst_frames[3 + i];
        ASSERT_EQ(frames.value()[i].size(), want.size());
        EXPECT_TRUE(std::equal(want.begin(), want.end(), frames.value()[i].begin(),
                               [](u8 a, std::byte b) { return a == std::to_integer<u8>(b); }));
    }
}

/// Reads a file of the DST test vectors of core.
std::vector<u8> dst_vector(const std::string& name) {
    std::ifstream in(std::filesystem::path(DUB_DST_VECTORS) / name, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

/// Checks that a DST area with real DST frames (three frames of a 1 kHz sine) decodes to DSF and FLAC, and that the
/// DSF file has the decoded DSD of the vectors, byte for byte.
TEST(SacdCopy, DstAreaDecodesToDsfAndFlac) {
    const auto dst = dst_vector("v03_sine1k_2ch_3frames.dst");
    const auto dsd = dst_vector("v03_sine1k_2ch_3frames.dsd");
    ASSERT_EQ(dst.size(), 3153U + 3190U + 3186U);
    ASSERT_EQ(dsd.size(), 3U * 2U * fs::kSacdFrameBytes);
    SacdTestDisc d;
    d.dst = true;
    d.tracks.push_back({3, "Sine", "", ""});
    usize at = 0;
    for (const usize size : {3153U, 3190U, 3186U}) {
        d.dst_frames.emplace_back(dst.begin() + static_cast<std::ptrdiff_t>(at),
                                  dst.begin() + static_cast<std::ptrdiff_t>(at + size));
        at += size;
    }
    test::TestDir dir;
    fs::MemorySource src(fs::test::build_sacd(d), 2048);
    auto report = copy_sacd(src, settings_for(dir.path(), SacdOutput::dsf));
    ASSERT_TRUE(report.ok()) << report.error().message;
    EXPECT_EQ(report.value().tracks[0].bad_frames, 0U);
    EXPECT_EQ(report.value().tracks[0].missing_frames, 0U);
    auto audio = formats::read_dsd(report.value().tracks[0].output);
    ASSERT_TRUE(audio.ok()) << audio.error().message;
    ASSERT_EQ(audio.value().channel_count(), 2U);
    for (u32 c = 0; c < 2; ++c) {
        for (usize k = 0; k < 3 * fs::kSacdFrameBytes; ++k) {
            if (audio.value().channels[c][k] != dsd[k * 2 + c]) {
                FAIL() << "channel " << c << " byte " << k;
            }
        }
    }
    auto flac = copy_sacd(src, settings_for(dir.path() / "flac", SacdOutput::flac));
    ASSERT_TRUE(flac.ok()) << flac.error().message;
    EXPECT_EQ(flac.value().tracks[0].bad_frames, 0U);
}

/// Checks the FLAC copy: 24-bit files at the PCM rate, with the tags of the image, and the length of the track.
TEST(SacdCopy, PlainAreaToFlac) {
    test::TestDir dir;
    fs::MemorySource src(fs::test::build_sacd(two_tracks()), 2048);
    auto settings = settings_for(dir.path(), SacdOutput::flac);
    settings.pcm_rate = 44100;
    EXPECT_EQ(copy_sacd(src, settings).error().code, ErrorCode::invalid_argument);
    settings.pcm_rate = 88200;
    auto report = copy_sacd(src, settings);
    ASSERT_TRUE(report.ok()) << to_string(report.error().code) << ": " << report.error().message;
    const auto& t2 = report.value().tracks[1];
    EXPECT_EQ(t2.output.extension(), ".flac");
    auto file = tags::read_file(t2.output);
    ASSERT_TRUE(file.ok()) << file.error().message;
    EXPECT_EQ(file.value().properties.sample_rate, 88200);
    EXPECT_EQ(file.value().properties.bits_per_sample, 24);
    EXPECT_EQ(file.value().properties.channels, 2);
    EXPECT_NEAR(static_cast<f64>(file.value().properties.length_ms), 80.0 * 1000.0 / 75.0, 20.0);
    EXPECT_EQ(file.value().tags.title, "Neon");
    EXPECT_EQ(file.value().tags.artist, "Vox");
    EXPECT_EQ(file.value().tags.album, "Rip. Tag. Mix. Sing. Cast.");
    EXPECT_EQ(file.value().tags.isrc, "ZZDC02600002");
}

/// Checks the errors: a track that is not in the area, a file that exists, a cancel, and an image that is not SACD.
TEST(SacdCopy, Errors) {
    test::TestDir dir;
    fs::MemorySource src(fs::test::build_sacd(two_tracks()), 2048);
    auto settings = settings_for(dir.path(), SacdOutput::dsf);
    settings.tracks = {3};
    EXPECT_EQ(copy_sacd(src, settings).error().code, ErrorCode::invalid_argument);
    settings.tracks = {1};
    ASSERT_TRUE(copy_sacd(src, settings).ok());
    EXPECT_EQ(copy_sacd(src, settings).error().code, ErrorCode::conflict);
    settings.overwrite = true;
    EXPECT_TRUE(copy_sacd(src, settings).ok());

    std::atomic<bool> cancel{false};
    settings.tracks = {2};
    auto cancelled = copy_sacd(src, settings, [&](int, f64) { cancel = true; }, &cancel);
    ASSERT_FALSE(cancelled.ok());
    EXPECT_EQ(cancelled.error().code, ErrorCode::conflict);
    const auto two = dir.path() / "The DeckCast Band";
    for (const auto& e : std::filesystem::recursive_directory_iterator(two)) {
        EXPECT_EQ(e.path().string().find("02 Neon"), std::string::npos) << e.path();
    }

    fs::MemorySource empty(std::vector<u8>(600 * 2048, 0), 2048);
    EXPECT_EQ(copy_sacd(empty, settings).error().code, ErrorCode::parse);
    EXPECT_EQ(copy_sacd_file(dir.path() / "none.iso", settings).error().code, ErrorCode::not_found);
}

/// Checks that read_sacd_file() reads the TOCs of an image file, and fails for a missing file.
TEST(SacdCopy, ReadsTheImageFile) {
    test::TestDir dir;
    const auto image = dir.path() / "disc.iso";
    const auto bytes = fs::test::build_sacd(two_tracks());
    {
        std::ofstream out(image, std::ios::binary);
        out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    }
    auto disc = read_sacd_file(image);
    ASSERT_TRUE(disc.ok()) << disc.error().message;
    ASSERT_TRUE(disc.value().stereo.has_value());
    EXPECT_EQ(disc.value().stereo->tracks.size(), 2U);
    EXPECT_EQ(read_sacd_file(dir.path() / "none.iso").error().code, ErrorCode::not_found);
}

}  // namespace
}  // namespace dc::dub
