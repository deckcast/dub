// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/dub/dat_verify.hpp>
#include <deckcast/fs/cd_sector.hpp>

#include <gtest/gtest.h>

#include "test_dir.hpp"

#include <fstream>
#include <string>
#include <vector>

namespace dc::dub {
namespace {

using test::TestDir;

/// Writes bytes to a file.
void write_file(const std::filesystem::path& file, const std::vector<u8>& bytes) {
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
}

/// Writes text to a file.
void write_text(const std::filesystem::path& file, const std::string& text) {
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    out << text;
}

/// The two tracks of the test disc, as the files of a split dump: a Mode 1 track of 300 sectors, and an audio track
/// of 550 sectors whose first 150 sectors are its pregap.
struct Disc {
    std::filesystem::path cue;     ///< The CUE sheet of one BIN file.
    std::filesystem::path track1;  ///< The bytes of track 1, as a split dump holds them.
    std::filesystem::path track2;  ///< The bytes of track 2, with its pregap.
};

/// Writes the test disc as one BIN file with a CUE sheet, and its tracks as separate files.
Disc make_disc(const std::filesystem::path& folder) {
    std::vector<u8> t1;
    for (s32 lba = 0; lba < 300; ++lba) {
        std::array<u8, fs::kUserSectorBytes> user{};
        for (usize i = 0; i < user.size(); ++i) {
            user[i] = static_cast<u8>(i * 7 + static_cast<usize>(lba));
        }
        std::vector<u8> raw(fs::kRawSectorBytes);
        fs::encode_mode1_sector(static_cast<u32>(lba), user,
                                std::span<u8, fs::kRawSectorBytes>(raw.data(), fs::kRawSectorBytes));
        t1.insert(t1.end(), raw.begin(), raw.end());
    }
    std::vector<u8> t2;
    for (s32 lba = 300; lba < 850; ++lba) {
        for (usize i = 0; i < fs::kRawSectorBytes; ++i) {
            t2.push_back(static_cast<u8>(i * 13 + static_cast<usize>(lba) * 3 + 1));
        }
    }
    std::vector<u8> bin = t1;
    bin.insert(bin.end(), t2.begin(), t2.end());
    write_file(folder / "disc.bin", bin);
    write_file(folder / "t1.bin", t1);
    write_file(folder / "t2.bin", t2);
    write_text(folder / "disc.cue",
               "FILE \"disc.bin\" BINARY\r\n  TRACK 01 MODE1/2352\r\n    INDEX 01 00:00:00\r\n"
               "  TRACK 02 AUDIO\r\n    INDEX 00 00:04:00\r\n    INDEX 01 00:06:00\r\n");
    return {folder / "disc.cue", folder / "t1.bin", folder / "t2.bin"};
}

/// Gives a Logiqx XML DAT with one game whose files have the digests of two files.
std::string xml_dat(const FileDigests& a, const FileDigests& b, u64 size_a, u64 size_b) {
    const auto rom = [](const std::string& name, u64 size, const FileDigests& d) {
        return "    <rom name=\"" + name + "\" size=\"" + std::to_string(size) + "\" crc=\"" +
               d.of(ChecksumKind::crc32) + "\" md5=\"" + d.of(ChecksumKind::md5) + "\" sha1=\"" +
               d.of(ChecksumKind::sha1) + "\"/>\n";
    };
    return "<?xml version=\"1.0\"?>\n<datafile>\n  <header>\n    <name>Test - Discs</name>\n"
           "    <description>Test &amp; Discs</description>\n  </header>\n"
           "  <game name=\"Other Game\">\n    <rom name=\"Other.iso\" size=\"10\" crc=\"00000000\"/>\n  </game>\n"
           "  <game name=\"Test Game (Europe)\">\n    <category>Games</category>\n"
           "    <description>Test Game (Europe)</description>\n"
           "    <rom name=\"Test Game (Europe).cue\" size=\"200\" crc=\"12345678\"/>\n" +
           rom("Test Game (Europe) (Track 1).bin", size_a, a) + rom("Test Game (Europe) (Track 2).bin", size_b, b) +
           "  </game>\n</datafile>\n";
}

/// The checksums of each track are the checksums of the files of a split dump, and a DAT file verifies the disc.
TEST(DatVerify, TracksMatchADat) {
    const TestDir dir;
    const auto disc = make_disc(dir.path());
    const auto kinds = dat_checksums().with(ChecksumKind::blake3);
    auto a = digest_file(disc.track1, kinds);
    auto b = digest_file(disc.track2, kinds);
    ASSERT_TRUE(a.ok() && b.ok());
    const u64 size_a = 300 * fs::kRawSectorBytes;
    const u64 size_b = 550 * fs::kRawSectorBytes;

    auto dat = parse_dat(xml_dat(a.value(), b.value(), size_a, size_b));
    ASSERT_TRUE(dat.ok()) << dat.error().message;
    EXPECT_EQ(dat.value().name, "Test - Discs");
    EXPECT_EQ(dat.value().description, "Test & Discs");
    ASSERT_EQ(dat.value().games.size(), 2U);
    EXPECT_EQ(dat.value().games[1].data_files(), 2U);
    const DatIndex index({dat.value()});
    EXPECT_EQ(index.games(), 2U);

    std::vector<f64> progress;
    auto check = check_disc_image(disc.cue, ChecksumKinds{}.with(ChecksumKind::blake3), index,
                                  [&](f64 p) { progress.push_back(p); });
    ASSERT_TRUE(check.ok()) << check.error().message;
    const auto& items = check.value().items;
    ASSERT_EQ(items.size(), 2U);
    EXPECT_EQ(items[0].label, "Track 01");
    EXPECT_EQ(items[0].bytes, size_a);
    EXPECT_EQ(items[1].first, 300);
    EXPECT_EQ(items[1].sectors, 550U);
    for (const auto kind : kChecksumKinds) {
        if (kinds.has(kind)) {
            EXPECT_EQ(items[0].of(kind), a.value().of(kind)) << checksum_key(kind);
            EXPECT_EQ(items[1].of(kind), b.value().of(kind)) << checksum_key(kind);
        }
    }
    ASSERT_FALSE(progress.empty());
    EXPECT_DOUBLE_EQ(progress.back(), 1.0);

    const auto& v = check.value().verdict;
    EXPECT_EQ(v.status, DatVerdict::Status::verified);
    EXPECT_EQ(v.game, "Test Game (Europe)");
    EXPECT_EQ(v.dat, "Test - Discs");
    EXPECT_EQ(v.matched, 2U);
    EXPECT_EQ(v.item_roms[1], "Test Game (Europe) (Track 2).bin");
    EXPECT_STREQ(to_string(v.status), "Verified");

    // A changed track gives a partial match, and no DAT gives no match.
    auto changed = check.value().items;
    changed[1].hex[static_cast<usize>(ChecksumKind::sha1)] = std::string(40, '0');
    changed[1].hex[static_cast<usize>(ChecksumKind::crc32)] = "00000000";
    const auto partial = verify_items(index, changed);
    EXPECT_EQ(partial.status, DatVerdict::Status::partial);
    EXPECT_EQ(partial.matched, 1U);
    EXPECT_TRUE(partial.item_roms[1].empty());
    EXPECT_EQ(verify_items(DatIndex({}), items).status, DatVerdict::Status::unknown);
}

/// The clrmamepro form gives the same games, an ISO image is hashed as its file, and a size that differs is no match.
TEST(DatVerify, ClrmameproAndIso) {
    const TestDir dir;
    std::vector<u8> iso(2048 * 20);
    for (usize i = 0; i < iso.size(); ++i) {
        iso[i] = static_cast<u8>(i * 31 + (i >> 11));
    }
    write_file(dir.path() / "game.iso", iso);
    auto d = digest_file(dir.path() / "game.iso", dat_checksums());
    ASSERT_TRUE(d.ok());
    const std::string text =
        "clrmamepro (\n\tname \"Test - DVD\"\n\tdescription \"Test DVD\"\n)\n\n"
        "game (\n\tname \"DVD Game\"\n\tdescription \"DVD Game\"\n\trom ( name \"DVD Game.iso\" size " +
        std::to_string(iso.size()) + " crc " + d.value().of(ChecksumKind::crc32) + " md5 " +
        d.value().of(ChecksumKind::md5) + " )\n)\n";
    auto dat = parse_dat(text);
    ASSERT_TRUE(dat.ok()) << dat.error().message;
    EXPECT_EQ(dat.value().name, "Test - DVD");
    ASSERT_EQ(dat.value().games.size(), 1U);
    EXPECT_EQ(dat.value().games[0].roms[0].name, "DVD Game.iso");
    EXPECT_EQ(dat.value().games[0].roms[0].size, iso.size());

    write_text(dir.path() / "dvd.dat", text);
    auto dats = read_dats({dir.path()});
    ASSERT_TRUE(dats.ok()) << dats.error().message;
    ASSERT_EQ(dats.value().size(), 1U);
    const DatIndex index(dats.value());
    auto check = check_disc_image(dir.path() / "game.iso", {}, index);
    ASSERT_TRUE(check.ok()) << check.error().message;
    ASSERT_EQ(check.value().items.size(), 1U);
    EXPECT_EQ(check.value().items[0].label, "game.iso");
    EXPECT_EQ(check.value().verdict.status, DatVerdict::Status::verified);
    EXPECT_EQ(check.value().verdict.game, "DVD Game");

    auto item = check.value().items[0];
    item.bytes += 1;
    EXPECT_TRUE(index.find(item).empty());

    EXPECT_FALSE(parse_dat("hello").ok());
    EXPECT_FALSE(read_dat(dir.path() / "missing.dat").ok());
}

}  // namespace
}  // namespace dc::dub
