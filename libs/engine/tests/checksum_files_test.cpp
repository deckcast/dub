// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/dub/checksum_files.hpp>

#include <gtest/gtest.h>

#include "test_dir.hpp"

#include <filesystem>
#include <fstream>
#include <string>

namespace dc::dub {
namespace {

using test::TestDir;

/// The digests of "abc".
constexpr const char* kAbcSha256 = "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad";
constexpr const char* kAbcMd5 = "900150983cd24fb0d6963f7d28e17f72";
constexpr const char* kAbcCrc32 = "352441c2";

/// Writes a text file.
void write(const std::filesystem::path& file, const std::string& text) {
    std::filesystem::create_directories(file.parent_path());
    std::ofstream(file, std::ios::binary) << text;
}

/// Reads a text file.
std::string read_text(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

/// Finds the files and the place of the checksum files for one file, one folder and a group.
TEST(ChecksumFiles, Plans) {
    const TestDir dir;
    const auto root = dir.path();
    write(root / "album" / "b.flac", "bb");
    write(root / "album" / "a.flac", "a");
    write(root / "album" / "disc 2" / "c.flac", "ccc");
    write(root / "album" / "album.sha256", "old");
    write(root / "album" / "SHA1SUMS", "old");
    write(root / "single.iso", "abc");

    auto one = plan_checksums({root / "single.iso"});
    ASSERT_TRUE(one.ok()) << one.error().message;
    EXPECT_EQ(one.value().main, (root / "single.iso").lexically_normal());
    ASSERT_EQ(one.value().files.size(), 1U);
    EXPECT_EQ(one.value().files[0].name, "single.iso");
    EXPECT_EQ(one.value().files[0].size, 3U);

    auto folder = plan_checksums({root / "album"});
    ASSERT_TRUE(folder.ok()) << folder.error().message;
    EXPECT_EQ(folder.value().main, (root / "album" / "album").lexically_normal());
    ASSERT_EQ(folder.value().files.size(), 3U);
    EXPECT_EQ(folder.value().files[0].name, "a.flac");
    EXPECT_EQ(folder.value().files[1].name, "b.flac");
    EXPECT_EQ(folder.value().files[2].name, "disc 2/c.flac");
    EXPECT_EQ(folder.value().total_bytes(), 6U);

    auto group = plan_checksums({root / "single.iso", root / "album" / "disc 2", root / "single.iso"});
    ASSERT_TRUE(group.ok()) << group.error().message;
    EXPECT_EQ(group.value().main, (root / "checksums").lexically_normal());
    ASSERT_EQ(group.value().files.size(), 2U);
    EXPECT_EQ(group.value().files[0].name, "single.iso");
    EXPECT_EQ(group.value().files[1].name, "album/disc 2/c.flac");

    auto out = plan_checksums({root / "album" / "a.flac"}, root / "album" / "disc 2" / "list");
    ASSERT_TRUE(out.ok());
    EXPECT_EQ(out.value().files[0].name, "../a.flac");

    EXPECT_EQ(plan_checksums({}).error().code, ErrorCode::invalid_argument);
    EXPECT_EQ(plan_checksums({root / "nope"}).error().code, ErrorCode::not_found);
    std::filesystem::create_directories(root / "empty");
    EXPECT_EQ(plan_checksums({root / "empty"}).error().code, ErrorCode::invalid_argument);
}

/// Finds the kind of a checksum file from its name.
TEST(ChecksumFiles, KindOfFile) {
    EXPECT_EQ(checksum_kind_of_file("x.iso.md5"), ChecksumKind::md5);
    EXPECT_EQ(checksum_kind_of_file("x.SFV"), ChecksumKind::crc32);
    EXPECT_EQ(checksum_kind_of_file("x.sha3-256"), ChecksumKind::sha3_256);
    EXPECT_EQ(checksum_kind_of_file("x.sha512-256"), ChecksumKind::sha512_256);
    EXPECT_EQ(checksum_kind_of_file("SHA256SUMS"), ChecksumKind::sha256);
    EXPECT_EQ(checksum_kind_of_file("b3sums"), ChecksumKind::blake3);
    EXPECT_FALSE(checksum_kind_of_file("x.iso").has_value());
    EXPECT_TRUE(is_checksum_file_name("disc.b2"));
    EXPECT_FALSE(is_checksum_file_name("disc.bin"));
}

/// Reads the layouts of md5sum, BSD tags, SFV and xxhsum, with comments, escapes and digests in upper case.
TEST(ChecksumFiles, ParsesLayouts) {
    const std::string text = std::string("# comment\r\n\r\n") + kAbcSha256 + "  a b.iso\r\n" + kAbcSha256 +
                             " *bin.iso\nMD5 (tag (1).iso) = " + kAbcMd5 + "\n\\" + kAbcSha256 +
                             "  back\\\\slash\\nline\n";
    auto e = parse_checksum_text(text, ChecksumKind::sha256);
    ASSERT_TRUE(e.ok()) << e.error().message;
    ASSERT_EQ(e.value().size(), 4U);
    EXPECT_EQ(e.value()[0].name, "a b.iso");
    EXPECT_EQ(e.value()[0].kind, ChecksumKind::sha256);
    EXPECT_EQ(e.value()[1].name, "bin.iso");
    EXPECT_EQ(e.value()[2].name, "tag (1).iso");
    EXPECT_EQ(e.value()[2].kind, ChecksumKind::md5);
    EXPECT_EQ(e.value()[3].name, "back\\slash\nline");

    auto sfv = parse_checksum_text("; made by a tool\nTrack 01.wav 352441C2\n", ChecksumKind::crc32);
    ASSERT_TRUE(sfv.ok()) << sfv.error().message;
    ASSERT_EQ(sfv.value().size(), 1U);
    EXPECT_EQ(sfv.value()[0].name, "Track 01.wav");
    EXPECT_EQ(sfv.value()[0].expected, kAbcCrc32);

    auto xxh = parse_checksum_text("XXH3_78af5f94892f3950  abc\n", std::nullopt);
    ASSERT_TRUE(xxh.ok()) << xxh.error().message;
    EXPECT_EQ(xxh.value()[0].kind, ChecksumKind::xxh3_64);

    auto guessed = parse_checksum_text(std::string(kAbcMd5) + "  abc\n", std::nullopt);
    ASSERT_TRUE(guessed.ok());
    EXPECT_EQ(guessed.value()[0].kind, ChecksumKind::md5);

    auto bad = parse_checksum_text("ok\n" + std::string(kAbcMd5) + "  abc\n", std::nullopt);
    ASSERT_FALSE(bad.ok());
    EXPECT_NE(bad.error().message.find("Line 1"), std::string::npos);
    EXPECT_FALSE(parse_checksum_text(std::string(kAbcMd5) + "  abc\n", ChecksumKind::sha256).ok());
}

/// Writes the checksum files of a folder, then checks them, a changed file and a removed file.
TEST(ChecksumFiles, MakesAndChecks) {
    const TestDir dir;
    const auto album = dir.path() / "album";
    write(album / "one.wav", "abc");
    write(album / "two\\name.wav", "two");
    write(album / "sub" / "three.wav", "three");

    auto plan = plan_checksums({album});
    ASSERT_TRUE(plan.ok()) << plan.error().message;
    ChecksumKinds kinds;
    kinds.set(ChecksumKind::sha256);
    kinds.set(ChecksumKind::crc32);
    kinds.set(ChecksumKind::xxh3_64);
    usize calls = 0;
    auto run = make_checksums(plan.value(), kinds, [&](const ChecksumProgress& p) {
        ++calls;
        EXPECT_LE(p.done, p.total);
    });
    ASSERT_TRUE(run.ok()) << run.error().message;
    EXPECT_GT(calls, 0U);
    ASSERT_EQ(run.value().written.size(), 3U);
    const auto sha = read_text(album / "album.sha256");
    EXPECT_NE(sha.find(std::string(kAbcSha256) + "  one.wav\n"), std::string::npos) << sha;
    EXPECT_NE(sha.find("  sub/three.wav\n"), std::string::npos) << sha;
#ifndef _WIN32
    EXPECT_NE(sha.find("\\"), std::string::npos) << sha;
    EXPECT_NE(sha.find("  two\\\\name.wav\n"), std::string::npos) << sha;
#endif
    EXPECT_NE(read_text(album / "album.sfv").find("one.wav 352441C2"), std::string::npos);

    for (const auto& list : run.value().written) {
        auto check = check_checksum_file(list);
        ASSERT_TRUE(check.ok()) << check.error().message;
        EXPECT_TRUE(check.value().all_ok()) << list;
        EXPECT_EQ(check.value().entries.size(), 3U);
    }

    // The folder now has checksum files; a new plan skips them.
    EXPECT_EQ(plan_checksums({album}).value().files.size(), 3U);

    write(album / "one.wav", "abd");
    std::filesystem::remove(album / "sub" / "three.wav");
    auto check = check_checksum_file(album / "album.sha256");
    ASSERT_TRUE(check.ok()) << check.error().message;
    EXPECT_FALSE(check.value().all_ok());
    EXPECT_EQ(check.value().count(EntryStatus::mismatch), 1U);
    EXPECT_EQ(check.value().count(EntryStatus::missing), 1U);
    EXPECT_EQ(check.value().count(EntryStatus::ok), 1U);
    EXPECT_STREQ(entry_status_text(EntryStatus::mismatch), "FAILED");

    std::atomic<bool> cancel{true};
    EXPECT_EQ(make_checksums(plan.value(), kinds, {}, &cancel).error().code, ErrorCode::conflict);
    EXPECT_EQ(make_checksums(plan.value(), ChecksumKinds{}).error().code, ErrorCode::invalid_argument);
    EXPECT_EQ(check_checksum_file(album / "none.md5").error().code, ErrorCode::not_found);
}

/// Checks a list with Windows separators, as tools on Windows write them.
TEST(ChecksumFiles, ChecksBackslashNames) {
    const TestDir dir;
    write(dir.path() / "sub" / "f.bin", "abc");
    write(dir.path() / "list.md5", std::string(kAbcMd5) + " *sub\\f.bin\r\n");
    auto check = check_checksum_file(dir.path() / "list.md5");
    ASSERT_TRUE(check.ok()) << check.error().message;
    EXPECT_TRUE(check.value().all_ok());
}

}  // namespace
}  // namespace dc::dub
