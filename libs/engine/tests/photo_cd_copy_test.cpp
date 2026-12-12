// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <gtest/gtest.h>

#include <deckcast/base/crypto.hpp>
#include <deckcast/base/types.hpp>

#include <zlib.h>

#include <atomic>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "deckcast/dub/photo_cd_copy.hpp"
#include "test_dir.hpp"

namespace dc::dub {
namespace {

/// The SHA-256 of the upright Base RGB of picture 1 (image A, rotation code 1), Kodak colour.
constexpr const char* kPictureOneBase = "329c843b2cfd8f5d3b78ffcede1eba987f5ce82cca704ebcf7e190275dbfe446";
/// The SHA-256 of the Base RGB of picture 2 (image B, rotation code 0), Kodak colour.
constexpr const char* kPictureTwoBase = "64d2db36b4c15e003a911aaa41b5943c6b500e61f8fddb262dce48ad0889e14a";

/// Gives the SHA-256 of bytes as hexadecimal text.
std::string hash(std::span<const u8> bytes) {
    Sha256 digest;
    digest.update(bytes);
    const auto sum = digest.finish();
    return to_hex(sum);
}

/// Gunzips a vector file of core into a folder, and gives the path of the new file.
std::filesystem::path gunzip(const std::string& name, const std::filesystem::path& dir, const std::string& as) {
    const auto source = std::filesystem::path(DUB_PCD_VECTORS) / name;
    gzFile in = gzopen(source.string().c_str(), "rb");
    EXPECT_NE(in, nullptr) << source;
    const auto target = dir / as;
    std::ofstream out(target, std::ios::binary);
    std::vector<char> part(1U << 16U);
    for (int got = gzread(in, part.data(), 1U << 16U); got > 0; got = gzread(in, part.data(), 1U << 16U)) {
        out.write(part.data(), got);
    }
    gzclose(in);
    return target;
}

/// Writes the disc image and its CUE sheet into a folder, and gives the CUE sheet.
std::filesystem::path disc_image(const std::filesystem::path& dir) {
    gunzip("DISC.BIN.gz", dir, "DISC.BIN");
    const auto cue = dir / "DISC.CUE";
    std::filesystem::copy_file(std::filesystem::path(DUB_PCD_VECTORS) / "DISC.CUE", cue);
    return cue;
}

/// Reads a PNG file of 8-bit RGB back to its pixels: it inflates the IDAT chunks and undoes the
/// row filters (None, Sub and Up only, which is enough for the writer).
fs::PcdRgb read_png(const std::filesystem::path& file) {
    const auto bytes = test::read_file(file);
    fs::PcdRgb out;
    std::vector<u8> packed;
    auto be32 = [&](usize at) {
        return (u32{bytes[at]} << 24U) | (u32{bytes[at + 1]} << 16U) | (u32{bytes[at + 2]} << 8U) | bytes[at + 3];
    };
    for (usize at = 8; at + 12 <= bytes.size();) {
        const u32 length = be32(at);
        const std::string type(bytes.begin() + static_cast<std::ptrdiff_t>(at + 4),
                               bytes.begin() + static_cast<std::ptrdiff_t>(at + 8));
        if (type == "IHDR") {
            out.width = be32(at + 8);
            out.height = be32(at + 12);
        } else if (type == "IDAT") {
            packed.insert(packed.end(), bytes.begin() + static_cast<std::ptrdiff_t>(at + 8),
                          bytes.begin() + static_cast<std::ptrdiff_t>(at + 8 + length));
        }
        at += 12U + length;
    }
    const usize stride = usize{out.width} * 3;
    std::vector<u8> rows((stride + 1) * out.height);
    uLongf size = static_cast<uLongf>(rows.size());
    EXPECT_EQ(uncompress(rows.data(), &size, packed.data(), static_cast<uLong>(packed.size())), Z_OK);
    out.rgb.resize(stride * out.height);
    for (u32 y = 0; y < out.height; ++y) {
        const u8* row = rows.data() + usize{y} * (stride + 1);
        u8* dst = out.rgb.data() + usize{y} * stride;
        for (usize i = 0; i < stride; ++i) {
            const u8 left = i >= 3 ? dst[i - 3] : 0;
            const u8 up = y > 0 ? dst[i - stride] : 0;
            const u8 prediction = row[0] == 1 ? left : row[0] == 2 ? up : 0;
            dst[i] = static_cast<u8>(row[i + 1] + prediction);
        }
    }
    return out;
}

/// The disc image opens through its CUE sheet and lists two pictures.
TEST(PhotoCdCopy, OpensTheDiscImage) {
    test::TestDir dir;
    auto image = PhotoCdImage::open(disc_image(dir.path()));
    ASSERT_TRUE(image.ok()) << image.error().message;
    const auto& disc = image.value()->disc();
    ASSERT_TRUE(disc.info.has_value());
    EXPECT_EQ(disc.info->images.size(), 2U);
    ASSERT_EQ(disc.pictures.size(), 2U);
    EXPECT_EQ(disc.pictures[0].name, "IMG0001.PCD");
    EXPECT_EQ(disc.pictures[0].info.top, fs::PcdLevel::base);
    EXPECT_EQ(disc.pictures[0].info.rotation, 1U);
    EXPECT_EQ(disc.pictures[1].info.top, fs::PcdLevel::sixteen_base);

    // The BIN file alone opens too: its first bytes are a sector sync.
    EXPECT_TRUE(PhotoCdImage::open(dir.path() / "DISC.BIN").ok());
}

/// The thumbnails come from OVERVIEW.PCD, upright.
TEST(PhotoCdCopy, GivesUprightThumbnails) {
    test::TestDir dir;
    auto image = PhotoCdImage::open(disc_image(dir.path()));
    ASSERT_TRUE(image.ok());
    auto one = image.value()->thumbnail(1);
    ASSERT_TRUE(one.ok()) << one.error().message;
    EXPECT_EQ(one.value().width, 128U);
    EXPECT_EQ(one.value().height, 192U);
    auto two = image.value()->thumbnail(2);
    ASSERT_TRUE(two.ok());
    EXPECT_EQ(two.value().width, 192U);
    EXPECT_FALSE(image.value()->thumbnail(3).ok());
}

/// A copy at Base writes PNG files with the pixels of the reader.
TEST(PhotoCdCopy, CopiesToPng) {
    test::TestDir dir;
    PhotoCdCopySettings settings;
    settings.output_dir = dir.path() / "out";
    std::vector<f64> steps;
    auto report = copy_photo_cd_file(disc_image(dir.path()), settings, [&](int, f64 p) { steps.push_back(p); });
    ASSERT_TRUE(report.ok()) << report.error().message;
    ASSERT_EQ(report.value().pictures.size(), 2U);
    EXPECT_EQ(report.value().pictures[0].output.filename(), "IMG0001.png");
    EXPECT_EQ(report.value().pictures[0].width, 512U);
    EXPECT_EQ(report.value().pictures[0].height, 768U);
    EXPECT_EQ(steps.back(), 1.0);

    const auto one = read_png(report.value().pictures[0].output);
    EXPECT_EQ(one.width, 512U);
    EXPECT_EQ(hash(one.rgb), kPictureOneBase);
    const auto two = read_png(report.value().pictures[1].output);
    EXPECT_EQ(hash(two.rgb), kPictureTwoBase);
}

/// A copy to TIFF holds the pixels as one strip after the 8-byte header.
TEST(PhotoCdCopy, CopiesToTiff) {
    test::TestDir dir;
    PhotoCdCopySettings settings;
    settings.output_dir = dir.path() / "out";
    settings.format = PictureFormat::tiff;
    settings.pictures = {2};
    auto report = copy_photo_cd_file(disc_image(dir.path()), settings);
    ASSERT_TRUE(report.ok()) << report.error().message;
    ASSERT_EQ(report.value().pictures.size(), 1U);
    const auto bytes = test::read_file(report.value().pictures[0].output);
    ASSERT_GT(bytes.size(), 8U + 768U * 512U * 3U);
    EXPECT_EQ(bytes[0], 'I');
    EXPECT_EQ(bytes[2], 42U);
    EXPECT_EQ(hash(std::span<const u8>(bytes).subspan(8, 768U * 512U * 3U)), kPictureTwoBase);
}

/// A level that a picture does not have gives its highest level.
TEST(PhotoCdCopy, UsesTheHighestLevelOfEachPicture) {
    test::TestDir dir;
    auto image = PhotoCdImage::open(disc_image(dir.path()));
    ASSERT_TRUE(image.ok());
    PhotoCdCopySettings settings;
    settings.output_dir = dir.path() / "out";
    settings.level = fs::PcdLevel::four_base;
    auto report = copy_photo_cd(*image.value(), settings);
    ASSERT_TRUE(report.ok()) << report.error().message;
    EXPECT_EQ(report.value().pictures[0].level, fs::PcdLevel::base);
    EXPECT_EQ(report.value().pictures[1].level, fs::PcdLevel::four_base);
    EXPECT_EQ(report.value().pictures[1].width, 1536U);
    EXPECT_EQ(report.value().pictures[1].bad_rows, 0U);
}

/// Wrong numbers, files that exist and a cancel fail before or during the copy.
TEST(PhotoCdCopy, RefusesBadRequests) {
    test::TestDir dir;
    auto image = PhotoCdImage::open(disc_image(dir.path()));
    ASSERT_TRUE(image.ok());
    PhotoCdCopySettings settings;
    settings.output_dir = dir.path() / "out";
    settings.pictures = {3};
    auto bad = copy_photo_cd(*image.value(), settings);
    ASSERT_FALSE(bad.ok());
    EXPECT_EQ(bad.error().code, ErrorCode::invalid_argument);

    settings.pictures = {1};
    ASSERT_TRUE(copy_photo_cd(*image.value(), settings).ok());
    auto again = copy_photo_cd(*image.value(), settings);
    ASSERT_FALSE(again.ok());
    EXPECT_EQ(again.error().code, ErrorCode::conflict);
    settings.overwrite = true;
    EXPECT_TRUE(copy_photo_cd(*image.value(), settings).ok());

    std::atomic<bool> cancel{true};
    auto cancelled = copy_photo_cd(*image.value(), settings, {}, &cancel);
    ASSERT_FALSE(cancelled.ok());
    EXPECT_EQ(cancelled.error().code, ErrorCode::conflict);

    std::ofstream(dir.path() / "empty.iso") << "not a disc";
    EXPECT_FALSE(PhotoCdImage::open(dir.path() / "empty.iso").ok());
}

/// One Image Pac file converts to a picture file, upright or as stored.
TEST(PhotoCdCopy, ConvertsOneImagePac) {
    test::TestDir dir;
    const auto pac = gunzip("IMG_A_BASE.PCD.gz", dir.path(), "IMG0001.PCD");
    PhotoCdCopySettings settings;
    auto result = convert_image_pac(pac, dir.path() / "a.png", settings);
    ASSERT_TRUE(result.ok()) << result.error().message;
    EXPECT_EQ(hash(read_png(dir.path() / "a.png").rgb), kPictureOneBase);

    settings.upright = false;
    ASSERT_TRUE(convert_image_pac(pac, dir.path() / "b.png", settings).ok());
    const auto stored = read_png(dir.path() / "b.png");
    EXPECT_EQ(stored.width, 768U);
    EXPECT_EQ(hash(stored.rgb), "6448787ec627ea4e1904575cfbdbf8ed6a93245f0d8f2a92290c27eed374511b");
}

/// The PNG writer refuses a picture with no pixels.
TEST(PhotoCdCopy, PngNeedsPixels) {
    EXPECT_FALSE(encode_png(fs::PcdRgb{}).ok());
    EXPECT_STREQ(to_string(PictureFormat::tiff), "tiff");
}

}  // namespace
}  // namespace dc::dub
