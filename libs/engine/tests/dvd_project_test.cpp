// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/dub/dvd_project.hpp>
#include <deckcast/dvd/check.hpp>
#include <deckcast/dvd/navigation.hpp>

#include <gtest/gtest.h>

namespace dc::dub {
namespace {

/// Counts the buttons of a page that have a link of a kind.
usize count_links(const dvd::MenuPage& page, dvd::LinkKind kind) {
    usize n = 0;
    for (const auto& item : page.items) {
        if (item.button() != nullptr && item.button()->link.kind == kind) {
            ++n;
        }
    }
    return n;
}

/// Puts eight buttons on the first page, then starts a second page with Previous, and Next on the first page.
TEST(DvdProjectEngine, AddsMenuButtonsAndPages) {
    auto project = dvd::new_project("Trip", dvd::VideoStandard::ntsc, dvd::Aspect::standard);
    const u64 main = project.menus[0].id;
    std::vector<u64> titles;
    for (int i = 0; i < 9; ++i) {
        titles.push_back(dvd::add_video_title(project, "Part " + std::to_string(i + 1), "part.mp4"));
        EXPECT_NE(
            add_menu_button(project, main, "Part " + std::to_string(i + 1), {dvd::LinkKind::title, titles.back()}), 0U);
    }
    const auto& menu = *project.find_menu(main);
    ASSERT_EQ(menu.pages.size(), 2U);
    EXPECT_EQ(count_links(menu.pages[0], dvd::LinkKind::title), 8U);
    EXPECT_EQ(count_links(menu.pages[0], dvd::LinkKind::next_page), 1U);
    EXPECT_EQ(count_links(menu.pages[1], dvd::LinkKind::title), 1U);
    EXPECT_EQ(count_links(menu.pages[1], dvd::LinkKind::previous_page), 1U);
    const auto* heading = std::get_if<dvd::TextItem>(&menu.pages[1].items[0].content);
    ASSERT_NE(heading, nullptr);
    EXPECT_EQ(heading->text, "Trip");
    EXPECT_NE(menu.pages[1].items[0].id, menu.pages[0].items[0].id);
    EXPECT_EQ(add_menu_button(project, 9999, "Lost", {}), 0U);

    const auto issues = dvd::check_project(project);
    EXPECT_FALSE(dvd::has_errors(issues));
    for (const auto& issue : issues) {
        ADD_FAILURE() << issue.message;
    }
}

/// Moves down a column and across to the second column with the arrow keys.
TEST(DvdProjectEngine, LaysOutButtonsInTwoColumns) {
    auto project = dvd::new_project("Trip", dvd::VideoStandard::pal, dvd::Aspect::widescreen);
    const u64 main = project.menus[0].id;
    const u64 title = dvd::add_video_title(project, "Part", "part.mp4");
    std::vector<u64> buttons;
    for (int i = 0; i < 6; ++i) {
        buttons.push_back(add_menu_button(project, main, "B", {dvd::LinkKind::title, title}));
    }
    const auto& page = project.menus[0].pages[0];
    EXPECT_EQ(dvd::next_button(page, buttons[0], dvd::Direction::down), buttons[1]);
    EXPECT_EQ(dvd::next_button(page, buttons[0], dvd::Direction::right), buttons[4]);
    EXPECT_EQ(dvd::next_button(page, buttons[5], dvd::Direction::left), buttons[1]);
    EXPECT_EQ(dvd::next_button(page, buttons[3], dvd::Direction::down), 0U);
}

/// Makes a scene menu with 6 chapters on each page, the page buttons and Back, and plays a chapter from it.
TEST(DvdProjectEngine, MakesSceneMenus) {
    auto project = dvd::new_project("Film", dvd::VideoStandard::ntsc, dvd::Aspect::standard);
    project.menus[0].background = "back.png";
    const u64 title = dvd::add_video_title(project, "Film", "film.mp4");
    for (int i = 1; i < 8; ++i) {
        dvd::add_chapter(project, title, i * 60 * dvd::kTicksPerSecond, i == 3 ? "Storm" : "");
    }
    const u64 scenes = add_scene_menu(project, title);
    ASSERT_NE(scenes, 0U);
    add_menu_button(project, project.menus[0].id, "Scenes", {dvd::LinkKind::menu, scenes});
    const auto& menu = *project.find_menu(scenes);
    EXPECT_EQ(menu.name, "Film Scenes");
    EXPECT_EQ(menu.background, "back.png");
    ASSERT_EQ(menu.pages.size(), 2U);
    EXPECT_EQ(count_links(menu.pages[0], dvd::LinkKind::chapter), 6U);
    EXPECT_EQ(count_links(menu.pages[1], dvd::LinkKind::chapter), 2U);
    EXPECT_EQ(count_links(menu.pages[0], dvd::LinkKind::next_page), 1U);
    EXPECT_EQ(count_links(menu.pages[0], dvd::LinkKind::previous_page), 0U);
    EXPECT_EQ(count_links(menu.pages[1], dvd::LinkKind::previous_page), 1U);
    EXPECT_EQ(count_links(menu.pages[1], dvd::LinkKind::parent_menu), 1U);
    const auto* storm = menu.pages[0].items[4].button();
    ASSERT_NE(storm, nullptr);
    EXPECT_EQ(storm->label, "Storm");
    EXPECT_EQ(storm->picture, "film.mp4");
    EXPECT_EQ(menu.pages[0].items[1].button()->label, "Chapter 1");
    EXPECT_FALSE(dvd::has_errors(dvd::check_project(project)));
    EXPECT_EQ(add_scene_menu(project, 9999), 0U);

    dvd::Player player(project);
    player.start();
    player.follow({dvd::LinkKind::menu, scenes});
    player.press(dvd::Direction::right);
    player.press(dvd::Direction::right);
    player.press(dvd::Direction::down);
    player.activate();
    player.advance(dvd::kActivatedTime, 0);
    EXPECT_EQ(player.state().mode, dvd::PlayerMode::title);
    EXPECT_EQ(player.state().time, 5 * 60 * dvd::kTicksPerSecond);
}

/// Reads the forms of a time and refuses times that are not valid.
TEST(DvdProjectEngine, ReadsAndWritesTimes) {
    EXPECT_EQ(parse_dvd_time("12"), 12 * dvd::kTicksPerSecond);
    EXPECT_EQ(parse_dvd_time("12.5"), 12 * dvd::kTicksPerSecond + dvd::kTicksPerSecond / 2);
    EXPECT_EQ(parse_dvd_time("1:05"), 65 * dvd::kTicksPerSecond);
    EXPECT_EQ(parse_dvd_time("1:00:00.250"), 3600 * dvd::kTicksPerSecond + dvd::kTicksPerSecond / 4);
    EXPECT_EQ(parse_dvd_time("90"), 90 * dvd::kTicksPerSecond);
    EXPECT_FALSE(parse_dvd_time(""));
    EXPECT_FALSE(parse_dvd_time("1:60"));
    EXPECT_FALSE(parse_dvd_time("1:2:3:4"));
    EXPECT_FALSE(parse_dvd_time("1.2345"));
    EXPECT_FALSE(parse_dvd_time("-3"));
    EXPECT_FALSE(parse_dvd_time("a:10"));
    EXPECT_EQ(format_dvd_time(65 * dvd::kTicksPerSecond + dvd::kTicksPerSecond / 2), "0:01:05.500");
    EXPECT_EQ(format_dvd_time(3600 * dvd::kTicksPerSecond), "1:00:00.000");
    EXPECT_EQ(format_dvd_time(-dvd::kTicksPerSecond), "-0:00:01.000");
}

}  // namespace
}  // namespace dc::dub
