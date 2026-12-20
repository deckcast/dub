// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "test_dir.hpp"

#include <deckcast/dub/dvd_author.hpp>
#include <deckcast/dub/dvd_project.hpp>

#include <gtest/gtest.h>

namespace dc::dub {
namespace {

using test::write_bmp;

/// Gives the red value of a pixel of a frame.
u8 red_at(const media::RgbFrame& frame, u32 x, u32 y) {
    return frame.pixels[(static_cast<usize>(y) * frame.width + x) * 3];
}

/// Uses square pixels in the shape of the TV picture.
TEST(DvdAuthor, SizesThePagePictures) {
    auto ntsc = dvd::new_project("A", dvd::VideoStandard::ntsc, dvd::Aspect::standard);
    EXPECT_EQ(dvd_page_size(ntsc).width, 640U);
    EXPECT_EQ(dvd_page_size(ntsc).height, 480U);
    auto wide = dvd::new_project("B", dvd::VideoStandard::ntsc, dvd::Aspect::widescreen);
    EXPECT_EQ(dvd_page_size(wide).width, 854U);
    auto pal = dvd::new_project("C", dvd::VideoStandard::pal, dvd::Aspect::widescreen);
    EXPECT_EQ(dvd_page_size(pal).width, 1024U);
    EXPECT_EQ(dvd_page_size(pal).height, 576U);
    dvd::Menu menu;
    EXPECT_EQ(dvd_menu_length(menu), dvd::kTicksPerSecond / 2);
    menu.length = 3 * dvd::kTicksPerSecond;
    EXPECT_EQ(dvd_menu_length(menu), 3 * dvd::kTicksPerSecond);
}

/// Paints the background, the pictures and the button frames of each page.
TEST(DvdAuthor, PaintsPlainPages) {
    test::TestDir dir;
    write_bmp(dir.path() / "back.bmp", 8, 6, 0, 0, 200);
    write_bmp(dir.path() / "pic.bmp", 4, 4, 250, 0, 0);
    auto project = dvd::new_project("Paint", dvd::VideoStandard::ntsc, dvd::Aspect::standard);
    auto& menu = project.menus[0];
    menu.background = "back.bmp";
    menu.pages[0].items.clear();
    menu.pages[0].items.push_back({project.new_id(), {0.5, 0.5, 0.75, 0.75}, dvd::PictureItem{"pic.bmp", 1.0}});
    menu.pages[0].items.push_back(
        {project.new_id(), {0.1, 0.1, 0.3, 0.2}, dvd::ButtonItem{"Go", {}, {}, {dvd::LinkKind::stop, 0, 0, 0}, {}}});
    menu.pages.emplace_back();

    PlainPagePainter painter(dir.path());
    auto frames = paint_dvd_pages(project, painter);
    ASSERT_TRUE(frames.ok()) << frames.error().message;
    ASSERT_EQ(frames.value().size(), 2U);
    const auto& first = frames.value()[0].frame;
    ASSERT_TRUE(first.valid());
    EXPECT_EQ(first.width, 640U);
    EXPECT_EQ(first.pixels[2], 200);          // The background is blue.
    EXPECT_EQ(red_at(first, 400, 300), 250);  // The picture item.
    EXPECT_EQ(red_at(first, 64, 48), 220);    // The top left corner of the button frame.
    EXPECT_EQ(red_at(first, 128, 72), 0);     // The middle of the button.
    EXPECT_EQ(frames.value()[1].page, 1U);

    menu.background = "missing.bmp";
    EXPECT_FALSE(paint_dvd_pages(project, painter).ok());
}

/// Encodes the titles and the menus and writes a VIDEO_TS folder; the work folder goes away.
TEST(DvdAuthor, AuthorsAProject) {
    test::TestDir dir;
    write_bmp(dir.path() / "a.bmp", 64, 48, 200, 30, 30);
    write_bmp(dir.path() / "b.bmp", 64, 48, 30, 200, 30);
    auto project = dvd::new_project("Trip", dvd::VideoStandard::pal, dvd::Aspect::standard);
    const u64 id = dvd::add_slideshow(project, "Slides", {"a.bmp", "b.bmp"});
    auto* title = project.find_title(id);
    ASSERT_NE(title, nullptr);
    title->slide_time = 2 * dvd::kTicksPerSecond;
    title->crossfade = 0;
    ASSERT_EQ(title->chapters.size(), 2U);
    title->chapters[1].time = 2 * dvd::kTicksPerSecond;  // A chapter at each slide.
    project.menus[0].pages[0].items.push_back({project.new_id(),
                                               {0.2, 0.6, 0.5, 0.7},
                                               dvd::ButtonItem{"Play", {}, {}, {dvd::LinkKind::title, id, 0, 0}, {}}});

    PlainPagePainter painter(dir.path());
    auto pages = paint_dvd_pages(project, painter);
    ASSERT_TRUE(pages.ok()) << pages.error().message;

    const auto out = dir.path() / "disc";
    std::vector<DvdAuthorStage> stages;
    /// Keeps each new stage of the progress.
    auto progress = [&](const DvdAuthorProgress& p) {
        if (stages.empty() || stages.back() != p.stage) {
            stages.push_back(p.stage);
        }
    };
    DvdAuthorOptions options;
    options.encode.video_kbps = 3000;
    auto report = author_dvd_project(project, dir.path(), out, pages.value(), options, progress);
    ASSERT_TRUE(report.ok()) << report.error().message;
    EXPECT_EQ(report.value().titles, 1U);
    EXPECT_EQ(report.value().menu_pages, 1U);
    EXPECT_EQ(report.value().video_kbps, 3000U);
    EXPECT_GT(report.value().sectors, 0U);
    EXPECT_TRUE(std::filesystem::is_regular_file(out / "VIDEO_TS" / "VIDEO_TS.IFO"));
    EXPECT_TRUE(std::filesystem::is_regular_file(out / "VIDEO_TS" / "VTS_01_0.VOB"));
    EXPECT_TRUE(std::filesystem::is_regular_file(out / "VIDEO_TS" / "VTS_01_1.VOB"));
    EXPECT_TRUE(std::filesystem::is_directory(out / "AUDIO_TS"));
    EXPECT_FALSE(std::filesystem::exists(out / dvd_streams_folder_name()));
    const std::vector<DvdAuthorStage> want{DvdAuthorStage::titles, DvdAuthorStage::menus, DvdAuthorStage::authoring};
    EXPECT_EQ(stages, want);
}

/// Refuses a project with a rules error and a menu page without a picture.
TEST(DvdAuthor, RefusesBadInput) {
    test::TestDir dir;
    auto project = dvd::new_project("Bad", dvd::VideoStandard::ntsc, dvd::Aspect::standard);
    dvd::add_video_title(project, "Clip", "clip.mp4");
    auto missing = author_dvd_project(project, dir.path(), dir.path() / "out", {});
    ASSERT_FALSE(missing.ok());
    EXPECT_NE(missing.error().message.find("page 1"), std::string::npos);

    project.menus[0].pages[0].items.push_back({project.new_id(),
                                               {0.2, 0.6, 0.5, 0.7},
                                               dvd::ButtonItem{"Gone", {}, {}, {dvd::LinkKind::title, 999, 0, 0}, {}}});
    auto rules = author_dvd_project(project, dir.path(), dir.path() / "out", {});
    ASSERT_FALSE(rules.ok());
    EXPECT_NE(rules.error().message.find("error"), std::string::npos);
}

/// Stops when it is cancelled before the start.
TEST(DvdAuthor, StopsWhenCancelled) {
    test::TestDir dir;
    write_bmp(dir.path() / "a.bmp", 64, 48, 200, 30, 30);
    auto project = dvd::new_project("Stop", dvd::VideoStandard::ntsc, dvd::Aspect::standard);
    dvd::add_slideshow(project, "Slides", {"a.bmp"});
    PlainPagePainter painter(dir.path());
    auto pages = paint_dvd_pages(project, painter);
    ASSERT_TRUE(pages.ok());
    std::atomic<bool> cancel{true};
    auto report = author_dvd_project(project, dir.path(), dir.path() / "out", pages.value(), {}, {}, &cancel);
    ASSERT_FALSE(report.ok());
    EXPECT_EQ(report.error().code, ErrorCode::conflict);
}

}  // namespace
}  // namespace dc::dub
