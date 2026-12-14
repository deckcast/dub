// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <gtest/gtest.h>

#include <deckcast/base/types.hpp>
#include <deckcast/dub/forensic_image.hpp>
#include <deckcast/dub/image_browse.hpp>
#include <deckcast/fs/block_sink.hpp>
#include <deckcast/fs/iso_builder.hpp>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "test_dir.hpp"

namespace dc::dub {
namespace {

using test::read_file;
using test::TestDir;

/// Gives size bytes of a pattern that depends on seed and does not compress to nothing.
std::vector<u8> pattern(usize size, u8 seed) {
    std::vector<u8> out(size);
    u32 x = 0x9E3779B9U + seed;
    for (usize i = 0; i < size; ++i) {
        x = x * 1664525U + 1013904223U;
        out[i] = static_cast<u8>(x >> 24U);
    }
    return out;
}

/// Writes bytes to a file and makes its folder.
void write_file(const std::filesystem::path& file, const std::vector<u8>& data) {
    std::filesystem::create_directories(file.parent_path());
    std::ofstream out(file, std::ios::binary);
    out.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
}

/// Writes an ISO file with two files: /DATA/BIG.BIN (200 kB) and /README.TXT.
std::vector<u8> write_iso(const std::filesystem::path& file) {
    auto big = pattern(200000, 1);
    const auto readme = pattern(10, 2);
    fs::IsoBuilder builder;
    fs::DateTime date;
    date.year = 2026;
    date.month = 12;
    date.day = 14;
    EXPECT_TRUE(builder.add_file("/DATA/BIG.BIN", big.size(), date, fs::bytes_reader(big)).ok());
    EXPECT_TRUE(builder.add_file("/README.TXT", readme.size(), date, fs::bytes_reader(readme)).ok());
    fs::IsoBuildOptions options;
    options.header.label = "EVIDENCE";
    auto sink = fs::FileSink::create(file, 2048);
    EXPECT_TRUE(sink.ok());
    if (sink.ok()) {
        EXPECT_TRUE(builder.build(*sink.value(), options).ok());
    }
    return big;
}

/// Gives the formats from their names and from extensions, case ignored.
TEST(ForensicImage, NamesTheFormats) {
    EXPECT_EQ(forensic_format_from_name("E01"), ForensicFormat::e01);
    EXPECT_EQ(forensic_format_from_name("ex01"), ForensicFormat::ex01);
    EXPECT_EQ(forensic_format_from_name("L01"), ForensicFormat::l01);
    EXPECT_FALSE(forensic_format_from_name("iso"));
    EXPECT_EQ(forensic_format_of("case/disk.Ex01"), ForensicFormat::ex01);
    EXPECT_EQ(forensic_format_of("case/files.l01"), ForensicFormat::l01);
    EXPECT_FALSE(forensic_format_of("case/disk"));
    EXPECT_STREQ(to_string(ForensicFormat::ex01), "Ex01");
}

/// Writes an ISO file as E01 and as Ex01, checks each image, and opens its files with the image browser.
TEST(ForensicImage, WritesChecksAndBrowsesADiscImage) {
    TestDir dir;
    const auto big = write_iso(dir.path() / "in.iso");
    const auto iso = read_file(dir.path() / "in.iso");
    for (const auto format : {ForensicFormat::e01, ForensicFormat::ex01}) {
        ForensicMakeOptions options;
        options.format = format;
        options.info.case_number = "2026-77";
        options.info.examiner = "Dub test";
        auto made = make_forensic_image(dir.path() / "in.iso", dir.path() / "disc", options);
        ASSERT_TRUE(made.ok()) << made.error().message;
        ASSERT_EQ(made.value().files.size(), 1U);
        const auto first = made.value().files[0];
        EXPECT_EQ(first.extension(), format == ForensicFormat::e01 ? ".E01" : ".Ex01");
        EXPECT_EQ(made.value().media_bytes, iso.size());
        EXPECT_TRUE(is_forensic_image(first));

        auto checked = verify_forensic_image(first);
        ASSERT_TRUE(checked.ok()) << checked.error().message;
        EXPECT_TRUE(checked.value().ok());
        EXPECT_EQ(checked.value().md5_match, true);
        EXPECT_EQ(checked.value().sha1_match, true);
        EXPECT_EQ(checked.value().md5, made.value().md5);
        EXPECT_EQ(checked.value().info.info.case_number, "2026-77");
        EXPECT_EQ(checked.value().info.version, format == ForensicFormat::e01 ? 1 : 2);

        auto browser = open_image_browser(first);
        ASSERT_TRUE(browser.ok()) << browser.error().message;
        auto& b = *browser.value();
        EXPECT_EQ(b.info().format, fs::ImageFormat::ewf);
        EXPECT_EQ(b.info().label, "EVIDENCE");
        std::vector<u8> data(big.size());
        auto n = b.read("/DATA/BIG.BIN", 0, data);
        ASSERT_TRUE(n.ok()) << n.error().message;
        EXPECT_EQ(n.value(), big.size());
        EXPECT_EQ(data, big);
    }
}

/// Writes a folder as L01, checks it, browses it, and finds a changed byte.
TEST(ForensicImage, WritesChecksAndBrowsesLogicalEvidence) {
    TestDir dir;
    const auto notes = pattern(100000, 3);
    const auto photo = pattern(5000, 4);
    write_file(dir.path() / "case" / "notes.txt", notes);
    write_file(dir.path() / "case" / "pictures" / "photo.jpg", photo);

    ForensicMakeOptions options;
    options.format = ForensicFormat::l01;
    options.compression = fs::EwfCompression::none;  // The changed byte below must land in stored data.
    options.info.description = "Case folder";
    auto made = make_forensic_image(dir.path() / "case", dir.path() / "files", options);
    ASSERT_TRUE(made.ok()) << made.error().message;
    const auto first = made.value().files[0];
    EXPECT_EQ(first.extension(), ".L01");
    EXPECT_EQ(made.value().entries, 4U);  // case, case/notes.txt, case/pictures, case/pictures/photo.jpg.

    auto checked = verify_forensic_image(first);
    ASSERT_TRUE(checked.ok()) << checked.error().message;
    EXPECT_TRUE(checked.value().ok());
    EXPECT_TRUE(checked.value().info.logical);
    EXPECT_EQ(checked.value().files, 2U);
    EXPECT_EQ(checked.value().files_checked, 2U);

    {
        auto browser = open_image_browser(first);
        ASSERT_TRUE(browser.ok()) << browser.error().message;
        auto& b = *browser.value();
        EXPECT_EQ(b.info().file_system, BrowseFileSystem::logical);
        EXPECT_EQ(b.info().label, "Case folder");
        auto root = b.list("/case");
        ASSERT_TRUE(root.ok()) << root.error().message;
        ASSERT_EQ(root.value().size(), 2U);
        EXPECT_EQ(root.value()[0].name, "pictures");  // Folders first.
        EXPECT_EQ(root.value()[1].name, "notes.txt");
        EXPECT_EQ(root.value()[1].size, notes.size());
        auto report = b.extract("/case", dir.path() / "out");
        ASSERT_TRUE(report.ok()) << report.error().message;
        EXPECT_EQ(report.value().files, 2U);
        EXPECT_EQ(read_file(dir.path() / "out" / "case" / "pictures" / "photo.jpg"), photo);
    }

    // Change one byte of the stored data of notes.txt: its chunk checksum and its digest no longer agree.
    auto bytes = read_file(first);
    const auto at = std::search(bytes.begin(), bytes.end(), notes.begin() + 40000, notes.begin() + 40064);
    ASSERT_NE(at, bytes.end());
    *at ^= 0xFFU;
    write_file(first, bytes);
    auto bad = verify_forensic_image(first);
    ASSERT_TRUE(bad.ok()) << bad.error().message;
    EXPECT_FALSE(bad.value().ok());
    EXPECT_GE(bad.value().bad_chunks, 1U);
}

/// Refuses a folder for E01 and a missing source.
TEST(ForensicImage, RefusesABadSource) {
    TestDir dir;
    std::filesystem::create_directories(dir.path() / "folder");
    ForensicMakeOptions options;
    EXPECT_EQ(make_forensic_image(dir.path() / "folder", dir.path() / "x", options).error().code,
              ErrorCode::invalid_argument);
    EXPECT_EQ(make_forensic_image(dir.path() / "missing.iso", dir.path() / "x", options).error().code,
              ErrorCode::not_found);
    write_file(dir.path() / "plain.bin", pattern(100, 5));
    EXPECT_FALSE(is_forensic_image(dir.path() / "plain.bin"));
    EXPECT_FALSE(verify_forensic_image(dir.path() / "plain.bin").ok());
}

}  // namespace
}  // namespace dc::dub
