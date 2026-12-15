// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <gtest/gtest.h>

#include <deckcast/base/types.hpp>
#include <deckcast/fs/cd_sector.hpp>

#include <zlib.h>

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "deckcast/dub/photo_cd_copy.hpp"
#include "deckcast/dub/photo_cd_make.hpp"
#include "test_dir.hpp"

namespace dc::dub {
namespace {

/// Makes an RGB test picture with smooth colours.
fs::PcdRgb test_picture(u32 width, u32 height) {
    fs::PcdRgb p{width, height, {}};
    p.rgb.resize(usize{width} * height * 3);
    for (u32 y = 0; y < height; ++y) {
        for (u32 x = 0; x < width; ++x) {
            u8* px = p.rgb.data() + (usize{y} * width + x) * 3;
            px[0] = static_cast<u8>(40 + x * 160 / width);
            px[1] = static_cast<u8>(60 + y * 140 / height);
            px[2] = static_cast<u8>(120);
        }
    }
    return p;
}

/// Writes a picture as a PNG file with the encoder of the Photo CD copy.
std::filesystem::path write_png_file(const fs::PcdRgb& picture, const std::filesystem::path& file) {
    const auto png = encode_png(picture);
    EXPECT_TRUE(png.ok());
    std::ofstream(file, std::ios::binary)
        .write(reinterpret_cast<const char*>(png.value().data()), static_cast<std::streamsize>(png.value().size()));
    return file;
}

/// Gives the largest difference of two pictures of the same size, over the inner part (without a
/// border of 4 pixels, where the chroma of the edges differs most).
int max_difference(const fs::PcdRgb& a, const fs::PcdRgb& b) {
    int worst = 0;
    for (u32 y = 4; y + 4 < a.height; ++y) {
        for (u32 x = 4; x + 4 < a.width; ++x) {
            for (usize c = 0; c < 3; ++c) {
                const usize at = (usize{y} * a.width + x) * 3 + c;
                worst = std::max(worst, std::abs(int{a.rgb[at]} - int{b.rgb[at]}));
            }
        }
    }
    return worst;
}

/// The extensions that a new Photo CD takes, and the sorted list of a folder.
TEST(PhotoCdMake, ListsTheSources) {
    EXPECT_TRUE(is_photo_cd_source("a.JPG"));
    EXPECT_TRUE(is_photo_cd_source("a.jpeg"));
    EXPECT_TRUE(is_photo_cd_source("a.png"));
    EXPECT_TRUE(is_photo_cd_source("IMG0001.PCD"));
    EXPECT_FALSE(is_photo_cd_source("a.txt"));
    EXPECT_FALSE(is_photo_cd_source("png"));
    test::TestDir dir;
    for (const char* name : {"b.png", "a.jpg", "notes.txt", "c.PCD"}) {
        std::ofstream(dir.path() / name) << "x";
    }
    std::filesystem::create_directory(dir.path() / "sub.png");
    auto list = list_photo_cd_sources(dir.path());
    ASSERT_TRUE(list.ok());
    ASSERT_EQ(list.value().size(), 3U);
    EXPECT_EQ(list.value()[0].filename(), "a.jpg");
    EXPECT_EQ(list.value()[1].filename(), "b.png");
    EXPECT_EQ(list.value()[2].filename(), "c.PCD");
    EXPECT_FALSE(list_photo_cd_sources(dir.path() / "missing").ok());
}

/// A PNG file reads back with the same pixels; other data fails.
TEST(PhotoCdMake, ReadsPictures) {
    test::TestDir dir;
    const auto picture = test_picture(64, 48);
    auto read = read_picture_file(write_png_file(picture, dir.path() / "p.png"));
    ASSERT_TRUE(read.ok()) << read.error().message;
    EXPECT_EQ(read.value().width, 64U);
    EXPECT_EQ(read.value().height, 48U);
    EXPECT_EQ(read.value().rgb, picture.rgb);
    std::ofstream(dir.path() / "bad.jpg") << "not a picture";
    EXPECT_EQ(read_picture_file(dir.path() / "bad.jpg").error().code, ErrorCode::parse);
    EXPECT_EQ(read_picture_file(dir.path() / "missing.png").error().code, ErrorCode::not_found);
}

/// The CUE sheet has one Mode 2 track.
TEST(PhotoCdMake, CueText) {
    EXPECT_EQ(photo_cd_cue_text("DISC.BIN"),
              "FILE \"DISC.BIN\" BINARY\n  TRACK 01 MODE2/2352\n    INDEX 01 00:00:00\n");
}

/// A new disc from two pictures (one portrait) opens with the Photo CD copy, each sector is correct,
/// and the pictures come back close to the sources.
TEST(PhotoCdMake, MakesADiscThatReadsBack) {
    test::TestDir dir;
    const auto landscape = test_picture(768, 512);
    const auto portrait = test_picture(512, 768);
    PhotoCdMakeSettings settings;
    settings.pictures = {write_png_file(landscape, dir.path() / "1.png"),
                         write_png_file(portrait, dir.path() / "2.png")};
    settings.output = dir.path() / "NEW.BIN";
    settings.level = fs::PcdLevel::base;
    settings.created = 1'765'540'800;
    std::vector<int> seen;
    auto report = make_photo_cd(settings, [&](int picture, f64) { seen.push_back(picture); });
    ASSERT_TRUE(report.ok()) << report.error().message;
    EXPECT_EQ(report.value().pictures, 2);
    EXPECT_EQ(report.value().serial, "DUB765540800");
    EXPECT_EQ(seen, (std::vector<int>{1, 2, 0, 0}));
    EXPECT_FALSE(std::filesystem::exists(dir.path() / "NEW.BIN.pacs.tmp"));
    const auto bin = test::read_file(report.value().bin);
    ASSERT_EQ(bin.size(), report.value().sectors * fs::kRawSectorBytes);
    for (usize s = 0; s < report.value().sectors; ++s) {
        ASSERT_TRUE(dc::fs::check_cd_sector(
            std::span<const u8, fs::kRawSectorBytes>(bin.data() + s * fs::kRawSectorBytes, fs::kRawSectorBytes)))
            << s;
    }

    auto image = PhotoCdImage::open(report.value().cue);
    ASSERT_TRUE(image.ok()) << image.error().message;
    const auto& disc = image.value()->disc();
    ASSERT_EQ(disc.pictures.size(), 2U);
    ASSERT_TRUE(disc.info.has_value());
    EXPECT_EQ(disc.info->serial, "DUB765540800");
    EXPECT_EQ(disc.pictures[1].info.rotation, 1);
    for (int number : {1, 2}) {
        auto pac = image.value()->read_pac(number);
        ASSERT_TRUE(pac.ok());
        auto rgb = decode_picture(pac.value(), fs::PcdLevel::base, fs::PcdColor::kodak, true);
        ASSERT_TRUE(rgb.ok());
        const auto& source = number == 1 ? landscape : portrait;
        ASSERT_EQ(rgb.value().width, source.width);
        ASSERT_EQ(rgb.value().height, source.height);
        EXPECT_LE(max_difference(rgb.value(), source), 4) << number;
        EXPECT_TRUE(image.value()->thumbnail(number).ok());
    }
}

/// The make refuses bad settings, an output that exists, and a cancel; it leaves no partial files.
TEST(PhotoCdMake, Refuses) {
    test::TestDir dir;
    PhotoCdMakeSettings settings;
    settings.output = dir.path() / "NEW.BIN";
    EXPECT_EQ(make_photo_cd(settings).error().code, ErrorCode::invalid_argument);
    settings.pictures = {write_png_file(test_picture(96, 64), dir.path() / "1.png")};
    settings.level = fs::PcdLevel::base4;
    EXPECT_EQ(make_photo_cd(settings).error().code, ErrorCode::invalid_argument);
    settings.level = fs::PcdLevel::base;

    std::ofstream(dir.path() / "NEW.CUE") << "x";
    std::ofstream(dir.path() / "NEW.cue") << "x";
    EXPECT_EQ(make_photo_cd(settings).error().code, ErrorCode::conflict);
    std::filesystem::remove(dir.path() / "NEW.CUE");
    std::filesystem::remove(dir.path() / "NEW.cue");

    std::atomic<bool> cancel{true};
    EXPECT_EQ(make_photo_cd(settings, {}, &cancel).error().code, ErrorCode::conflict);
    EXPECT_FALSE(std::filesystem::exists(settings.output));
    EXPECT_FALSE(std::filesystem::exists(dir.path() / "NEW.BIN.pacs.tmp"));

    std::ofstream(dir.path() / "bad.PCD") << "not an image pac";
    settings.pictures = {dir.path() / "bad.PCD"};
    EXPECT_FALSE(make_photo_cd(settings).ok());
    EXPECT_FALSE(std::filesystem::exists(settings.output));
}

/// Image Pacs of another disc are copied to the new disc as they are.
TEST(PhotoCdMake, KeepsImagePacs) {
    test::TestDir dir;
    const auto source = std::filesystem::path(DUB_PCD_VECTORS) / "IMG_A_BASE.PCD.gz";
    gzFile in = gzopen(source.string().c_str(), "rb");
    ASSERT_NE(in, nullptr);
    std::vector<u8> pac;
    std::vector<u8> part(1U << 16U);
    for (int got = gzread(in, part.data(), 1U << 16U); got > 0; got = gzread(in, part.data(), 1U << 16U)) {
        pac.insert(pac.end(), part.begin(), part.begin() + got);
    }
    gzclose(in);
    const auto pac_file = dir.path() / "IMG0001.PCD";
    std::ofstream(pac_file, std::ios::binary)
        .write(reinterpret_cast<const char*>(pac.data()), static_cast<std::streamsize>(pac.size()));
    PhotoCdMakeSettings settings;
    settings.pictures = {pac_file};
    settings.output = dir.path() / "OUT" / "COPY.BIN";
    std::filesystem::create_directory(dir.path() / "OUT");
    settings.serial = "TEST00000001";
    auto report = make_photo_cd(settings);
    ASSERT_TRUE(report.ok()) << report.error().message;
    auto image = PhotoCdImage::open(report.value().cue);
    ASSERT_TRUE(image.ok()) << image.error().message;
    auto back = image.value()->read_pac(1);
    ASSERT_TRUE(back.ok());
    EXPECT_EQ(back.value(), pac);
}

}  // namespace
}  // namespace dc::dub
