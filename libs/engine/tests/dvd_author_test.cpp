// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "test_dir.hpp"

#include <deckcast/dub/dvd_author.hpp>
#include <deckcast/dub/dvd_project.hpp>

#include <gtest/gtest.h>

#include <cmath>
#include <numbers>

namespace dc::dub {
namespace {

using test::write_bmp;

/// Gives the red value of a pixel of a frame.
u8 red_at(const media::RgbFrame& frame, u32 x, u32 y) {
    return frame.pixels[(static_cast<usize>(y) * frame.width + x) * 3];
}

/// Writes a DVD stream of a number of frames of grey with a 440 Hz tone, as a background video or music.
void write_video(const std::filesystem::path& file, u32 frames) {
    auto writer = media::DvdStreamWriter::create(file, {});
    ASSERT_TRUE(writer.ok()) << writer.error().message;
    const media::RgbFrame grey{320, 240, std::vector<u8>(320 * 240 * 3, 120)};
    std::vector<f32> tone(1602 * 2);
    for (u32 i = 0; i < frames; ++i) {
        ASSERT_TRUE(writer.value()->write_frame(grey).ok());
        for (usize s = 0; s < 1602; ++s) {
            tone[s * 2] = tone[s * 2 + 1] =
                0.3f *
                static_cast<f32>(std::sin(2.0 * std::numbers::pi * 440.0 * static_cast<f64>(i * 1602 + s) / 48000.0));
        }
        ASSERT_TRUE(writer.value()->write_audio(tone).ok());
    }
    ASSERT_TRUE(writer.value()->finish().ok());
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

/// Finds background videos by their extension, paints the see-through page of a menu with a video, and gives the
/// play length of a menu from its length, its video or its music.
TEST(DvdAuthor, PaintsOverlaysAndFindsLengths) {
    EXPECT_TRUE(dvd_is_video_file("sea.MP4"));
    EXPECT_TRUE(dvd_is_video_file("a/b/loop.m2ts"));
    EXPECT_FALSE(dvd_is_video_file("back.png"));
    EXPECT_FALSE(dvd_is_video_file(""));

    test::TestDir dir;
    write_video(dir.path() / "sea.mpg", 30);  // About 1 s.
    auto project = dvd::new_project("Sea", dvd::VideoStandard::ntsc, dvd::Aspect::standard);
    auto& menu = project.menus[0];
    menu.background = "sea.mpg";
    menu.pages[0].items.clear();
    menu.pages[0].items.push_back(
        {project.new_id(), {0.1, 0.1, 0.3, 0.2}, dvd::ButtonItem{"Go", {}, {}, {dvd::LinkKind::stop, 0, 0, 0}, {}}});
    PlainPagePainter painter(dir.path());
    auto frames = paint_dvd_pages(project, painter);
    ASSERT_TRUE(frames.ok()) << frames.error().message;
    const auto& overlay = frames.value()[0].overlay;
    ASSERT_TRUE(overlay.valid());
    /// Gives the alpha of an overlay pixel.
    auto alpha_at = [&overlay](u32 x, u32 y) {
        return overlay.pixels[(static_cast<usize>(y) * overlay.width + x) * 4 + 3];
    };
    EXPECT_EQ(alpha_at(64, 48), 255);                         // The button frame covers the video.
    EXPECT_EQ(alpha_at(320, 400), 0);                         // The rest lets the video through.
    EXPECT_EQ(red_at(frames.value()[0].frame, 320, 400), 0);  // The still picture is the page on black.

    auto video_length = dvd_menu_play_length(menu, dir.path());
    ASSERT_TRUE(video_length.ok()) << video_length.error().message;
    EXPECT_NEAR(static_cast<f64>(video_length.value()), static_cast<f64>(dvd::kTicksPerSecond), 9000.0);
    menu.background.clear();
    menu.music = "sea.mpg";
    auto music_length = dvd_menu_play_length(menu, dir.path());
    ASSERT_TRUE(music_length.ok()) << music_length.error().message;
    EXPECT_NEAR(static_cast<f64>(music_length.value()), static_cast<f64>(dvd::kTicksPerSecond), 9000.0);
    menu.length = 3 * dvd::kTicksPerSecond;
    EXPECT_EQ(dvd_menu_play_length(menu, dir.path()).value(), 3 * dvd::kTicksPerSecond);
    menu.length = 0;
    menu.music = "missing.mp3";
    EXPECT_FALSE(dvd_menu_play_length(menu, dir.path()).ok());
    menu.music.clear();
    EXPECT_EQ(dvd_menu_play_length(menu, dir.path()).value(), dvd::kTicksPerSecond / 2);
}

/// Finds the video items of a page: a scene button plays its chapter in the clip of the chapter, and other videos
/// start at 0. A page with videos paints the background alone and the see-through page, and plays for 10 s.
TEST(DvdAuthor, FindsMovingButtons) {
    test::TestDir dir;
    write_video(dir.path() / "one.mpg", 30);  // About 1 s.
    write_video(dir.path() / "two.mpg", 30);
    auto project = dvd::new_project("Scenes", dvd::VideoStandard::ntsc, dvd::Aspect::standard);
    const u64 title = dvd::add_video_title(project, "Film", "one.mpg");
    project.find_title(title)->clips.push_back({dvd::ClipKind::video, "two.mpg", 0, 0, 0});
    ASSERT_NE(dvd::add_chapter(project, title, 3 * dvd::kTicksPerSecond / 2), 0U);
    const u64 scenes = add_scene_menu(project, title);
    auto* menu = project.find_menu(scenes);
    ASSERT_NE(menu, nullptr);
    menu->background.clear();
    auto& page = menu->pages[0];
    EXPECT_TRUE(dvd_page_has_videos(page));
    EXPECT_FALSE(dvd_page_has_videos(project.menus[0].pages[0]));
    page.items.push_back({project.new_id(), {0.0, 0.0, 0.1, 0.1}, dvd::PictureItem{"two.mpg", 1.0}});

    auto videos = dvd_page_videos(project, page, dir.path());
    ASSERT_TRUE(videos.ok()) << videos.error().message;
    ASSERT_EQ(videos.value().size(), 3U);
    EXPECT_EQ(videos.value()[0].path, "one.mpg");
    EXPECT_EQ(videos.value()[0].start, 0);
    EXPECT_EQ(videos.value()[1].path, "two.mpg");  // The chapter at 1.5 s is 0.5 s into the second clip.
    EXPECT_NEAR(static_cast<f64>(videos.value()[1].start), 0.5 * dvd::kTicksPerSecond, 9000.0);
    EXPECT_EQ(videos.value()[2].start, 0);
    EXPECT_EQ(videos.value()[1].rect, page.items[2].rect);

    PlainPagePainter painter(dir.path());
    auto frames = paint_dvd_pages(project, painter);
    ASSERT_TRUE(frames.ok()) << frames.error().message;
    const DvdPageFrame* scene_page = nullptr;
    for (const auto& f : frames.value()) {
        if (f.menu == scenes) {
            scene_page = &f;
        }
    }
    ASSERT_NE(scene_page, nullptr);
    ASSERT_TRUE(scene_page->overlay.valid());
    const auto& first = page.items[1].rect;
    const auto x = static_cast<u32>(first.left * 640.0) + 1;
    const auto y = static_cast<u32>(first.top * 480.0) + 1;
    EXPECT_EQ(red_at(scene_page->frame, x, y), 0);  // The still picture has no button frame.
    EXPECT_EQ(scene_page->overlay.pixels[(static_cast<usize>(y) * 640 + x) * 4 + 3], 255);  // The overlay has it.

    auto length = dvd_menu_play_length(*menu, dir.path());
    ASSERT_TRUE(length.ok()) << length.error().message;
    EXPECT_EQ(length.value(), kDvdMovingButtonsLength);
    std::filesystem::remove(dir.path() / "one.mpg");
    EXPECT_FALSE(dvd_page_videos(project, page, dir.path()).ok());  // The length of the first clip is not known.
}

/// Authors a menu with moving scene buttons: the page plays for its length.
TEST(DvdAuthor, AuthorsMovingButtons) {
    test::TestDir dir;
    write_video(dir.path() / "one.mpg", 20);
    auto project = dvd::new_project("Scenes", dvd::VideoStandard::ntsc, dvd::Aspect::standard);
    const u64 title = dvd::add_video_title(project, "Film", "one.mpg");
    const u64 scenes = add_scene_menu(project, title);
    project.menus[0].pages[0].items.push_back(
        {project.new_id(),
         {0.2, 0.6, 0.5, 0.7},
         dvd::ButtonItem{"Scenes", {}, {}, {dvd::LinkKind::menu, scenes, 0, 0}, {}}});
    ASSERT_TRUE(set_dvd_menu_length(*project.find_menu(scenes), "0:01").ok());
    PlainPagePainter painter(dir.path());
    auto pages = paint_dvd_pages(project, painter);
    ASSERT_TRUE(pages.ok()) << pages.error().message;
    DvdAuthorOptions options;
    options.encode.video_kbps = 3000;
    options.keep_streams = true;
    auto report = author_dvd_project(project, dir.path(), dir.path() / "disc", pages.value(), options);
    ASSERT_TRUE(report.ok()) << report.error().message;
    auto info = media::probe_video(report.value().streams / ("MENU_" + std::to_string(scenes) + "_1.mpg"));
    ASSERT_TRUE(info.ok()) << info.error().message;
    EXPECT_NEAR(static_cast<f64>(info.value().duration), static_cast<f64>(dvd::kTicksPerSecond), 9000.0);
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

/// Authors a moving menu: a background video that loops under the page, with music, for its length.
TEST(DvdAuthor, AuthorsAMovingMenu) {
    test::TestDir dir;
    write_video(dir.path() / "sea.mpg", 15);
    write_bmp(dir.path() / "a.bmp", 64, 48, 200, 30, 30);
    auto project = dvd::new_project("Moving", dvd::VideoStandard::ntsc, dvd::Aspect::standard);
    const u64 id = dvd::add_slideshow(project, "Slides", {"a.bmp"});
    project.find_title(id)->slide_time = dvd::kTicksPerSecond;
    auto& menu = project.menus[0];
    menu.background = "sea.mpg";
    menu.music = "sea.mpg";
    ASSERT_TRUE(set_dvd_menu_length(menu, "0:01.5").ok());
    menu.pages[0].items.push_back({project.new_id(),
                                   {0.2, 0.6, 0.5, 0.7},
                                   dvd::ButtonItem{"Play", {}, {}, {dvd::LinkKind::title, id, 0, 0}, {}}});
    PlainPagePainter painter(dir.path());
    auto pages = paint_dvd_pages(project, painter);
    ASSERT_TRUE(pages.ok()) << pages.error().message;
    DvdAuthorOptions options;
    options.encode.video_kbps = 3000;
    options.keep_streams = true;
    auto report = author_dvd_project(project, dir.path(), dir.path() / "disc", pages.value(), options);
    ASSERT_TRUE(report.ok()) << report.error().message;
    auto info = media::probe_video(report.value().streams / ("MENU_" + std::to_string(menu.id) + "_1.mpg"));
    ASSERT_TRUE(info.ok()) << info.error().message;
    EXPECT_NEAR(static_cast<f64>(info.value().duration), 1.5 * dvd::kTicksPerSecond, 9000.0);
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
