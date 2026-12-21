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

/// Lists the link choices of buttons and scripts, and names links with the names of their parts.
TEST(DvdProjectEngine, NamesLinks) {
    auto p = dvd::new_project("Disc", dvd::VideoStandard::ntsc, dvd::Aspect::standard);
    const u64 film = dvd::add_video_title(p, "Film", "film.mp4");
    const u64 chapter = dvd::add_chapter(p, film, 10 * dvd::kTicksPerSecond);
    const u64 pick = dvd::add_script(p, "Pick");
    const auto choices = dvd_link_choices(p);
    ASSERT_EQ(choices.size(), 9U);
    EXPECT_EQ(choices[0].name, "None");
    EXPECT_EQ(choices[1].name, "Menu: Main Menu");
    EXPECT_EQ(choices[2].link, (dvd::Link{dvd::LinkKind::title, film, 0, 0}));
    EXPECT_EQ(choices[3].name, "Script: Pick");
    EXPECT_EQ(choices.back().name, "Stop");
    EXPECT_EQ(dvd_link_choices(p, true).size(), 7U);  // No previous or next page.

    EXPECT_EQ(dvd_link_name(p, {dvd::LinkKind::menu, p.menus[0].id, 1, 0}), "Menu: Main Menu, page 2");
    EXPECT_EQ(dvd_link_name(p, {dvd::LinkKind::chapter, film, 0, chapter}), "Chapter 2 of Film");
    EXPECT_EQ(dvd_link_name(p, {dvd::LinkKind::script, pick, 0, 0}), "Script: Pick");
    EXPECT_EQ(dvd_link_name(p, {dvd::LinkKind::title, 999, 0, 0}), "Title: 999");
    EXPECT_EQ(dvd_link_name(p, {dvd::LinkKind::calling_menu, 0, 0, 0}), "Calling menu");
}

/// Sets scripts from their text by name or id, keeps the project on a bad text, and describes the commands.
TEST(DvdProjectEngine, SetsAndDescribesScripts) {
    auto p = dvd::new_project("Disc", dvd::VideoStandard::ntsc, dvd::Aspect::standard);
    const u64 film = dvd::add_video_title(p, "Film", "film.mp4");
    auto id = set_dvd_script(p, "Pick", "r0 = random 3\nif r0 == 1 go title " + std::to_string(film) + "\n");
    ASSERT_TRUE(id.ok()) << id.error().message;
    EXPECT_EQ(find_dvd_script(p, "Pick"), id.value());
    EXPECT_EQ(find_dvd_script(p, std::to_string(id.value())), id.value());
    EXPECT_EQ(find_dvd_script(p, "Other"), 0U);
    const auto& commands = p.find_script(id.value())->commands;
    ASSERT_EQ(commands.size(), 2U);
    EXPECT_EQ(describe_dvd_command(p, commands[0]), "Set r0 to a random number from 1 to 3");
    EXPECT_EQ(describe_dvd_command(p, commands[1]), "If r0 == 1, go to Title: Film");
    EXPECT_EQ(describe_dvd_command(p, dvd::JumpCommand{{dvd::LinkKind::stop, 0, 0, 0}, std::nullopt}), "Go to Stop");
    EXPECT_EQ(describe_dvd_command(p, dvd::AssignCommand{2, dvd::AssignOp::add, {dvd::OperandKind::system, 8}}),
              "Add s8 to r2");

    auto again = set_dvd_script(p, std::to_string(id.value()), "go stop\n");
    ASSERT_TRUE(again.ok());
    EXPECT_EQ(again.value(), id.value());
    EXPECT_EQ(p.scripts.size(), 1U);
    EXPECT_EQ(p.find_script(id.value())->commands.size(), 1U);

    auto bad = set_dvd_script(p, "New", "r0 == 1\n");
    ASSERT_FALSE(bad.ok());
    EXPECT_NE(bad.error().message.find("Line 1"), std::string::npos);
    EXPECT_EQ(p.scripts.size(), 1U);
}

/// Reads and writes the length of a menu: auto or a time.
TEST(DvdProjectEngine, SetsMenuLengths) {
    dvd::Menu menu;
    EXPECT_EQ(dvd_menu_length_text(menu), "auto");
    ASSERT_TRUE(set_dvd_menu_length(menu, "0:30").ok());
    EXPECT_EQ(menu.length, 30 * dvd::kTicksPerSecond);
    EXPECT_EQ(dvd_menu_length_text(menu), format_dvd_time(30 * dvd::kTicksPerSecond));
    EXPECT_FALSE(set_dvd_menu_length(menu, "soon").ok());
    EXPECT_FALSE(set_dvd_menu_length(menu, "0").ok());
    EXPECT_EQ(menu.length, 30 * dvd::kTicksPerSecond);
    ASSERT_TRUE(set_dvd_menu_length(menu, "auto").ok());
    EXPECT_EQ(menu.length, 0);
}

}  // namespace
}  // namespace dc::dub
