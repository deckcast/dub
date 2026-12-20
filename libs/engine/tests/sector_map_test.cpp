// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/dub/sector_map.hpp>

#include <deckcast/dub/floppy_image.hpp>
#include <deckcast/fs/block_sink.hpp>
#include <deckcast/fs/cd_sector.hpp>
#include <deckcast/fs/disc_image.hpp>
#include <deckcast/fs/iso_builder.hpp>

#include "test_dir.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <fstream>
#include <string>
#include <vector>

namespace dc::dub {
namespace {

/// Writes bytes to a file.
void write_file(const std::filesystem::path& file, const std::vector<u8>& bytes) {
    std::ofstream out(file, std::ios::binary);
    out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
}

/// Writes text to a file.
void write_text(const std::filesystem::path& file, const std::string& text) {
    std::ofstream out(file, std::ios::binary);
    out << text;
}

/// Gives a raw Mode 1 sector of an address whose user data is a pattern (or zeros).
std::vector<u8> mode1_sector(s32 lba, bool zeros = false) {
    std::vector<u8> user(fs::kUserSectorBytes, 0);
    if (!zeros) {
        for (usize i = 0; i < user.size(); ++i) {
            user[i] = static_cast<u8>(i + static_cast<usize>(lba));
        }
    }
    std::vector<u8> out(fs::kRawSectorBytes);
    fs::encode_mode1_sector(static_cast<u32>(lba), std::span<const u8, fs::kUserSectorBytes>(user),
                            std::span<u8, fs::kRawSectorBytes>(out));
    return out;
}

/// Gives the class of a raw sector in a vector.
SectorClass classify(const std::vector<u8>& s, fs::TrackMode mode, bool raw = true) {
    return classify_raw_sector(std::span<const u8, fs::kRawSectorBytes>(s.data(), fs::kRawSectorBytes), mode, raw);
}

/// Gives the names of the classes and ranks errors above data and data above gaps.
TEST(SectorMap, NamesAndRanksTheClasses) {
    EXPECT_STREQ(to_string(SectorClass::bad_data), "Bad data CRC");
    EXPECT_STREQ(to_string(SectorClass::mode2_form2), "Mode 2 Form 2");
    EXPECT_STREQ(to_string(SectorClass::edc_error), "EDC error");
    EXPECT_GT(sector_class_rank(SectorClass::edc_error), sector_class_rank(SectorClass::mode1));
    EXPECT_GT(sector_class_rank(SectorClass::missing), sector_class_rank(SectorClass::good));
    EXPECT_GT(sector_class_rank(SectorClass::mode1), sector_class_rank(SectorClass::empty));
    EXPECT_GT(sector_class_rank(SectorClass::empty), sector_class_rank(SectorClass::gap));
}

/// Counts blocks, finds the band of a block, and gives the class of the highest rank of a range.
TEST(SectorMap, KeepsALinearMap) {
    LinearMap map("Sectors", -150, 2352);
    map.append(SectorClass::pregap, 150);
    map.append(SectorClass::mode1, 100);
    const std::vector<SectorClass> mixed{SectorClass::mode1, SectorClass::edc_error, SectorClass::empty};
    map.append(mixed);
    map.add_band({0, 150, "Pregap"});
    map.add_band({150, 103, "Track 1, Mode 1"});
    EXPECT_EQ(map.shape(), SectorMap::Shape::linear);
    EXPECT_EQ(map.size(), 253U);
    EXPECT_EQ(map.total(), 253U);
    EXPECT_EQ(map.count(SectorClass::mode1), 101U);
    EXPECT_EQ(map.count(SectorClass::edc_error), 1U);
    EXPECT_EQ(map.first_address(), -150);
    EXPECT_EQ(map.worst(0, 150), SectorClass::pregap);
    EXPECT_EQ(map.worst(140, 20), SectorClass::mode1);
    EXPECT_EQ(map.worst(200, 100), SectorClass::edc_error);
    EXPECT_EQ(map.worst(400, 10), SectorClass::gap);
    ASSERT_NE(map.band_at(160), nullptr);
    EXPECT_EQ(map.band_at(160)->label, "Track 1, Mode 1");
    EXPECT_EQ(map.band_at(0)->label, "Pregap");
    EXPECT_EQ(map.band_at(253), nullptr);
}

/// Grows a surface map for a track past its size and finds each track by its cylinder and head.
TEST(SectorMap, KeepsASurfaceMap) {
    SurfaceMap map("Disk use", 1, 1);
    SurfaceTrack t;
    t.cylinder = 2;
    t.head = 1;
    t.spots.push_back({1, 0.0f, 0.5f, SectorClass::file});
    t.spots.push_back({2, 0.5f, 0.5f, SectorClass::free});
    map.add_track(t);
    SurfaceTrack first;
    map.add_track(first);
    EXPECT_EQ(map.shape(), SectorMap::Shape::surface);
    EXPECT_EQ(map.cylinders(), 3U);
    EXPECT_EQ(map.heads(), 2U);
    ASSERT_NE(map.track(2, 1), nullptr);
    EXPECT_EQ(map.track(2, 1)->spots.size(), 2U);
    ASSERT_NE(map.track(0, 0), nullptr);
    EXPECT_EQ(map.track(1, 0), nullptr);
    EXPECT_EQ(map.track(9, 0), nullptr);
    EXPECT_EQ(map.count(SectorClass::file), 1U);
    EXPECT_EQ(map.total(), 2U);
}

/// Maps the regions of a 1.44 MB FAT12 floppy: the boot sector, two FATs of 9 sectors, 14 sectors of root folder,
/// the clusters of a folder and a file, and free space.
TEST(SectorMap, MapsTheUseOfAFloppyImage) {
    test::TestDir dir;
    std::filesystem::create_directories(dir.path() / "Kit");
    write_file(dir.path() / "Kit" / "KICK.RAW", std::vector<u8>(3000, 0x11));
    auto image = FloppyImage::create("1.44 MB").value();
    ASSERT_TRUE(image.inject(dir.path() / "Kit", "/").ok());
    const auto map = map_floppy_usage(image.bytes());
    ASSERT_TRUE(map.ok()) << map.error().message;
    const auto& m = map.value();
    EXPECT_EQ(m.cylinders(), 80U);
    EXPECT_EQ(m.heads(), 2U);
    EXPECT_EQ(m.tracks().size(), 160U);
    EXPECT_EQ(m.total(), 2880U);
    EXPECT_EQ(m.count(SectorClass::boot), 1U);
    EXPECT_EQ(m.count(SectorClass::fat), 18U);
    EXPECT_EQ(m.count(SectorClass::root_folder), 14U);
    EXPECT_EQ(m.count(SectorClass::folder), 1U);  // One cluster of 512 bytes.
    EXPECT_EQ(m.count(SectorClass::file), 6U);    // 3000 bytes.
    EXPECT_EQ(m.count(SectorClass::lost), 0U);
    EXPECT_EQ(m.count(SectorClass::free), 2880U - 1 - 18 - 14 - 1 - 6);
    const auto* t0 = m.track(0, 0);
    ASSERT_NE(t0, nullptr);
    ASSERT_EQ(t0->spots.size(), 18U);
    EXPECT_EQ(t0->spots[0].kind, SectorClass::boot);
    EXPECT_EQ(t0->spots[0].sector, 1U);
    EXPECT_EQ(t0->spots[0].block, 0U);
    EXPECT_FLOAT_EQ(t0->spots[9].angle, 0.5f);
    EXPECT_EQ(m.track(0, 1)->spots[0].block, 18U);
    EXPECT_NE(m.summary().find("FAT12"), std::string::npos);

    EXPECT_EQ(map_floppy_usage(std::vector<u8>(1474560, 0)).error().code, ErrorCode::parse);
}

/// Keeps the flux map of an SCP image when it opens, and makes its read map: every sector good, one ring for each
/// cylinder and a histogram for each side.
TEST(SectorMap, MapsTheReadOfAFluxImage) {
    test::TestDir dir;
    auto image = FloppyImage::create("720 KB").value();
    const auto file = dir.path() / "disk.scp";
    ASSERT_TRUE(image.save(file).ok());
    EXPECT_TRUE(image.flux_map().empty());
    auto opened = FloppyImage::open(file);
    ASSERT_TRUE(opened.ok()) << opened.error().message;
    const auto& flux = opened.value().flux_map();
    ASSERT_FALSE(flux.empty());
    const auto map = surface_from_flux(flux);
    EXPECT_EQ(map.title(), "Read quality");
    EXPECT_FLOAT_EQ(map.cell_us(), 2.0f);
    EXPECT_EQ(map.cylinders(), 80U);
    EXPECT_EQ(map.heads(), 2U);
    EXPECT_EQ(map.count(SectorClass::good), 1440U);
    EXPECT_EQ(map.total(), 1440U);
    const auto* t = map.track(40, 1);
    ASSERT_NE(t, nullptr);
    EXPECT_TRUE(t->has_histogram);
    EXPECT_EQ(t->spots.size(), 9U);
    EXPECT_TRUE(std::all_of(t->spots.begin(), t->spots.end(), [](const SurfaceSpot& s) { return s.reads >= 1; }));
    EXPECT_NE(map.summary().find("300 rpm"), std::string::npos) << map.summary();
    EXPECT_NE(map.summary().find("250 kbit/s"), std::string::npos) << map.summary();
}

/// Classifies raw sectors: audio, Mode 1, empty user data, a bad EDC, no sync, Mode 2 Form 1 and Form 2.
TEST(SectorMap, ClassifiesRawSectors) {
    EXPECT_EQ(classify(std::vector<u8>(2352, 0x55), fs::TrackMode::audio), SectorClass::audio);
    auto good = mode1_sector(20);
    EXPECT_EQ(classify(good, fs::TrackMode::mode1), SectorClass::mode1);
    EXPECT_EQ(classify(mode1_sector(21, true), fs::TrackMode::mode1), SectorClass::empty);
    auto bad = good;
    bad[100] ^= 0x01U;
    EXPECT_EQ(classify(bad, fs::TrackMode::mode1), SectorClass::edc_error);
    EXPECT_EQ(classify(bad, fs::TrackMode::mode1, false), SectorClass::mode1);  // No EDC check without raw data.
    EXPECT_EQ(classify(std::vector<u8>(2352, 0), fs::TrackMode::mode1), SectorClass::unreadable);

    std::vector<u8> user(fs::kUserSectorBytes, 0x42);
    std::vector<u8> form1(fs::kRawSectorBytes);
    fs::encode_mode2_form1_sector(30, {}, std::span<const u8, fs::kUserSectorBytes>(user),
                                  std::span<u8, fs::kRawSectorBytes>(form1));
    EXPECT_EQ(classify(form1, fs::TrackMode::mode2), SectorClass::mode2_form1);
    form1[500] ^= 0x80U;
    EXPECT_EQ(classify(form1, fs::TrackMode::mode2), SectorClass::edc_error);

    auto form2 = good;
    form2[15] = 2;
    form2[18] = form2[22] = fs::kXaForm2;
    std::fill(form2.begin() + 2348, form2.end(), u8{0});  // No EDC: allowed in Form 2.
    EXPECT_EQ(classify(form2, fs::TrackMode::mode2), SectorClass::mode2_form2);
}

/// Maps a BIN and CUE disc: a Mode 1 track with a bad sector, an unreadable sector and an empty sector, then an
/// audio track with a pregap.
TEST(SectorMap, MapsADiscImage) {
    test::TestDir dir;
    std::vector<u8> bin;
    for (s32 lba = 0; lba < 40; ++lba) {
        auto s = lba == 30 ? std::vector<u8>(2352, 0) : mode1_sector(lba, lba == 31);
        if (lba == 10) {
            s[200] ^= 0x10U;
        }
        bin.insert(bin.end(), s.begin(), s.end());
    }
    bin.insert(bin.end(), usize{2352} * (20 + 30), 0x33);
    write_file(dir.path() / "disc.bin", bin);
    write_text(dir.path() / "disc.cue",
               "FILE \"disc.bin\" BINARY\r\n  TRACK 01 MODE1/2352\r\n    INDEX 01 00:00:00\r\n"
               "  TRACK 02 AUDIO\r\n    INDEX 00 00:00:40\r\n    INDEX 01 00:00:60\r\n    INDEX 02 00:01:05\r\n");
    auto image = fs::open_disc_image(dir.path() / "disc.cue");
    ASSERT_TRUE(image.ok()) << image.error().message;
    f64 last = 0;
    const auto map = map_disc_image(*image.value(), [&last](f64 done) { last = done; });
    ASSERT_TRUE(map.ok()) << map.error().message;
    const auto& m = map.value();
    EXPECT_EQ(m.first_address(), 0);
    EXPECT_EQ(m.block_bytes(), 2352U);
    EXPECT_EQ(m.size(), 90U);
    EXPECT_EQ(m.blocks()[10], SectorClass::edc_error);
    EXPECT_EQ(m.blocks()[30], SectorClass::unreadable);
    EXPECT_EQ(m.blocks()[31], SectorClass::empty);
    EXPECT_EQ(m.count(SectorClass::mode1), 37U);
    EXPECT_EQ(m.count(SectorClass::pregap), 20U);
    EXPECT_EQ(m.count(SectorClass::audio), 30U);
    ASSERT_EQ(m.bands().size(), 2U);
    EXPECT_EQ(m.bands()[1].label, "Track 2, Audio");
    EXPECT_EQ(m.bands()[1].first, 40U);
    EXPECT_EQ(m.bands()[1].count, 50U);
    // The indexes: 1 of track 1, then 0, 1 and 2 of track 2 (1:05 is sector 80).
    ASSERT_EQ(m.indexes().size(), 4U);
    EXPECT_EQ(m.indexes()[1].first, 40U);
    EXPECT_EQ(m.indexes()[1].number, 0U);
    EXPECT_EQ(m.indexes()[2].first, 60U);
    EXPECT_EQ(m.indexes()[3].first, 80U);
    EXPECT_EQ(m.indexes()[3].track, 2U);
    EXPECT_EQ(m.indexes()[3].number, 2U);
    EXPECT_EQ(m.index_at(85)->number, 2U);
    EXPECT_EQ(m.index_at(59)->number, 0U);
    EXPECT_DOUBLE_EQ(last, 1.0);
    EXPECT_NE(m.summary().find("EDC checked"), std::string::npos);
    EXPECT_FALSE(m.has_dpm());

    // A DPM file next to the CUE sheet gives the measured angles.
    ASSERT_TRUE(formats::write_dpm_file(formats::dpm_file_for(dir.path() / "disc.cue"), {0, 10, {100, 210, 330}}).ok());
    auto measured = fs::open_disc_image(dir.path() / "disc.cue");
    ASSERT_TRUE(measured.ok());
    const auto with_dpm = map_disc_image(*measured.value());
    ASSERT_TRUE(with_dpm.ok());
    ASSERT_TRUE(with_dpm.value().has_dpm());
    EXPECT_EQ(with_dpm.value().dpm()->entries.size(), 3U);
    EXPECT_NE(with_dpm.value().summary().find("measured angles (DPM)"), std::string::npos);

    std::atomic<bool> stop{true};
    EXPECT_EQ(map_disc_image(*image.value(), {}, &stop).error().code, ErrorCode::conflict);
}

/// Maps an ISO file of 2048-byte sectors (a DVD image): data and empty sectors, without an EDC check.
TEST(SectorMap, MapsAnIsoImage) {
    test::TestDir dir;
    std::vector<u8> iso(usize{2048} * 32, 0);
    std::fill(iso.begin() + 2048 * 16, iso.begin() + 2048 * 20, u8{0x41});
    write_file(dir.path() / "disc.iso", iso);
    auto image = fs::open_disc_image(dir.path() / "disc.iso");
    ASSERT_TRUE(image.ok()) << image.error().message;
    const auto map = map_disc_image(*image.value());
    ASSERT_TRUE(map.ok()) << map.error().message;
    EXPECT_EQ(map.value().block_bytes(), 2048U);
    EXPECT_EQ(map.value().count(SectorClass::mode1), 4U);
    EXPECT_EQ(map.value().count(SectorClass::empty), 28U);
    EXPECT_NE(map.value().summary().find("no EDC check"), std::string::npos);
}

/// Builds a small volume with two files in a folder: ISO 9660 with Joliet, and UDF too when udf names a revision.
std::vector<u8> build_volume(fs::UdfRevision udf, std::vector<fs::IsoFileBlock>& blocks) {
    fs::IsoBuilder builder;
    const fs::DateTime when{2026, 12, 20, 12, 0, 0, 0};
    EXPECT_TRUE(
        builder.add_file("/MUSIC/SONG.WAV", 2048 * 40, when, fs::bytes_reader(std::vector<u8>(2048 * 40, 7))).ok());
    EXPECT_TRUE(builder.add_file("/README.TXT", 100, when, fs::bytes_reader(std::vector<u8>(100, 'a'))).ok());
    fs::IsoBuildOptions options;
    options.udf = udf;
    fs::MemorySink sink(2048);
    auto built = builder.build(sink, options);
    EXPECT_TRUE(built.ok()) << built.error().message;
    blocks = built.value().file_blocks;
    std::vector<u8> bytes = sink.bytes();
    bytes.resize(bytes.size() + usize{2048} * 20, 0);  // Free space after the volume.
    return bytes;
}

/// Adds the file layer of an ISO 9660 volume: the system area, the volume records, the folders, the files and the
/// sectors that no file holds, and finds the file of a sector.
TEST(SectorMap, MapsTheFilesOfAnIsoVolume) {
    test::TestDir dir;
    std::vector<fs::IsoFileBlock> blocks;
    write_file(dir.path() / "disc.iso", build_volume(fs::UdfRevision::none, blocks));
    auto image = fs::open_disc_image(dir.path() / "disc.iso");
    ASSERT_TRUE(image.ok()) << image.error().message;
    const auto map = map_disc_image(*image.value());
    ASSERT_TRUE(map.ok()) << map.error().message;
    const LinearMap& m = map.value();
    ASSERT_TRUE(m.has_files());
    EXPECT_EQ(m.file_system(), "ISO 9660 (Joliet)");
    EXPECT_EQ(m.usage().size(), m.size());
    EXPECT_EQ(m.usage_counts()[static_cast<usize>(SectorClass::system_area)], 16U);
    EXPECT_GT(m.usage_counts()[static_cast<usize>(SectorClass::volume_records)], 0U);
    EXPECT_GE(m.usage_counts()[static_cast<usize>(SectorClass::file)], 41U);
    EXPECT_GE(m.usage_counts()[static_cast<usize>(SectorClass::unused)], 20U);
    ASSERT_EQ(blocks.size(), 2U);
    const MapFile* song = m.file_at(blocks[0].block + 39);
    ASSERT_NE(song, nullptr);
    EXPECT_FALSE(song->folder);
    EXPECT_NE(song->path.find("SONG.WAV"), std::string::npos) << song->path;
    EXPECT_EQ(m.usage()[blocks[0].block], SectorClass::file);
    EXPECT_EQ(m.file_at(m.size() - 1), nullptr);
    EXPECT_EQ(m.worst_use(0, 16), SectorClass::system_area);
    EXPECT_EQ(m.disc_media(), "CD, 74 min");
}

/// Prefers UDF at sector 0, as a DVD player does.
TEST(SectorMap, MapsTheFilesOfAUdfVolume) {
    test::TestDir dir;
    std::vector<fs::IsoFileBlock> blocks;
    write_file(dir.path() / "disc.iso", build_volume(fs::UdfRevision::r1_02, blocks));
    auto image = fs::open_disc_image(dir.path() / "disc.iso");
    ASSERT_TRUE(image.ok()) << image.error().message;
    const auto map = map_disc_image(*image.value());
    ASSERT_TRUE(map.ok()) << map.error().message;
    ASSERT_TRUE(map.value().has_files());
    EXPECT_EQ(map.value().file_system(), "UDF");
    const MapFile* readme = map.value().file_at(blocks[1].block);
    ASSERT_NE(readme, nullptr);
    EXPECT_NE(readme->path.find("README.TXT"), std::string::npos) << readme->path;
}

/// Gives the smallest standard disc for a count of sectors.
TEST(SectorMap, FindsTheDiscSize) {
    EXPECT_STREQ(disc_size_for(1000, true).media, "CD, 74 min");
    EXPECT_STREQ(disc_size_for(350000, false).media, "CD, 80 min");
    EXPECT_STREQ(disc_size_for(2000000, false).media, "DVD, single layer");
    EXPECT_STREQ(disc_size_for(4000000, false).media, "DVD, dual layer");
    EXPECT_STREQ(disc_size_for(2000000, true).media, "CD");
    EXPECT_EQ(disc_size_for(2000000, true).capacity, 2000000U);
}

/// A map without a file system has no file layer.
TEST(SectorMap, MapsNoFilesWithoutAFileSystem) {
    LinearMap map("Sectors", 0, 2048);
    map.append(SectorClass::mode1, 10);
    EXPECT_FALSE(map.has_files());
    EXPECT_EQ(map.file_at(0), nullptr);
    EXPECT_EQ(map.worst_use(0, 5), SectorClass::gap);
}

}  // namespace
}  // namespace dc::dub
