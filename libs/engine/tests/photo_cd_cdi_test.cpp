// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <gtest/gtest.h>

#include <deckcast/base/types.hpp>
#include <deckcast/formats/cdi_image.hpp>
#include <deckcast/formats/os9_module.hpp>
#include <deckcast/fs/cd_sector.hpp>
#include <deckcast/fs/iso9660.hpp>
#include <deckcast/fs/photo_cd.hpp>

#include <filesystem>
#include <fstream>
#include <map>
#include <string>
#include <vector>

#include "deckcast/dub/photo_cd_cdi.hpp"
#include "deckcast/dub/photo_cd_copy.hpp"
#include "deckcast/dub/photo_cd_make.hpp"
#include "test_dir.hpp"

namespace dc::dub {
namespace {

/// Makes an RGB picture of one colour.
fs::PcdRgb flat_picture(u32 width, u32 height, u8 r, u8 g, u8 b) {
    fs::PcdRgb p{width, height, {}};
    p.rgb.resize(usize{width} * height * 3);
    for (usize i = 0; i < p.rgb.size(); i += 3) {
        p.rgb[i] = r;
        p.rgb[i + 1] = g;
        p.rgb[i + 2] = b;
    }
    return p;
}

/// Decodes a picture file of the CDI folder to RGB.
std::vector<u8> decode_picture_file(const std::vector<u8>& file) {
    formats::CdiDyuvImage image;
    image.width = kCdiPictureWidth;
    image.height = kCdiPictureHeight;
    const auto pixels = static_cast<std::ptrdiff_t>(u64{kCdiPictureWidth} * kCdiPictureHeight);
    image.pixels.assign(file.begin(), file.begin() + pixels);
    for (u32 line = 0; line < kCdiPictureHeight; ++line) {
        const usize at = static_cast<usize>(pixels) + 3 * usize{line};
        image.starts.push_back({file[at], file[at + 1], file[at + 2]});
    }
    return formats::decode_dyuv(image);
}

/// Gives the green value of a pixel of a decoded picture.
int green(const std::vector<u8>& rgb, u32 x, u32 y) {
    return rgb[(usize{y} * kCdiPictureWidth + x) * 3 + 1];
}

/// The viewer module is a correct OS-9 program with the code at its entry.
TEST(PhotoCdCdi, ViewerModule) {
    ASSERT_GT(photo_cd_viewer_code().size(), 1000U);
    EXPECT_EQ(photo_cd_viewer_code().size() % 2, 0U);
    auto module = photo_cd_viewer_module();
    ASSERT_TRUE(module.ok()) << module.error().message;
    auto info = formats::read_os9_module(module.value());
    ASSERT_TRUE(info.ok()) << info.error().message;
    EXPECT_EQ(info.value().name, kPhotoCdViewerModule);
    EXPECT_EQ(info.value().type, formats::Os9ModuleType::program);
    EXPECT_EQ(info.value().stack_size, 4096U);
    const auto code = photo_cd_viewer_code();
    EXPECT_TRUE(std::equal(code.begin(), code.end(), module.value().begin() + info.value().entry));
}

/// The index and the picture names have the fixed formats of the viewer.
TEST(PhotoCdCdi, IndexAndNames) {
    const std::vector<u8> expected{'D', 'C', 'P', 'V', 0, 1, 0x01, 0x02, 0, 8, 0, 0, 0, 0, 0, 0};
    EXPECT_EQ(photo_cd_cdi_index(0x0102, 8), expected);
    EXPECT_EQ(photo_cd_cdi_picture_name(1), "P0001.DYV");
    EXPECT_EQ(photo_cd_cdi_picture_name(9999), "P9999.DYV");
}

/// A landscape picture fills the width in the middle lines; a portrait picture fills the 240
/// middle lines; the rest is black.
TEST(PhotoCdCdi, FitsThePicture) {
    auto wide = photo_cd_cdi_picture(flat_picture(3072, 2048, 30, 200, 30));
    ASSERT_TRUE(wide.ok()) << wide.error().message;
    ASSERT_EQ(wide.value().size(), kCdiPictureBytes);
    auto rgb = decode_picture_file(wide.value());
    EXPECT_GT(green(rgb, 192, 140), 150);  // the middle
    EXPECT_LT(green(rgb, 192, 10), 20);    // above the 240 safe lines
    EXPECT_LT(green(rgb, 192, 270), 20);   // below them
    EXPECT_LT(green(rgb, 4, 140), 20);     // 3:2 at 240 lines is 360 wide: black at the sides
    EXPECT_GT(green(rgb, 20, 140), 150);

    auto tall = photo_cd_cdi_picture(flat_picture(512, 768, 30, 200, 30));
    ASSERT_TRUE(tall.ok());
    rgb = decode_picture_file(tall.value());
    EXPECT_GT(green(rgb, 192, 30), 150);
    EXPECT_LT(green(rgb, 60, 140), 20);  // 160 wide in the middle
    EXPECT_LT(green(rgb, 192, 10), 20);

    EXPECT_FALSE(photo_cd_cdi_picture({}).ok());
}

/// A new Photo CD has the viewer, the index and a DYUV file for each picture in the CDI folder,
/// and the application identifier names the viewer.
TEST(PhotoCdCdi, MakesADiscWithTheViewer) {
    test::TestDir dir;
    const auto png = encode_png(flat_picture(768, 512, 200, 100, 50));
    ASSERT_TRUE(png.ok());
    const auto file = dir.path() / "1.png";
    std::ofstream(file, std::ios::binary)
        .write(reinterpret_cast<const char*>(png.value().data()), static_cast<std::streamsize>(png.value().size()));
    PhotoCdMakeSettings settings;
    settings.pictures = {file, file};
    settings.output = dir.path() / "CDI.BIN";
    settings.level = fs::PcdLevel::base;
    settings.created = 1'765'540'800;
    settings.cdi_hold_seconds = 5;
    auto report = make_photo_cd(settings);
    ASSERT_TRUE(report.ok()) << report.error().message;
    EXPECT_TRUE(report.value().cdi_viewer);

    fs::MemorySource source(test::read_file(report.value().bin), fs::kRawSectorBytes);
    fs::RawSectorSource sectors(source);
    auto volume = fs::open_iso9660(sectors);
    ASSERT_TRUE(volume.ok()) << volume.error().message;
    EXPECT_EQ(volume.value().info().application, kPhotoCdViewerPath);
    EXPECT_EQ(volume.value().info().system, "CD-RTOS CD-BRIDGE");
    std::map<std::string, std::vector<u8>> files;
    auto walked = volume.value().walk([&](const std::string& path, const fs::Entry& entry) {
        if (path.starts_with("/CDI/") && !entry.extents.empty()) {
            std::vector<u8> bytes(entry.extents.front().length);
            EXPECT_TRUE(volume.value().read(entry, 0, bytes).ok());
            files[path.substr(5, path.find(';') - 5)] = std::move(bytes);
        }
        return true;
    });
    ASSERT_TRUE(walked.ok());
    ASSERT_EQ(files.size(), 4U);
    EXPECT_EQ(files["PICTURES.DAT"], photo_cd_cdi_index(2, 5));
    EXPECT_TRUE(formats::read_os9_module(files["CDI_DCPC.APP"]).ok());
    ASSERT_EQ(files["P0002.DYV"].size(), kCdiPictureBytes);
    const auto rgb = decode_picture_file(files["P0002.DYV"]);
    const usize middle = (usize{140} * kCdiPictureWidth + 192) * 3;
    EXPECT_NEAR(rgb[middle], 200, 12);
    EXPECT_NEAR(rgb[middle + 1], 100, 12);
    EXPECT_NEAR(rgb[middle + 2], 50, 12);

    // Without the viewer, the CDI folder is empty and there is no application identifier.
    settings.cdi_viewer = false;
    settings.overwrite = true;
    report = make_photo_cd(settings);
    ASSERT_TRUE(report.ok());
    EXPECT_FALSE(report.value().cdi_viewer);
    fs::MemorySource plain(test::read_file(report.value().bin), fs::kRawSectorBytes);
    fs::RawSectorSource plain_sectors(plain);
    auto plain_volume = fs::open_iso9660(plain_sectors);
    ASSERT_TRUE(plain_volume.ok());
    EXPECT_TRUE(plain_volume.value().info().application.empty());
}

}  // namespace
}  // namespace dc::dub
