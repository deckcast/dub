// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "test_dir.hpp"

#include <deckcast/dub/dvd_author.hpp>
#include <deckcast/dub/dvd_import.hpp>
#include <deckcast/dub/dvd_project.hpp>
#include <deckcast/dvd/project_file.hpp>

#include <gtest/gtest.h>

namespace dc::dub {
namespace {

/// Writes a DVD stream of a number of frames of one colour, as a title.
void write_video(const std::filesystem::path& file, u32 frames, u8 red) {
    auto writer = media::DvdStreamWriter::create(file, {});
    ASSERT_TRUE(writer.ok()) << writer.error().message;
    std::vector<u8> pixels(320 * 240 * 3, 40);
    for (usize i = 0; i < pixels.size(); i += 3) {
        pixels[i] = red;
    }
    const media::RgbFrame picture{320, 240, pixels};
    for (u32 i = 0; i < frames; ++i) {
        ASSERT_TRUE(writer.value()->write_frame(picture).ok());
    }
    ASSERT_TRUE(writer.value()->finish().ok());
}

/// Authors a disc with Dub, imports its VIDEO_TS folder into a new project with the streams and the still picture
/// next to it, and authors the imported project again.
TEST(DvdImport, ImportsAndAuthorsAgain) {
    test::TestDir dir;
    write_video(dir.path() / "a.mpg", 45, 200);
    write_video(dir.path() / "b.mpg", 30, 20);
    test::write_bmp(dir.path() / "back.bmp", 64, 48, 0, 0, 220);
    auto project = dvd::new_project("Trip", dvd::VideoStandard::ntsc, dvd::Aspect::standard);
    const u64 a = dvd::add_video_title(project, "A", "a.mpg");
    dvd::add_video_title(project, "B", "b.mpg");
    ASSERT_NE(dvd::add_chapter(project, a, dvd::kTicksPerSecond), 0U);
    add_menu_button(project, project.menus[0].id, "A", {dvd::LinkKind::title, a});
    project.menus[0].background = "back.bmp";
    PlainPagePainter painter(dir.path());
    auto pages = paint_dvd_pages(project, painter);
    ASSERT_TRUE(pages.ok()) << pages.error().message;
    DvdAuthorOptions options;
    options.encode.video_kbps = 3000;
    auto authored = author_dvd_project(project, dir.path(), dir.path() / "disc", pages.value(), options);
    ASSERT_TRUE(authored.ok()) << authored.error().message;

    const auto file = dir.path() / "imported" / "again.dubdvd";
    u64 last = 0;
    u64 all = 0;
    auto report = import_dvd_folder(dir.path() / "disc" / "VIDEO_TS", file, [&](u64 done, u64 total) {
        /// Keeps the last progress.
        last = done;
        all = total;
    });
    ASSERT_TRUE(report.ok()) << report.error().message;
    EXPECT_EQ(report.value().titles, 2U);
    EXPECT_GE(report.value().menus, 1U);
    EXPECT_GT(report.value().bytes, 0U);
    EXPECT_EQ(last, all);
    for (const auto& f : report.value().files) {
        EXPECT_TRUE(std::filesystem::exists(f)) << f;
    }

    auto read = dvd::read_project(file);
    ASSERT_TRUE(read.ok()) << read.error().message;
    auto& imported = read.value();
    EXPECT_EQ(imported.name, "again");
    ASSERT_EQ(imported.titles.size(), 2U);
    EXPECT_EQ(imported.titles[0].chapters.size(), 2U);
    auto info = media::probe_video(dir.path() / "imported" / imported.titles[0].clips[0].path);
    ASSERT_TRUE(info.ok()) << info.error().message;
    EXPECT_NEAR(static_cast<f64>(info.value().duration), 1.5 * dvd::kTicksPerSecond, 0.3 * dvd::kTicksPerSecond);
    const auto& main = imported.menus[0];
    EXPECT_EQ(std::filesystem::path(main.background).extension(), ".bmp");  // A still menu gets a picture.
    auto still = media::read_picture(dir.path() / "imported" / main.background);
    ASSERT_TRUE(still.ok()) << still.error().message;
    EXPECT_EQ(still.value().width, 720U);
    EXPECT_GT(still.value().pixels[(240 * 720 + 360) * 3 + 2], 150);  // The blue background of the menu.
    ASSERT_FALSE(main.pages[0].items.empty());
    EXPECT_EQ(main.pages[0].items.back().button()->link.kind, dvd::LinkKind::title);

    // The imported project authors again.
    PlainPagePainter again(dir.path() / "imported");
    auto again_pages = paint_dvd_pages(imported, again);
    ASSERT_TRUE(again_pages.ok()) << again_pages.error().message;
    auto second =
        author_dvd_project(imported, dir.path() / "imported", dir.path() / "disc2", again_pages.value(), options);
    ASSERT_TRUE(second.ok()) << second.error().message;
    EXPECT_EQ(second.value().titles, 2U);

    EXPECT_FALSE(import_dvd_folder(dir.path() / "disc", file).ok());  // The project file exists.
    EXPECT_FALSE(import_dvd_folder(dir.path() / "none", dir.path() / "x.dubdvd").ok());
    std::atomic<bool> stop{true};
    auto stopped = import_dvd_folder(dir.path() / "disc", dir.path() / "y.dubdvd", {}, &stop);
    ASSERT_FALSE(stopped.ok());
    EXPECT_EQ(stopped.error().code, ErrorCode::conflict);
}

}  // namespace
}  // namespace dc::dub
