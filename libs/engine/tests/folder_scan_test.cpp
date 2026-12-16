// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <gtest/gtest.h>

#include <deckcast/base/types.hpp>

#include <algorithm>
#include <array>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "deckcast/dub/disc_preset.hpp"
#include "deckcast/dub/folder_scan.hpp"
#include "test_dir.hpp"

namespace dc::dub {
namespace {

/// Writes a file of a number of bytes.
void put(const std::filesystem::path& file, u64 bytes) {
    std::filesystem::create_directories(file.parent_path());
    std::ofstream(file, std::ios::binary) << std::string(static_cast<usize>(bytes), '\x11');
}

/// Writes an IFO file of one sector with the identifier and the sector values of a VMGI_MAT or a VTSI_MAT.
void put_ifo(const std::filesystem::path& file, const char* id, u32 last, u32 menu_start, u32 title_start, u16 sets) {
    std::vector<u8> b(2048, 0);
    std::copy_n(id, 12, b.begin());
    const auto be32 = [&b](usize at, u32 v) {
        b[at] = static_cast<u8>(v >> 24U);
        b[at + 1] = static_cast<u8>(v >> 16U);
        b[at + 2] = static_cast<u8>(v >> 8U);
        b[at + 3] = static_cast<u8>(v);
    };
    be32(0x0C, last);
    be32(0x1C, 0);
    b[0x3E] = static_cast<u8>(sets >> 8U);
    b[0x3F] = static_cast<u8>(sets);
    be32(0xC0, menu_start);
    be32(0xC4, title_start);
    std::filesystem::create_directories(file.parent_path());
    std::ofstream(file, std::ios::binary).write(reinterpret_cast<const char*>(b.data()), 2048);
    auto bup = file;
    bup.replace_extension(".BUP");
    std::filesystem::copy_file(file, bup, std::filesystem::copy_options::overwrite_existing);
}

/// Makes a VIDEO_TS folder: the manager with a menu of 2 sectors, and one title set with 5 sectors of titles in
/// two VOB files.
void make_video_ts(const std::filesystem::path& disc) {
    const auto v = disc / "VIDEO_TS";
    put_ifo(v / "VIDEO_TS.IFO", "DVDVIDEO-VMG", 3, 1, 0, 1);
    put(v / "VIDEO_TS.VOB", 2 * 2048);
    put_ifo(v / "VTS_01_0.IFO", "DVDVIDEO-VTS", 6, 0, 1, 0);
    put(v / "VTS_01_1.VOB", 3 * 2048);
    put(v / "VTS_01_2.VOB", 2 * 2048);
    std::filesystem::create_directories(disc / "AUDIO_TS");
}

/// Finds a DVD-Video folder whose IFO tables and VOB files agree, from the disc folder and from VIDEO_TS.
TEST(FolderScan, DvdVideo) {
    test::TestDir dir;
    const auto disc = dir.path() / "My Movie";
    make_video_ts(disc);
    auto scan = scan_folder(disc);
    ASSERT_TRUE(scan.ok()) << scan.error().message;
    EXPECT_EQ(scan.value().kind, FolderKind::dvd_video);
    ASSERT_EQ(scan.value().video_ts.size(), 2U);
    EXPECT_TRUE(scan.value().video_ts_ok()) << scan.value().video_ts[0].problem << scan.value().video_ts[1].problem;
    EXPECT_EQ(scan.value().offers.front(), FolderOffer::burn);
    const auto build = folder_build_settings(scan.value());
    EXPECT_EQ(build.systems, FileSystems::iso9660_udf);
    EXPECT_EQ(build.udf, fs::UdfRevision::r1_02);
    EXPECT_EQ(build.label, "MY_MOVIE");
    ASSERT_EQ(build.sources.size(), 1U);
    EXPECT_EQ(build.sources[0], disc);

    auto inner = scan_folder(disc / "VIDEO_TS");
    ASSERT_TRUE(inner.ok());
    EXPECT_EQ(inner.value().folder, disc);
    EXPECT_EQ(inner.value().kind, FolderKind::dvd_video);
}

/// Finds the problems of a VIDEO_TS folder: a short title VOB, a missing BUP, and a wrong count of title sets.
TEST(FolderScan, VideoTsProblems) {
    test::TestDir dir;
    const auto disc = dir.path() / "disc";
    make_video_ts(disc);
    put(disc / "VIDEO_TS" / "VTS_01_2.VOB", 2048);
    auto checks = check_video_ts(disc / "VIDEO_TS");
    ASSERT_TRUE(checks.ok());
    ASSERT_EQ(checks.value().size(), 2U);
    EXPECT_TRUE(checks.value()[0].problem.empty());
    EXPECT_NE(checks.value()[1].problem.find("title VOB"), std::string::npos) << checks.value()[1].problem;
    auto scan = scan_folder(disc);
    ASSERT_TRUE(scan.ok());
    EXPECT_FALSE(scan.value().video_ts_ok());
    EXPECT_EQ(std::count(scan.value().offers.begin(), scan.value().offers.end(), FolderOffer::burn), 0);

    std::filesystem::remove(disc / "VIDEO_TS" / "VIDEO_TS.BUP");
    checks = check_video_ts(disc / "VIDEO_TS");
    EXPECT_NE(checks.value()[0].problem.find("BUP"), std::string::npos);

    make_video_ts(disc);
    put_ifo(disc / "VIDEO_TS" / "VIDEO_TS.IFO", "DVDVIDEO-VMG", 3, 1, 0, 2);
    checks = check_video_ts(disc / "VIDEO_TS");
    EXPECT_NE(checks.value()[0].problem.find("2 title sets"), std::string::npos) << checks.value()[0].problem;
    EXPECT_FALSE(check_video_ts(dir.path()).ok());
}

/// Finds Blu-ray, DVD-Audio, a CD image, audio, video, data and an empty folder.
TEST(FolderScan, Kinds) {
    test::TestDir dir;
    const auto bd = dir.path() / "bd";
    put(bd / "BDMV" / "index.bdmv", 100);
    put(bd / "CERTIFICATE" / "id.bdmv", 100);
    auto scan = scan_folder(bd);
    ASSERT_TRUE(scan.ok());
    EXPECT_EQ(scan.value().kind, FolderKind::bluray);
    EXPECT_EQ(folder_build_settings(scan.value()).systems, FileSystems::udf);
    EXPECT_EQ(folder_build_settings(scan.value()).udf, fs::UdfRevision::r2_50);

    const auto dvda = dir.path() / "dvda";
    put(dvda / "AUDIO_TS" / "ATS_01_1.AOB", 100);
    EXPECT_EQ(scan_folder(dvda).value().kind, FolderKind::dvd_audio);

    const auto image = dir.path() / "image";
    put(image / "album.cue", 50);
    put(image / "album.bin", 2352);
    put(image / "album.log", 50);
    scan = scan_folder(image);
    EXPECT_EQ(scan.value().kind, FolderKind::cd_image);
    ASSERT_EQ(scan.value().cue_sheets.size(), 1U);
    EXPECT_EQ(scan.value().offers.front(), FolderOffer::open_cue);

    const auto audio = dir.path() / "audio";
    put(audio / "01 One.flac", 100);
    put(audio / "02 Two.flac", 100);
    put(audio / "folder.jpg", 100);
    put(audio / ".DS_Store", 10);
    scan = scan_folder(audio);
    EXPECT_EQ(scan.value().kind, FolderKind::audio);
    EXPECT_EQ(scan.value().audio_files, 2U);
    EXPECT_EQ(scan.value().files, 4U);
    EXPECT_EQ(scan.value().bytes, 310U);

    const auto video = dir.path() / "video";
    put(video / "clip.mkv", 100);
    put(video / "notes.docx", 100);
    EXPECT_EQ(scan_folder(video).value().kind, FolderKind::video);

    const auto data = dir.path() / "data";
    put(data / "a" / "report.docx", 100);
    put(data / "song.mp3", 100);
    scan = scan_folder(data);
    EXPECT_EQ(scan.value().kind, FolderKind::data);
    EXPECT_EQ(folder_build_settings(scan.value()).systems, FileSystems::iso9660_joliet_udf);
    EXPECT_EQ(folder_build_settings(scan.value()).label, "data");

    std::filesystem::create_directories(dir.path() / "empty");
    EXPECT_EQ(scan_folder(dir.path() / "empty").value().kind, FolderKind::empty);
    EXPECT_TRUE(scan_folder(dir.path() / "empty").value().offers.empty());
    EXPECT_FALSE(scan_folder(dir.path() / "missing").ok());
    EXPECT_STREQ(folder_kind_name(FolderKind::dvd_video), "DVD-Video");
    EXPECT_STREQ(folder_offer_label(FolderOffer::burn), "Burn as it is");
}

/// Each kind has one preset with the same kind and name, and the last preset (data) fits each folder.
TEST(DiscPreset, EachKindHasOnePreset) {
    const auto presets = disc_presets();
    ASSERT_FALSE(presets.empty());
    EXPECT_EQ(presets.back()->kind(), FolderKind::data);
    for (const FolderKind kind : {FolderKind::empty, FolderKind::dvd_video, FolderKind::dvd_audio, FolderKind::bluray,
                                  FolderKind::cd_image, FolderKind::audio, FolderKind::video, FolderKind::data}) {
        EXPECT_EQ(disc_preset(kind).kind(), kind);
        EXPECT_STREQ(folder_kind_name(kind), disc_preset(kind).name());
        EXPECT_EQ(
            std::count_if(presets.begin(), presets.end(), [kind](const DiscPreset* p) { return p->kind() == kind; }),
            1);
    }
    FolderScan scan;
    scan.files = 3;
    EXPECT_TRUE(presets.back()->matches(scan, FolderFacts{}));
}

/// A Blu-ray preset gives UDF 2.50 alone and an upper-case label; the data preset keeps the name as it is.
TEST(DiscPreset, BuildSettingsOfThePreset) {
    FolderScan scan;
    scan.folder = "/discs/My Movie";
    scan.kind = FolderKind::bluray;
    const auto bluray = folder_build_settings(scan);
    EXPECT_EQ(bluray.systems, FileSystems::udf);
    EXPECT_EQ(bluray.udf, fs::UdfRevision::r2_50);
    scan.kind = FolderKind::data;
    const auto data = folder_build_settings(scan);
    EXPECT_EQ(data.systems, FileSystems::iso9660_joliet_udf);
    EXPECT_EQ(data.label, "My Movie");
    EXPECT_NE(bluray.label, data.label);
}

}  // namespace
}  // namespace dc::dub
