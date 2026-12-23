// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/dub/vcd_player.hpp>

#include <gtest/gtest.h>

namespace dc::dub {
namespace {

using vcd::kTicksPerSecond;
using Kind = vcd::PlayRef::Kind;

/// Makes a disc: list 0 is a menu with two numbers, a wait of 5 s and a timeout to list 2. List 1 plays track 0 and
/// then entry 1 of track 1. List 2 is the end.
vcd::Disc sample_disc() {
    vcd::Disc disc;
    disc.tracks = {{"a.mpg", {}}, {"b.mpg", {10 * kTicksPerSecond}}};
    disc.segments = {{"menu.mpg"}};
    vcd::SelectionList menu;
    menu.item = {Kind::segment, 0, 0};
    menu.first_number = 3;
    menu.choices = {{1, {}}, {2, {}}};
    menu.by_default = {1, {}};
    menu.timeout = {2, {}};
    menu.wait = 5;
    disc.lists.push_back({menu, {}, {1, {}}, {}, false});
    vcd::PlayList both;
    both.items = {{Kind::track, 0, 0}, {Kind::entry, 1, 1}};
    both.wait = 2;
    disc.lists.push_back({both, {}, {0, {}}, {0, {}}, false});
    disc.lists.push_back({vcd::EndList{}, {}, {}, {}, false});
    return disc;
}

/// Takes the numbers of a menu, plays the items with their waits, and comes back.
TEST(VcdPlayer, FollowsTheLists) {
    const auto disc = sample_disc();
    VcdPlayer player(disc);
    EXPECT_EQ(player.state().mode, VcdPlayerMode::stopped);
    player.start();
    EXPECT_EQ(player.state().list, 0U);
    player.advance(1, 0);  // A still has no length.
    EXPECT_EQ(player.state().mode, VcdPlayerMode::waiting);
    player.number(1);
    player.number(5);
    EXPECT_EQ(player.state().list, 0U);
    player.number(3);
    EXPECT_EQ(player.state().list, 1U);
    EXPECT_EQ(player.state().item, (vcd::PlayRef{Kind::track, 0, 0}));
    player.advance(kTicksPerSecond, 2 * kTicksPerSecond);
    EXPECT_EQ(player.state().mode, VcdPlayerMode::playing);
    player.advance(kTicksPerSecond, 2 * kTicksPerSecond);
    EXPECT_EQ(player.state().mode, VcdPlayerMode::waiting);
    player.advance(2 * kTicksPerSecond, {});
    EXPECT_EQ(player.state().item, (vcd::PlayRef{Kind::entry, 1, 1}));
    player.end_of_item();
    player.advance(2 * kTicksPerSecond, {});
    EXPECT_EQ(player.state().list, 0U);
    player.by_default();
    EXPECT_EQ(player.state().list, 1U);
    player.back();
    EXPECT_EQ(player.state().list, 0U);
    player.previous();
    EXPECT_EQ(player.state().list, 0U);
    player.next();
    EXPECT_EQ(player.state().list, 1U);
}

/// Stops at the end list after the wait, and takes a choice when there is no timeout list.
TEST(VcdPlayer, RunsTheTimeout) {
    auto disc = sample_disc();
    VcdPlayer player(disc);
    player.start();
    player.advance(1, 0);
    player.advance(5 * kTicksPerSecond - 1, {});
    EXPECT_EQ(player.state().mode, VcdPlayerMode::waiting);
    player.advance(1, {});
    EXPECT_EQ(player.state().mode, VcdPlayerMode::stopped);

    auto& menu = std::get<vcd::SelectionList>(disc.lists[0].body);
    menu.timeout = {};
    menu.choices.pop_back();
    player.start();
    player.advance(1, 0);
    player.advance(5 * kTicksPerSecond, {});
    EXPECT_EQ(player.state().list, 1U);
}

/// Repeats the item of a menu, and holds a key until the end of the item.
TEST(VcdPlayer, RepeatsAndHolds) {
    auto disc = sample_disc();
    auto& menu = std::get<vcd::SelectionList>(disc.lists[0].body);
    menu.plays = 2;
    menu.finish_item = true;
    VcdPlayer player(disc);
    player.start();
    player.advance(10, 10);
    EXPECT_EQ(player.state().mode, VcdPlayerMode::playing);
    player.number(3);
    EXPECT_EQ(player.state().list, 0U);
    player.advance(10, 10);
    EXPECT_EQ(player.state().list, 1U);

    menu.plays = 0;
    menu.finish_item = false;
    player.start();
    for (int i = 0; i < 9; ++i) {
        player.advance(10, 10);
        EXPECT_EQ(player.state().mode, VcdPlayerMode::playing);
    }
}

/// Takes the number of the entry that plays for the default key, and ends an item at the play time of its list.
TEST(VcdPlayer, SelectsByEntryAndPlayTime) {
    auto disc = sample_disc();
    auto& menu = std::get<vcd::SelectionList>(disc.lists[0].body);
    menu.item = {Kind::track, 1, 0};
    menu.default_mode = vcd::SelectionList::DefaultMode::by_entry_no_number;
    menu.choices = {{2, {}}, {1, {}}};
    std::get<vcd::PlayList>(disc.lists[1].body).play_time = 15;
    VcdPlayer player(disc);
    player.start();
    player.number(4);
    EXPECT_EQ(player.state().list, 0U);
    player.advance(12 * kTicksPerSecond, {});
    player.by_default();
    ASSERT_EQ(player.state().list, 1U);
    player.advance(kTicksPerSecond, {});
    EXPECT_EQ(player.state().mode, VcdPlayerMode::waiting);
}

/// Plays the tracks in order on a disc without lists.
TEST(VcdPlayer, PlaysTracksWithoutLists) {
    auto disc = sample_disc();
    disc.lists.clear();
    VcdPlayer player(disc);
    player.start();
    EXPECT_FALSE(player.state().list);
    player.end_of_item();
    EXPECT_EQ(player.state().index, 1U);
    player.next();
    EXPECT_EQ(player.state().index, 1U);
    player.previous();
    player.previous();
    EXPECT_EQ(player.state().index, 0U);
    player.number(2);
    EXPECT_EQ(player.state().index, 1U);
    player.back();
    player.by_default();
    player.end_of_item();
    EXPECT_EQ(player.state().mode, VcdPlayerMode::stopped);
}

}  // namespace
}  // namespace dc::dub
