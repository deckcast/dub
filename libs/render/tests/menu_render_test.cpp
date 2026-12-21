// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "test_dir.hpp"

#include <deckcast/dub/menu_render.hpp>
#include <deckcast/ui/surface.hpp>

#include <gtest/gtest.h>

namespace dc::dub {
namespace {

/// Gives the sum of the RGB values in an area of a frame.
u64 brightness(const media::RgbFrame& frame, u32 x0, u32 y0, u32 x1, u32 y1) {
    u64 sum = 0;
    for (u32 y = y0; y < y1; ++y) {
        for (u32 x = x0; x < x1; ++x) {
            const usize i = (static_cast<usize>(y) * frame.width + x) * 3;
            sum += static_cast<u64>(frame.pixels[i]) + frame.pixels[i + 1] + frame.pixels[i + 2];
        }
    }
    return sum;
}

/// Makes a project with one button with a white label in the middle of the first page.
dvd::Project labelled_project() {
    auto project = dvd::new_project("Render", dvd::VideoStandard::ntsc, dvd::Aspect::standard);
    auto& page = project.menus[0].pages[0];
    page.items.clear();
    dvd::ButtonItem button{"PLAY", {}, {}, {dvd::LinkKind::stop, 0, 0, 0}, {}};
    button.style.color = {255, 255, 255, 255};
    button.style.size = 0.08;
    page.items.push_back({project.new_id(), {0.3, 0.4, 0.7, 0.6}, button});
    return project;
}

/// Draws the label of a button in the page picture, and nothing outside the button.
TEST(MenuRender, DrawsButtonLabels) {
    test::TestDir dir;
    const auto project = labelled_project();
    SurfacePagePainter painter(dir.path());
    auto frame = painter.paint(project, project.menus[0], 0);
    ASSERT_TRUE(frame.ok()) << frame.error().message;
    ASSERT_TRUE(frame.value().valid());
    EXPECT_EQ(frame.value().width, 640U);
    EXPECT_EQ(frame.value().height, 480U);
    EXPECT_GT(brightness(frame.value(), 192, 192, 448, 288), 255U * 3 * 200);  // The label.
    EXPECT_EQ(brightness(frame.value(), 0, 0, 640, 150), 0U);                  // Black above the button.
    EXPECT_FALSE(painter.paint(project, project.menus[0], 5).ok());
}

/// Draws the background picture, and fails when a picture cannot be read.
TEST(MenuRender, DrawsTheBackground) {
    test::TestDir dir;
    test::write_bmp(dir.path() / "back.bmp", 16, 12, 0, 180, 0);
    auto project = labelled_project();
    project.menus[0].background = "back.bmp";
    SurfacePagePainter painter(dir.path());
    auto frame = painter.paint(project, project.menus[0], 0);
    ASSERT_TRUE(frame.ok()) << frame.error().message;
    const usize corner = (10 * 640 + 10) * 3;
    EXPECT_EQ(frame.value().pixels[corner], 0);
    EXPECT_NEAR(frame.value().pixels[corner + 1], 180, 2);

    project.menus[0].background = "missing.png";
    SurfacePagePainter other(dir.path());
    auto missing = other.paint(project, project.menus[0], 0);
    ASSERT_FALSE(missing.ok());
    EXPECT_NE(missing.error().message.find("background"), std::string::npos);
}

/// Shows a picture as a box with its file name when there is no picture cache, as the editor does.
TEST(MenuRender, DrawsPictureBoxesWithoutACache) {
    auto project = dvd::new_project("Boxes", dvd::VideoStandard::pal, dvd::Aspect::standard);
    auto& page = project.menus[0].pages[0];
    page.items.clear();
    page.items.push_back({project.new_id(), {0.0, 0.0, 0.5, 0.5}, dvd::PictureItem{"photo.jpg", 1.0}});
    ui::SoftwareSurface surface({200.0f, 150.0f});
    auto& p = surface.begin();
    paint_dvd_page(p, *ui::Font::builtin(), {0.0f, 0.0f, 200.0f, 150.0f}, project, project.menus[0], page, {});
    surface.end();
    const u32 inside = surface.pixels()[static_cast<usize>(5) * static_cast<usize>(surface.width()) + 5];
    EXPECT_EQ((inside >> 16) & 0xff, 60U);  // The box colour.
}

/// Draws the picture of a button under its label, and leaves the videos out of the page pictures of the disc. The
/// editor draws the frames of the videos that it is given.
TEST(MenuRender, DrawsButtonPicturesAndVideoFrames) {
    test::TestDir dir;
    test::write_bmp(dir.path() / "thumb.bmp", 8, 8, 250, 0, 0);
    auto project = dvd::new_project("Moving", dvd::VideoStandard::ntsc, dvd::Aspect::standard);
    auto& menu = project.menus[0];
    menu.background = "sea.mpg";
    auto& page = menu.pages[0];
    page.items.clear();
    page.items.push_back({project.new_id(),
                          {0.0, 0.0, 0.5, 0.5},
                          dvd::ButtonItem{"", {}, "thumb.bmp", {dvd::LinkKind::stop, 0, 0, 0}, {}}});
    const u64 video = project.new_id();
    page.items.push_back({video, {0.5, 0.5, 1.0, 1.0}, dvd::PictureItem{"scene.mpg", 1.0}});

    SurfacePagePainter painter(dir.path());
    auto frame = painter.paint(project, menu, 0);
    ASSERT_TRUE(frame.ok()) << frame.error().message;                // The videos are not read.
    EXPECT_NEAR(frame.value().pixels[(10 * 640 + 10) * 3], 250, 2);  // The button picture.
    EXPECT_EQ(brightness(frame.value(), 330, 250, 640, 480), 0U);    // No video picture.

    /// Gives the pixel at a point of a surface.
    auto pixel_at = [](const ui::SoftwareSurface& surface, int x, int y) {
        return surface.pixels()[static_cast<usize>(y) * static_cast<usize>(surface.width()) + static_cast<usize>(x)];
    };
    auto blue = std::make_shared<ui::Image>();
    blue->width = 2;
    blue->height = 2;
    blue->pixels.assign(4, ui::Color{0, 0, 255, 255});
    auto green = std::make_shared<ui::Image>(*blue);
    green->pixels.assign(4, ui::Color{0, 255, 0, 255});
    PagePaintStyle style;
    style.background_frame = green;
    style.item_frames[video] = blue;
    ui::SoftwareSurface surface({200.0f, 150.0f});
    paint_dvd_page(surface.begin(), *ui::Font::builtin(), {0.0f, 0.0f, 200.0f, 150.0f}, project, menu, page, style);
    surface.end();
    EXPECT_EQ(pixel_at(surface, 150, 120) & 0xffffffU, 0x0000ffU);  // The frame of the video item.
    EXPECT_EQ(pixel_at(surface, 150, 10) & 0xffffffU, 0x00ff00U);   // The frame of the background video.

    style.videos = false;
    ui::SoftwareSurface plain({200.0f, 150.0f});
    paint_dvd_page(plain.begin(), *ui::Font::builtin(), {0.0f, 0.0f, 200.0f, 150.0f}, project, menu, page, style);
    plain.end();
    EXPECT_EQ(pixel_at(plain, 150, 120) & 0xffffffU, 0U);
    EXPECT_EQ(pixel_at(plain, 150, 10) & 0xffffffU, 0U);
}

}  // namespace
}  // namespace dc::dub
