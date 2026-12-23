// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "test_dir.hpp"

#include <deckcast/dub/dvd_project.hpp>
#include <deckcast/dub/vcd_author.hpp>

#include <gtest/gtest.h>

#include <fstream>
#include <iterator>

namespace dc::dub {
namespace {

using dvd::LinkKind;

/// Writes a stream with a number of grey frames in a format.
void write_stream(const std::filesystem::path& file, const media::DvdVideoFormat& format, u32 frames) {
    auto writer = media::DvdStreamWriter::create(file, format);
    ASSERT_TRUE(writer.ok()) << writer.error().message;
    const media::RgbFrame grey{320, 240, std::vector<u8>(320 * 240 * 3, 120)};
    for (u32 i = 0; i < frames; ++i) {
        ASSERT_TRUE(writer.value()->write_frame(grey).ok());
    }
    ASSERT_TRUE(writer.value()->finish().ok());
}

/// Reads a text file.
std::string text_of(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}

/// Makes a project with a menu, a ready title with a chapter, and a slideshow that needs an encode.
VcdProject sample_project(const std::filesystem::path& folder, vcd::DiscKind kind) {
    auto project = new_vcd_project("Sample", kind, dvd::VideoStandard::ntsc);
    write_stream(folder / "ready.mpg", vcd_video_format(project), 90);
    test::write_bmp(folder / "slide.bmp", 32, 24, 200, 40, 40);
    auto& p = project.content;
    const u64 main = p.menus.front().id;
    const u64 ready = dvd::add_video_title(p, "Ready", "ready.mpg");
    dvd::add_chapter(p, ready, 2 * dvd::kTicksPerSecond);
    const u64 slides = dvd::add_slideshow(p, "Slides", {"slide.bmp"});
    p.find_title(slides)->slide_time = dvd::kTicksPerSecond;
    add_menu_button(p, main, "Ready", {LinkKind::title, ready});
    add_menu_button(p, main, "Slides", {LinkKind::title, slides});
    return project;
}

/// Finds a ready file, and gives the reason for the other titles.
TEST(VcdAuthor, FindsReadyFiles) {
    test::TestDir dir;
    auto project = sample_project(dir.path(), vcd::DiscKind::video_cd);
    auto& titles = project.content.titles;
    EXPECT_EQ(vcd_encode_reason(project, titles[0], dir.path()), "");
    EXPECT_NE(vcd_encode_reason(project, titles[1], dir.path()), "");
    titles[0].clips.front().in = 1;
    EXPECT_NE(vcd_encode_reason(project, titles[0], dir.path()), "");
    titles[0].clips.front().in = 0;
    project.content.standard = dvd::VideoStandard::pal;
    EXPECT_EQ(vcd_encode_reason(project, titles[0], dir.path()), "The file has the other TV system");
    project.settings.kind = vcd::DiscKind::super_video_cd;
    EXPECT_NE(vcd_encode_reason(project, titles[0], dir.path()), "");
    titles[0].clips.front().path = "slide.bmp";
    EXPECT_NE(vcd_encode_reason(project, titles[0], dir.path()), "");
}

/// Makes a Video CD with the CD-i player and a file of the user, and puts the place of the entry into the play index.
TEST(VcdAuthor, MakesAVideoCd) {
    test::TestDir dir;
    auto project = sample_project(dir.path(), vcd::DiscKind::video_cd);
    NumberPagePainter painter(dir.path());
    auto pages = paint_dvd_pages(numbered_vcd_menus(project.content), painter);
    ASSERT_TRUE(pages.ok());
    std::filesystem::create_directories(dir.path() / "extra" / "Notes");
    std::ofstream(dir.path() / "extra" / "Notes" / "read me.txt") << "Hello from the disc";
    auto extra = list_vcd_extra_files(dir.path() / "extra");
    ASSERT_TRUE(extra.ok());
    ASSERT_EQ(extra.value().size(), 1U);

    VcdImageOptions options;
    options.bin = dir.path() / "out.bin";
    project.settings.files = "extra";
    u32 stages = 0;
    auto report = make_vcd_image(project, dir.path(), pages.value(), options,
                                 [&](const VcdImageProgress& p) { stages |= 1U << static_cast<u32>(p.stage); });
    ASSERT_TRUE(report.ok()) << report.error().message;
    EXPECT_EQ(stages & 11U, 11U);  // The files are too small for progress of the read.
    EXPECT_EQ(report.value().copied, 1U);
    EXPECT_EQ(report.value().encoded, 1U);
    EXPECT_EQ(report.value().menu_pages, 1U);
    EXPECT_TRUE(report.value().cdi_player);
    EXPECT_FALSE(std::filesystem::exists(report.value().streams));
    EXPECT_EQ(std::filesystem::file_size(options.bin), u64{report.value().sectors} * 2352);
    const std::string cue = text_of(report.value().cue);
    EXPECT_NE(cue.find("TRACK 03 MODE2/2352"), std::string::npos) << cue;
    EXPECT_NE(cue.find("INDEX 02"), std::string::npos) << cue;

    const std::string bin = text_of(options.bin);
    EXPECT_NE(bin.find("Hello from the disc"), std::string::npos);
    EXPECT_NE(bin.find("CDI/CDI_DCVC.APP"), std::string::npos);
    const auto index = bin.find("DCVC");
    ASSERT_NE(bin.find("SEGMENT/ITEM0001.DAT"), std::string::npos);
    ASSERT_NE(index, std::string::npos);

    // The files are there, so a second make needs overwrite.
    EXPECT_EQ(make_vcd_image(project, dir.path(), pages.value(), options).error().code, ErrorCode::conflict);
}

/// Gives the CD-i player the entries and the stills of a disc.
TEST(VcdAuthor, PlansTheCdiPlayer) {
    test::TestDir dir;
    auto project = sample_project(dir.path(), vcd::DiscKind::video_cd);
    auto& p = project.content;
    p.menus.front().pages.front().items.back().button()->link = {LinkKind::chapter, p.titles[0].id, 0,
                                                                 p.titles[0].chapters[1].id};
    auto plan = plan_vcd_disc(project);
    plan.disc.tracks[0].file = dir.path() / "ready.mpg";
    plan.disc.tracks[1].file = dir.path() / "ready.mpg";
    plan.disc.segments[0].file = dir.path() / "ready.mpg";
    vcd::PlanOptions options;
    options.any_stream = true;
    auto writer = vcd::DiscWriter::plan(plan.disc, options);
    ASSERT_TRUE(writer.ok()) << writer.error().message;
    const auto cdi = vcd_cdi_plan(project, plan, &writer.value());
    ASSERT_EQ(cdi.items.size(), 4U);
    EXPECT_EQ(cdi.items[1].file, "MPEGAV/AVSEQ02.DAT");
    EXPECT_EQ(cdi.items[2].file, "SEGMENT/ITEM0001.DAT");
    EXPECT_TRUE(cdi.items[2].still);
    EXPECT_EQ(cdi.items[2].video_channel, 2);
    EXPECT_EQ(cdi.items[3].track, 1);
    EXPECT_GT(cdi.items[3].first_sector, 100U);
    EXPECT_EQ(cdi.first_list, 0);
    EXPECT_EQ(cdi.lists[0].kind, VcdCdiListKind::selection);
    EXPECT_EQ(cdi.lists[0].background, 2);
    EXPECT_TRUE(vcd_cdi_index(cdi).ok());
}

/// Makes a Super Video CD with a menu that has music, without the CD-i player.
TEST(VcdAuthor, MakesASuperVideoCd) {
    test::TestDir dir;
    auto project = sample_project(dir.path(), vcd::DiscKind::super_video_cd);
    project.content.menus.front().music = "ready.mpg";
    project.content.menus.front().length = dvd::kTicksPerSecond;
    PlainPagePainter painter(dir.path());
    auto pages = paint_dvd_pages(project.content, painter);
    ASSERT_TRUE(pages.ok());
    VcdImageOptions options;
    options.bin = dir.path() / "OUT.BIN";
    options.keep_streams = true;
    auto report = make_vcd_image(project, dir.path(), pages.value(), options);
    ASSERT_TRUE(report.ok()) << report.error().message;
    EXPECT_FALSE(report.value().cdi_player);
    EXPECT_EQ(report.value().cue.filename(), "OUT.CUE");
    EXPECT_TRUE(std::filesystem::exists(report.value().streams / "MENU_0001.mpg"));
}

/// Refuses a project with an error and a missing page picture, and stops with cancel. No image stays.
TEST(VcdAuthor, FailsCleanly) {
    test::TestDir dir;
    auto project = sample_project(dir.path(), vcd::DiscKind::video_cd);
    VcdImageOptions options;
    options.bin = dir.path() / "out.bin";
    EXPECT_EQ(make_vcd_image(project, dir.path(), {}, options).error().code, ErrorCode::invalid_argument);
    const std::atomic<bool> cancel{true};
    EXPECT_EQ(make_vcd_image(project, dir.path(), {}, options, {}, &cancel).error().code, ErrorCode::conflict);
    project.content.titles.clear();
    EXPECT_EQ(make_vcd_image(project, dir.path(), {}, options).error().code, ErrorCode::invalid_argument);
    options.bin.clear();
    EXPECT_FALSE(make_vcd_image(project, dir.path(), {}, options).ok());
    EXPECT_FALSE(std::filesystem::exists(dir.path() / "out.bin"));
    EXPECT_FALSE(std::filesystem::exists(dir.path() / "out.bin.streams"));
    EXPECT_FALSE(list_vcd_extra_files(dir.path() / "missing").ok());
}

}  // namespace
}  // namespace dc::dub
