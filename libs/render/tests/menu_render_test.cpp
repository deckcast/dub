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

}  // namespace
}  // namespace dc::dub
