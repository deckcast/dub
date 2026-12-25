// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <gtest/gtest.h>

#include <deckcast/base/types.hpp>
#include <deckcast/cd/cdtext.hpp>
#include <deckcast/cd/dpm.hpp>
#include <deckcast/fs/disc_image.hpp>
#include "core_discs.hpp"
#include "deckcast/dub/disc_image.hpp"
#include "test_dir.hpp"

#include <atomic>

namespace dc::dub {
namespace {

using test::RawDisc;
using test::sector_byte;
using test::TestDir;

/// Gives the sync pattern and the header of a data sector with a mode.
std::vector<u8> data_header(u8 mode) {
    std::vector<u8> h(16, 0xFF);
    h[0] = 0;
    h[11] = 0;
    h[12] = 0;
    h[13] = 2;
    h[14] = 0;
    h[15] = mode;
    return h;
}

/// Makes the disc facts of one CD-i data track of sectors sectors.
DiscInfo cd_i_disc(s32 sectors) {
    DiscInfo disc;
    cd::TocTrack t;
    t.number = 1;
    t.audio = false;
    disc.toc.tracks.push_back(t);
    disc.toc.leadout = sectors;
    disc.toc.disc_type = cd::DiscType::cd_i;
    return disc;
}

/// Checks the bytes of the BIN file against the disc.
void expect_image(const std::filesystem::path& bin, const RawDisc& disc, s32 sectors) {
    const auto bytes = test::read_file(bin);
    ASSERT_EQ(bytes.size(), static_cast<usize>(sectors) * cd::sector_bytes);
    for (s32 s = 0; s < sectors; ++s) {
        const auto expected = disc.sector(s);
        ASSERT_EQ(
            std::memcmp(bytes.data() + static_cast<usize>(s) * cd::sector_bytes, expected.data(), expected.size()), 0)
            << "sector " << s;
    }
}

/// Checks the names of the track types and the mode of a data sector.
TEST(DiscImage, FindsTheSectorMode) {
    EXPECT_STREQ(cue_track_type(ImageTrackMode::audio), "AUDIO");
    EXPECT_STREQ(cue_track_type(ImageTrackMode::mode1), "MODE1/2352");
    EXPECT_STREQ(cue_track_type(ImageTrackMode::mode2), "MODE2/2352");
    EXPECT_EQ(data_sector_mode(data_header(2)), ImageTrackMode::mode2);
    EXPECT_EQ(data_sector_mode(data_header(1)), ImageTrackMode::mode1);
    std::vector<u8> no_sync(16, 0);
    no_sync[15] = 2;
    EXPECT_EQ(data_sector_mode(no_sync), ImageTrackMode::mode1);
}

/// Checks the image of a CD-i disc: the BIN, the SUB in channel form and the CUE sheet.
TEST(DiscImage, RipsACdiDisc) {
    TestDir dir;
    constexpr s32 kSectors = 200;
    RawDisc raw(kSectors);
    raw.set_header(0, data_header(2));
    std::vector<u8> sub(kSectors * 96);
    for (usize i = 0; i < sub.size(); ++i) {
        sub[i] = static_cast<u8>(i * 31U);
    }
    raw.set_subchannel(sub);
    ImageSettings settings;
    settings.bin = dir.path() / "disc.bin";
    std::vector<f64> steps;
    auto report = rip_image(raw, cd_i_disc(kSectors), {}, settings, [&](f64 p) { steps.push_back(p); });
    ASSERT_TRUE(report.ok()) << report.error().message;
    const auto& r = report.value();
    EXPECT_TRUE(r.secure());
    EXPECT_EQ(r.sectors, kSectors);
    EXPECT_EQ(r.extra_reads, 0);
    ASSERT_EQ(r.modes.size(), 1U);
    EXPECT_EQ(r.modes[0], ImageTrackMode::mode2);
    expect_image(r.bin, raw, kSectors);
    const auto sub_file = test::read_file(r.sub);
    ASSERT_EQ(sub_file.size(), sub.size());
    std::vector<u8> channels(96);
    cd::symbols_to_channels(std::span<const u8>(sub).first(96), channels);
    EXPECT_TRUE(std::equal(channels.begin(), channels.end(), sub_file.begin()));
    const auto cue = test::read_file(r.cue);
    EXPECT_EQ(std::string(cue.begin(), cue.end()), r.cue_text);
    EXPECT_NE(r.cue_text.find("REM DISCTYPE \"CD-i\"\r\n"), std::string::npos);
    EXPECT_NE(r.cue_text.find("FILE \"disc.bin\" BINARY\r\n  TRACK 01 MODE2/2352\r\n    INDEX 01 00:00:00\r\n"),
              std::string::npos);
    ASSERT_FALSE(steps.empty());
    EXPECT_DOUBLE_EQ(steps.back(), 1.0);
    EXPECT_FALSE(std::filesystem::exists(dir.path() / "disc.bin.part"));
}

/// Checks a mixed-mode disc: a data track, then audio tracks with a pregap, ISRCs and flags.
TEST(DiscImage, MixedModeCueSheet) {
    DiscInfo disc;
    cd::TocTrack data;
    data.number = 1;
    data.audio = false;
    cd::TocTrack a2;
    a2.number = 2;
    a2.lba = 1000;
    a2.copy_permitted = true;
    cd::TocTrack a3;
    a3.number = 3;
    a3.lba = 2000;
    disc.toc.tracks = {data, a2, a3};
    disc.toc.leadout = 3000;
    disc.pregaps = {150, 75};
    disc.isrcs = {"USAAA0000001", ""};
    disc.mcn = "0123456789012";
    AlbumMetadata album = empty_album(2, 2);
    album.title = "A \"Game\"";
    album.tracks[0].title = "Song";
    const auto cue = make_image_cue_sheet(
        disc, album, {ImageTrackMode::mode1, ImageTrackMode::audio, ImageTrackMode::audio}, "game.bin");
    EXPECT_EQ(cue,
              "CATALOG 0123456789012\r\n"
              "TITLE \"A 'Game'\"\r\n"
              "FILE \"game.bin\" BINARY\r\n"
              "  TRACK 01 MODE1/2352\r\n"
              "    INDEX 01 00:00:00\r\n"
              "  TRACK 02 AUDIO\r\n"
              "    TITLE \"Song\"\r\n"
              "    ISRC USAAA0000001\r\n"
              "    FLAGS DCP\r\n"
              "    INDEX 00 00:11:25\r\n"
              "    INDEX 01 00:13:25\r\n"
              "  TRACK 03 AUDIO\r\n"
              "    INDEX 00 00:25:50\r\n"
              "    INDEX 01 00:26:50\r\n");
}

/// Checks the re-reads: a sector that reads wrong once is good, a sector that reads different each
/// time is suspicious, and a sector that fails is zero.
TEST(DiscImage, ReReadsBadSectors) {
    TestDir dir;
    constexpr s32 kSectors = 64;
    RawDisc raw(kSectors);
    raw.wrong_reads(5, 1);
    raw.wrong_reads(20, -1);
    raw.fail_always(40);
    ImageSettings settings;
    settings.bin = dir.path() / "bad.bin";
    settings.write_sub = false;
    settings.max_reads = 4;
    auto report = rip_image(raw, cd_i_disc(kSectors), {}, settings);
    ASSERT_TRUE(report.ok()) << report.error().message;
    const auto& r = report.value();
    EXPECT_FALSE(r.secure());
    EXPECT_EQ(r.suspicious, (std::vector<s32>{20}));
    EXPECT_EQ(r.unreadable, (std::vector<s32>{40}));
    EXPECT_GT(r.extra_reads, 0);
    EXPECT_TRUE(r.sub.empty());
    EXPECT_FALSE(std::filesystem::exists(dir.path() / "bad.sub"));
    const auto bytes = test::read_file(r.bin);
    ASSERT_EQ(bytes.size(), static_cast<usize>(kSectors) * cd::sector_bytes);
    const auto good = raw.sector(5);
    EXPECT_EQ(std::memcmp(bytes.data() + 5 * cd::sector_bytes, good.data(), good.size()), 0);
    for (usize i = 0; i < cd::sector_bytes; ++i) {
        ASSERT_EQ(bytes[40 * cd::sector_bytes + i], 0);
    }
}

/// Checks that one read is enough when min_equal_reads is 1.
TEST(DiscImage, OneReadMode) {
    TestDir dir;
    RawDisc raw(100);
    ImageSettings settings;
    settings.bin = dir.path() / "fast.bin";
    settings.min_equal_reads = 1;
    settings.block_sectors = 25;
    auto report = rip_image(raw, cd_i_disc(100), {}, settings);
    ASSERT_TRUE(report.ok());
    EXPECT_EQ(raw.reads(), 5);  // The probe of the sub-channel, then four blocks.
    expect_image(report.value().bin, raw, 100);
}

/// Makes the disc facts of an enhanced CD: an audio track of 300 sectors, then a data track in session 2 at 12000.
DiscInfo enhanced_disc() {
    DiscInfo disc;
    cd::TocTrack a1;
    a1.number = 1;
    cd::TocTrack d2;
    d2.number = 2;
    d2.session = 2;
    d2.audio = false;
    d2.lba = 12000;
    disc.toc.tracks = {a1, d2};
    disc.toc.leadout = 13000;
    disc.toc.session_leadouts = {300, 13000};
    return disc;
}

/// Checks that an enhanced CD gives all sessions: the BIN holds them one after the other, and the CUE sheet gives
/// the sessions and the gap between them.
TEST(DiscImage, RipsAllSessions) {
    TestDir dir;
    RawDisc raw(13000);
    raw.set_header(12000, data_header(2));
    ImageSettings settings;
    settings.bin = dir.path() / "enhanced.bin";
    settings.write_sub = false;
    auto report = rip_image(raw, enhanced_disc(), {}, settings);
    ASSERT_TRUE(report.ok()) << report.error().message;
    const auto& r = report.value();
    EXPECT_EQ(r.sectors, 1300);
    EXPECT_EQ(r.sessions, (std::vector<std::pair<s32, s32>>{{0, 300}, {12000, 1000}}));
    ASSERT_EQ(r.modes.size(), 2U);
    EXPECT_EQ(r.modes[1], ImageTrackMode::mode2);
    const auto bytes = test::read_file(r.bin);
    ASSERT_EQ(bytes.size(), 1300U * cd::sector_bytes);
    for (const auto& [lba, file] :
         {std::pair{0, 0}, std::pair{299, 299}, std::pair{12000, 300}, std::pair{12999, 1299}}) {
        const auto expected = raw.sector(lba);
        EXPECT_EQ(
            std::memcmp(bytes.data() + static_cast<usize>(file) * cd::sector_bytes, expected.data(), expected.size()),
            0)
            << "sector " << lba;
    }
    // The gap is 11700 sectors: the lead-out of 7050, the lead-in of 4500 and the pregap of 150.
    EXPECT_EQ(r.cue_text,
              "FILE \"enhanced.bin\" BINARY\r\n"
              "REM SESSION 01\r\n"
              "  TRACK 01 AUDIO\r\n"
              "    INDEX 01 00:00:00\r\n"
              "REM LEAD-OUT 01:34:00\r\n"
              "REM SESSION 02\r\n"
              "REM LEAD-IN 01:00:00\r\n"
              "  TRACK 02 MODE2/2352\r\n"
              "    PREGAP 00:02:00\r\n"
              "    INDEX 01 00:04:00\r\n");
}

/// Checks that a drive that cannot read the sub-channel gives the image without the SUB file.
TEST(DiscImage, NoSubchannel) {
    TestDir dir;
    RawDisc raw(50);
    raw.refuse_raw_subchannel();
    ImageSettings settings;
    settings.bin = dir.path() / "plain.bin";
    auto report = rip_image(raw, cd_i_disc(50), {}, settings);
    ASSERT_TRUE(report.ok()) << report.error().message;
    EXPECT_TRUE(report.value().no_subchannel);
    EXPECT_TRUE(report.value().sub.empty());
    EXPECT_FALSE(std::filesystem::exists(dir.path() / "plain.sub"));
    expect_image(report.value().bin, raw, 50);
}

/// Checks the read offset correction: the audio moves by four bytes for each sample, with zeros at the edge, and
/// the data track does not move.
TEST(DiscImage, CorrectsTheReadOffset) {
    for (const s32 offset : {6, -30}) {
        TestDir dir;
        DiscInfo disc;
        cd::TocTrack a1;
        a1.number = 1;
        cd::TocTrack a2;
        a2.number = 2;
        a2.lba = 20;
        cd::TocTrack d3;
        d3.number = 3;
        d3.audio = false;
        d3.lba = 40;
        disc.toc.tracks = {a1, a2, d3};
        disc.toc.leadout = 50;
        RawDisc raw(50);
        ImageSettings settings;
        settings.bin = dir.path() / "audio.bin";
        settings.write_sub = false;
        settings.read_offset = offset;
        auto report = rip_image(raw, disc, {}, settings);
        ASSERT_TRUE(report.ok()) << report.error().message;
        EXPECT_EQ(report.value().read_offset, offset);
        const auto bytes = test::read_file(report.value().bin);
        ASSERT_EQ(bytes.size(), 50U * cd::sector_bytes);
        const auto disc_byte = [&](s64 p) {
            return sector_byte(static_cast<s32>(p / 2352), static_cast<usize>(p % 2352));
        };
        const s64 audio_end = s64{40} * cd::sector_bytes;
        const s64 shift = s64{offset} * 4;
        for (s64 p = 0; p < audio_end; ++p) {
            const s64 src = p + shift;
            const u8 expected = src >= 0 && src < audio_end ? disc_byte(src) : u8{0};
            ASSERT_EQ(bytes[static_cast<usize>(p)], expected) << "offset " << offset << " byte " << p;
        }
        for (s64 p = audio_end; p < static_cast<s64>(bytes.size()); ++p) {
            ASSERT_EQ(bytes[static_cast<usize>(p)], disc_byte(p)) << "offset " << offset << " byte " << p;
        }
    }
}

/// Checks the CD-TEXT of an image: the CUE sheet and the CDT file have the text of the user, the CUE sheet keeps each
/// changed text of the disc in a REM ORIGINAL line, and it has a CDTEXTFILE line.
TEST(DiscImage, KeepsTheCdText) {
    TestDir dir;
    DiscInfo disc;
    cd::TocTrack a1;
    a1.number = 1;
    cd::TocTrack a2;
    a2.number = 2;
    a2.lba = 30;
    disc.toc.tracks = {a1, a2};
    disc.toc.leadout = 60;
    cd::CdTextBlock block;
    block.language = 0x09;
    block.album.title = "Disc Title";
    block.album.performer = "Ann";
    cd::CdTextEntry t1;
    t1.title = "One";
    t1.performer = "Ann";
    t1.songwriter = "Bo";
    cd::CdTextEntry t2;
    t2.title = "Two";
    t2.performer = "Ann";
    block.tracks = {t1, t2};
    disc.cd_text = cd::CdText{};
    disc.cd_text->blocks.push_back(block);
    // The user starts from the CD-TEXT and changes the title of track 2.
    AlbumMetadata album = album_from_cd_text(*disc.cd_text, 1, 2);
    album.tracks[1].title = "Two (Edit)";
    album.tracks[1].artist = "Ann and Bo";
    album.title = "User Title";
    RawDisc raw(60);
    ImageSettings settings;
    settings.bin = dir.path() / "album.bin";
    settings.write_sub = false;
    auto report = rip_image(raw, disc, album, settings);
    ASSERT_TRUE(report.ok()) << report.error().message;
    const auto& r = report.value();
    EXPECT_EQ(r.cdt, dir.path() / "album.cdt");
    EXPECT_EQ(r.cue_text,
              "PERFORMER \"Ann\"\r\n"
              "REM ORIGINAL TITLE \"Disc Title\"\r\n"
              "TITLE \"User Title\"\r\n"
              "CDTEXTFILE \"album.cdt\"\r\n"
              "FILE \"album.bin\" BINARY\r\n"
              "  TRACK 01 AUDIO\r\n"
              "    TITLE \"One\"\r\n"
              "    SONGWRITER \"Bo\"\r\n"
              "    INDEX 01 00:00:00\r\n"
              "  TRACK 02 AUDIO\r\n"
              "    REM ORIGINAL TITLE \"Two\"\r\n"
              "    TITLE \"Two (Edit)\"\r\n"
              "    REM ORIGINAL PERFORMER \"Ann\"\r\n"
              "    PERFORMER \"Ann and Bo\"\r\n"
              "    INDEX 01 00:00:30\r\n");
    const auto packs = test::read_file(r.cdt);
    ASSERT_FALSE(packs.empty());
    EXPECT_EQ(packs.size() % cd::cd_text_pack_size, 0U);
    std::vector<u8> response(4, 0);
    response[0] = static_cast<u8>((packs.size() + 2) >> 8U);
    response[1] = static_cast<u8>((packs.size() + 2) & 0xFFU);
    response.insert(response.end(), packs.begin(), packs.end());
    const auto text = cd::parse_cd_text(response);
    ASSERT_TRUE(text.ok());
    ASSERT_EQ(text.value().blocks.size(), 1U);
    EXPECT_EQ(text.value().blocks[0].album.title, "User Title");
    EXPECT_EQ(text.value().blocks[0].tracks[0].songwriter, "Bo");
    EXPECT_EQ(text.value().blocks[0].tracks[1].title, "Two (Edit)");
    EXPECT_EQ(text.value().bad_packs, 0);
}

/// Checks that files that exist stop the rip, and that cancel removes the part files.
TEST(DiscImage, ExistingFilesAndCancel) {
    TestDir dir;
    RawDisc raw(100);
    ImageSettings settings;
    settings.bin = dir.path() / "disc.bin";
    std::ofstream(dir.path() / "disc.cue") << "old";
    EXPECT_EQ(rip_image(raw, cd_i_disc(100), {}, settings).error().code, ErrorCode::conflict);
    std::filesystem::remove(dir.path() / "disc.cue");
    std::atomic<bool> cancel{false};
    auto report = rip_image(raw, cd_i_disc(100), {}, settings, [&](f64) { cancel = true; }, &cancel);
    EXPECT_EQ(report.error().code, ErrorCode::conflict);
    EXPECT_TRUE(std::filesystem::is_empty(dir.path()));
}

/// Measures the angles of the sectors after the rip at CAV, writes the DPM file next to the BIN file, and opens the
/// image with the measured angles. A disc too short for DPM keeps its image and tells why.
TEST(DiscImage, MeasuresTheSectorAngles) {
    TestDir dir;
    RawDisc raw(6000);
    raw.spin(0.025, 0.00155);
    ImageSettings settings;
    settings.bin = dir.path() / "disc.bin";
    settings.write_sub = false;
    settings.min_equal_reads = 1;
    settings.measure_dpm = true;
    settings.dpm_samples = 100;
    f64 last = 0;
    auto report = rip_image(raw, cd_i_disc(6000), {}, settings, [&](f64 p) { last = p; });
    ASSERT_TRUE(report.ok()) << report.error().message;
    EXPECT_DOUBLE_EQ(last, 1.0);
    EXPECT_EQ(raw.dpm_on, 1);
    EXPECT_EQ(raw.dpm_off, 1);
    EXPECT_TRUE(report.value().dpm_problem.empty()) << report.value().dpm_problem;
    ASSERT_EQ(report.value().dpm, dir.path() / "disc.dpm");
    auto dpm = formats::read_dpm_file(report.value().dpm);
    ASSERT_TRUE(dpm.ok());
    EXPECT_EQ(dpm.value().resolution, 60U);
    for (const s32 lba : {120, 3000, 5940}) {
        EXPECT_NEAR(*dpm.value().turns(lba), raw.turns(lba), 4.0 / formats::kDpmStepsPerTurn) << lba;
    }
    auto image = fs::open_disc_image(report.value().cue);
    ASSERT_TRUE(image.ok());
    EXPECT_EQ(image.value()->dpm().entries, dpm.value().entries);

    // Too short for two entries: the image is good, the DPM file is not there.
    TestDir short_dir;
    RawDisc tiny(2);
    tiny.spin(0.025, 0.0016);
    settings.bin = short_dir.path() / "tiny.bin";
    auto small = rip_image(tiny, cd_i_disc(2), {}, settings);
    ASSERT_TRUE(small.ok()) << small.error().message;
    EXPECT_TRUE(small.value().dpm.empty());
    EXPECT_FALSE(small.value().dpm_problem.empty());
    EXPECT_FALSE(std::filesystem::exists(short_dir.path() / "tiny.dpm"));
    EXPECT_TRUE(std::filesystem::exists(short_dir.path() / "tiny.bin"));
}

}  // namespace
}  // namespace dc::dub
