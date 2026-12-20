// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "test_dir.hpp"

#include <deckcast/dub/data_burn.hpp>
#include <deckcast/dub/dvd_author.hpp>
#include <deckcast/dub/dvd_image.hpp>
#include <deckcast/fs/block_source.hpp>
#include <deckcast/fs/iso9660.hpp>
#include <deckcast/fs/udf_reader.hpp>

#include <gtest/gtest.h>

#include <fstream>

namespace dc::dub {
namespace {

using test::write_bmp;

/// Makes an empty file.
void touch(const std::filesystem::path& file) {
    std::ofstream(file, std::ios::binary).put('\0');
}

/// Keeps capitals, digits and "_", and gives a default for an empty name.
TEST(DvdImage, MakesVolumeLabels) {
    EXPECT_EQ(dvd_volume_label("Summer Trip 2026"), "SUMMER_TRIP_2026");
    EXPECT_EQ(dvd_volume_label("  été -- holiday  "), "T_HOLIDAY");
    EXPECT_EQ(dvd_volume_label("!!!"), "DVD_VIDEO");
    EXPECT_EQ(dvd_volume_label(std::string(40, 'a')).size(), 32U);
}

/// Sorts the files of VIDEO_TS in disc order, and needs VIDEO_TS.IFO.
TEST(DvdImage, SortsTheFilesInDiscOrder) {
    test::TestDir dir;
    for (const char* name : {"VTS_02_0.IFO", "VTS_01_1.VOB", "VTS_01_0.BUP", "VIDEO_TS.BUP", "video_ts.ifo",
                             "VTS_01_2.VOB", "VTS_01_0.VOB", "VTS_01_0.IFO", "VIDEO_TS.VOB", "README.TXT"}) {
        touch(dir.path() / name);
    }
    auto files = dvd_video_files(dir.path());
    ASSERT_TRUE(files.ok()) << files.error().message;
    std::vector<std::string> names;
    for (const auto& f : files.value()) {
        names.push_back(f.filename().string());
    }
    const std::vector<std::string> want{"video_ts.ifo", "VIDEO_TS.VOB", "VIDEO_TS.BUP", "VTS_01_0.IFO", "VTS_01_0.VOB",
                                        "VTS_01_1.VOB", "VTS_01_2.VOB", "VTS_01_0.BUP", "VTS_02_0.IFO", "README.TXT"};
    EXPECT_EQ(names, want);
    std::filesystem::remove(dir.path() / "video_ts.ifo");
    EXPECT_FALSE(dvd_video_files(dir.path()).ok());
    EXPECT_FALSE(dvd_video_files(dir.path() / "missing").ok());
}

/// Writes an ISO 9660 and UDF image of an authored folder: the files in disc order from an ECC block, one after the
/// other, with AUDIO_TS, and one layer.
TEST(DvdImage, WritesTheImage) {
    test::TestDir dir;
    write_bmp(dir.path() / "a.bmp", 64, 48, 200, 30, 30);
    auto project = dvd::new_project("Image Test", dvd::VideoStandard::ntsc, dvd::Aspect::standard);
    dvd::add_slideshow(project, "Slides", {"a.bmp"});
    PlainPagePainter painter(dir.path());
    auto pages = paint_dvd_pages(project, painter);
    ASSERT_TRUE(pages.ok());
    auto authored = author_dvd_project(project, dir.path(), dir.path() / "disc", pages.value());
    ASSERT_TRUE(authored.ok()) << authored.error().message;

    const DvdImageOptions options{dvd_volume_label(project.name), dvd::DiscSize::dvd5};
    auto plan = plan_dvd_image(dir.path() / "disc", options);
    ASSERT_TRUE(plan.ok()) << plan.error().message;
    EXPECT_EQ(plan.value().layer_break, 0U);
    EXPECT_EQ(plan.value().files.size(), authored.value().files.size());

    f64 last = 0.0;
    auto made = make_dvd_image(dir.path() / "disc", dir.path() / "disc.iso", options, [&](f64 p) { last = p; });
    ASSERT_TRUE(made.ok()) << made.error().message;
    EXPECT_DOUBLE_EQ(last, 1.0);
    EXPECT_EQ(made.value().sectors, plan.value().sectors);
    EXPECT_EQ(std::filesystem::file_size(dir.path() / "disc.iso"), made.value().sectors * 2048);

    auto source = fs::FileSource::open(dir.path() / "disc.iso", 2048);
    ASSERT_TRUE(source.ok());
    auto iso = fs::open_iso9660(*source.value());
    ASSERT_TRUE(iso.ok()) << iso.error().message;
    EXPECT_EQ(iso.value().info().label, "IMAGE_TEST");
    EXPECT_TRUE(iso.value().find("/AUDIO_TS").ok());
    u64 next = 0;
    for (const auto& f : made.value().files) {
        auto e = iso.value().find("/VIDEO_TS/" + f.filename().string());
        ASSERT_TRUE(e.ok()) << f;
        ASSERT_FALSE(e.value().extents.empty());
        const u64 block = e.value().extents.front().block;
        if (next == 0) {
            EXPECT_EQ(block % 16, 0U);  // The first file starts an ECC block.
        } else {
            EXPECT_EQ(block, next);  // The files follow one after the other.
        }
        next = block + (e.value().size + 2047) / 2048;
    }
    auto udf = fs::open_udf(*source.value());
    ASSERT_TRUE(udf.ok()) << udf.error().message;
    EXPECT_TRUE(udf.value().find("/VIDEO_TS/VIDEO_TS.IFO").ok());

    auto image = read_data_image(dir.path() / "disc.iso");
    ASSERT_TRUE(image.ok());
    EXPECT_EQ(image.value().dvd_layer_break, 0);
    EXPECT_FALSE(make_dvd_image(dir.path(), dir.path() / "bad.iso", options).ok());
}

/// Stops when it is cancelled, and removes the part-written file.
TEST(DvdImage, StopsWhenCancelled) {
    test::TestDir dir;
    std::filesystem::create_directories(dir.path() / "disc" / "VIDEO_TS");
    std::ofstream(dir.path() / "disc" / "VIDEO_TS" / "VIDEO_TS.IFO", std::ios::binary) << std::string(4096, 'x');
    std::atomic<bool> cancel{true};
    auto made = make_dvd_image(dir.path() / "disc", dir.path() / "disc.iso", {}, {}, &cancel);
    ASSERT_FALSE(made.ok());
    EXPECT_EQ(made.error().code, ErrorCode::conflict);
    EXPECT_FALSE(std::filesystem::exists(dir.path() / "disc.iso"));
}

}  // namespace
}  // namespace dc::dub
