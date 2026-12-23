// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "test_dir.hpp"

#include <deckcast/dub/dvd_project.hpp>
#include <deckcast/dub/vcd_project.hpp>
#include <deckcast/dvd/project_file.hpp>

#include <gtest/gtest.h>

#include <algorithm>

namespace dc::dub {
namespace {

using dvd::LinkKind;
constexpr s64 kSecond = dvd::kTicksPerSecond;

/// A project with a main menu, two titles, and a scene menu for the first title.
struct Sample {
    VcdProject project{new_vcd_project("My Trip", vcd::DiscKind::video_cd, dvd::VideoStandard::pal)};
    u64 main{0};    ///< The main menu.
    u64 first{0};   ///< Title 1, with chapters at 0, 10 and 20 s.
    u64 second{0};  ///< Title 2.
    u64 scenes{0};  ///< The scene menu.

    /// Makes the parts.
    Sample() {
        auto& p = project.content;
        main = p.menus.front().id;
        first = dvd::add_video_title(p, "Sea", "sea.mpg");
        dvd::add_chapter(p, first, 10 * kSecond);
        dvd::add_chapter(p, first, 20 * kSecond);
        second = dvd::add_video_title(p, "Hills", "hills.mpg");
        add_menu_button(p, main, "Sea", {LinkKind::title, first});
        add_menu_button(p, main, "Hills", {LinkKind::title, second});
        scenes = add_scene_menu(p, first);
        add_menu_button(p, main, "Scenes", {LinkKind::menu, scenes});
    }
};

/// Gives the selection list of a plan, or fails the test.
const vcd::SelectionList& selection(const VcdDiscPlan& plan, u32 list) {
    return std::get<vcd::SelectionList>(plan.disc.lists.at(list).body);
}

/// Gives the play list of a plan, or fails the test.
const vcd::PlayList& play(const VcdDiscPlan& plan, u32 list) {
    return std::get<vcd::PlayList>(plan.disc.lists.at(list).body);
}

/// Tells if an issue has a text.
bool has_issue(const std::vector<dvd::Issue>& issues, const std::string& text) {
    return std::any_of(issues.begin(), issues.end(),
                       [&](const dvd::Issue& i) { return i.message.find(text) != std::string::npos; });
}

/// Writes and reads a project, and reads a DVD project with the default settings.
TEST(VcdProject, KeepsItsFile) {
    test::TestDir dir;
    Sample s;
    s.project.settings = {vcd::DiscKind::super_video_cd, "TRIP_2026", false, 1800, "extra"};
    const auto file = dir.path() / "trip.dubvcd";
    ASSERT_TRUE(write_vcd_project(file, s.project).ok());
    auto read = read_vcd_project(file);
    ASSERT_TRUE(read.ok()) << read.error().message;
    EXPECT_EQ(read.value(), s.project);

    auto plain = vcd_project_from_json(dvd::project_to_json(s.project.content));
    ASSERT_TRUE(plain.ok());
    EXPECT_EQ(plain.value().settings, VcdSettings{});
    EXPECT_FALSE(vcd_project_from_json("{}").ok());
    EXPECT_FALSE(vcd_project_from_json("no json").ok());
    auto text = vcd_project_to_json(s.project).value();
    text.replace(text.find("1800"), 4, "\"x\"");
    EXPECT_EQ(vcd_project_from_json(text).error().code, ErrorCode::parse);
}

/// Makes tracks with entries, one segment item for each page, and lists that follow the links.
TEST(VcdProject, PlansTheDisc) {
    Sample s;
    const auto plan = plan_vcd_disc(s.project);
    EXPECT_EQ(plan.disc.label, "MY_TRIP");
    ASSERT_EQ(plan.disc.tracks.size(), 2U);
    EXPECT_EQ(plan.disc.tracks[0].entries, (std::vector<s64>{10 * kSecond, 20 * kSecond}));
    ASSERT_EQ(plan.pages, (std::vector<VcdMenuPage>{{s.main, 0}, {s.scenes, 0}}));
    EXPECT_TRUE(vcd::check_disc(plan.disc).empty());

    // The main menu: three numbers, no wait, and no list for Return.
    const auto& menu = selection(plan, 0);
    EXPECT_EQ(menu.item, (vcd::PlayRef{vcd::PlayRef::Kind::segment, 0, 0}));
    ASSERT_EQ(menu.choices.size(), 3U);
    EXPECT_EQ(menu.wait, vcd::kNoEnd);
    EXPECT_EQ(menu.plays, 1);
    EXPECT_FALSE(menu.choices[0].area.empty());
    EXPECT_FALSE(plan.disc.lists[0].back.list);

    // Title 1 plays, then goes back to the menu.
    const u32 sea = menu.choices[0].list.value();
    EXPECT_EQ(play(plan, sea).items, (std::vector<vcd::PlayRef>{{vcd::PlayRef::Kind::track, 0, 0}}));
    EXPECT_EQ(plan.disc.lists[sea].next.list, 0U);
    EXPECT_EQ(plan.disc.lists[sea].back.list, 0U);
    EXPECT_EQ(plan.disc.lists[sea].previous.list, sea);

    // The scenes: chapter 3 is entry 2, and it goes back to the scene menu. The Back button has no number.
    const u32 scenes = menu.choices[2].list.value();
    const auto& scene_menu = selection(plan, scenes);
    ASSERT_EQ(scene_menu.choices.size(), 3U);
    EXPECT_EQ(plan.disc.lists[scenes].back.list, 0U);
    const u32 third = scene_menu.choices[2].list.value();
    EXPECT_EQ(play(plan, third).items, (std::vector<vcd::PlayRef>{{vcd::PlayRef::Kind::entry, 0, 2}}));
    EXPECT_EQ(plan.disc.lists[third].next.list, scenes);
}

/// Goes through the pages with Previous and Next, and starts the numbers of each page at 1.
TEST(VcdProject, NumbersEachPage) {
    auto project = new_vcd_project("Pages", vcd::DiscKind::video_cd, dvd::VideoStandard::ntsc);
    auto& p = project.content;
    const u64 title = dvd::add_video_title(p, "Film", "film.mpg");
    for (int i = 0; i < 9; ++i) {
        add_menu_button(p, p.menus.front().id, "Film " + std::to_string(i), {LinkKind::title, title});
    }
    const auto plan = plan_vcd_disc(project);
    ASSERT_EQ(plan.pages.size(), 2U);
    const u32 second = plan.disc.lists[0].next.list.value();
    EXPECT_EQ(selection(plan, 0).choices.size(), 8U);
    EXPECT_EQ(selection(plan, second).choices.size(), 1U);
    EXPECT_EQ(plan.disc.lists[second].previous.list, 0U);
    EXPECT_FALSE(plan.disc.lists[second].next.list);

    const auto numbered = numbered_vcd_menus(p);
    std::vector<std::string> labels;
    for (const auto& item : numbered.menus[0].pages[1].items) {
        if (const auto* b = item.button()) {
            labels.push_back(b->label);
        }
    }
    EXPECT_EQ(labels, (std::vector<std::string>{"Previous", "1  Film 8"}));
}

/// Makes a timeout, plays a menu that moves without an end, and goes through a playlist.
TEST(VcdProject, FollowsEndActionsAndPlaylists) {
    Sample s;
    auto& p = s.project.content;
    const u64 all = p.new_id();
    p.playlists.push_back({all, "All", {s.first, s.second}, {LinkKind::stop}});
    p.menus.front().end_action = {LinkKind::playlist, all};
    p.menus.front().timeout = 30 * kSecond;
    p.menus[1].music = "waves.flac";
    const auto plan = plan_vcd_disc(s.project);
    const auto& menu = selection(plan, 0);
    EXPECT_EQ(menu.wait, 30);
    const u32 one = menu.timeout.list.value();
    EXPECT_EQ(play(plan, one).items.front().item, 0U);
    const u32 two = plan.disc.lists[one].next.list.value();
    EXPECT_EQ(play(plan, two).items.front().item, 1U);
    EXPECT_EQ(plan.disc.lists[two].previous.list, one);
    const u32 end = plan.disc.lists[two].next.list.value();
    EXPECT_TRUE(std::holds_alternative<vcd::EndList>(plan.disc.lists[end].body));
    EXPECT_EQ(selection(plan, menu.choices[2].list.value()).plays, 0);
}

/// Makes no lists for titles only, and lists in order when one title goes to another part.
TEST(VcdProject, LeavesOutThePlaybackControl) {
    Sample s;
    auto& p = s.project.content;
    p.menus.clear();
    EXPECT_TRUE(plan_vcd_disc(s.project).disc.lists.empty());
    EXPECT_FALSE(has_issue(check_vcd_project(s.project), "waits"));

    p.titles[1].end_action = {LinkKind::loop};
    const auto plan = plan_vcd_disc(s.project);
    ASSERT_EQ(plan.disc.lists.size(), 3U);  // The last list is the end, for the key Return.
    EXPECT_EQ(plan.disc.lists[0].next.list, 1U);
    EXPECT_EQ(plan.disc.lists[1].next.list, 1U);
}

/// Finds scripts, buttons without a link, a bad rate and a disc without a title.
TEST(VcdProject, ChecksTheRules) {
    Sample s;
    EXPECT_FALSE(dvd::has_errors(check_vcd_project(s.project)));
    auto& p = s.project.content;
    const u64 script = dvd::add_script(p, "Random");
    add_menu_button(p, s.main, "Surprise", {LinkKind::script, script});
    add_menu_button(p, s.main, "Later", {});
    auto issues = check_vcd_project(s.project);
    EXPECT_TRUE(has_issue(issues, "runs a script"));
    EXPECT_TRUE(has_issue(issues, "gets no number"));
    EXPECT_TRUE(dvd::has_errors(issues));

    auto empty = new_vcd_project("Empty", vcd::DiscKind::super_video_cd, dvd::VideoStandard::ntsc);
    EXPECT_TRUE(has_issue(check_vcd_project(empty), "no track"));
    empty.settings.video_kbps = 9000;
    EXPECT_TRUE(has_issue(check_vcd_project(empty), "500 to 2600"));
}

}  // namespace
}  // namespace dc::dub
