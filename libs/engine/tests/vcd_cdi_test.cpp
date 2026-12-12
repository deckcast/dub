// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <gtest/gtest.h>

#include <deckcast/base/types.hpp>
#include <deckcast/formats/os9_module.hpp>

#include <algorithm>
#include <string>
#include <vector>

#include "deckcast/dub/vcd_cdi.hpp"

namespace dc::dub {
namespace {

/// Gives a plan with a menu: a still background, two choices, two play lists and an end list.
VcdCdiPlan menu_plan() {
    VcdCdiPlan plan;
    plan.standard = VcdStandard::pal;
    plan.items.push_back({"SEGMENT/ITEM0001.DAT", 0, 0, 2, kVcdNoChannel, true, 0});
    plan.items.push_back({"MPEGAV/AVSEQ01.DAT", 0, 0, 1, 1, false, 2});
    plan.items.push_back({"MPEGAV/AVSEQ01.DAT", 600, 300, 1, 1, false, 2});
    VcdCdiList menu;
    menu.kind = VcdCdiListKind::selection;
    menu.background = 0;
    menu.timeout_list = 3;
    menu.wait_seconds = 30;
    menu.refs = {1, 2};
    VcdCdiList first;
    first.refs = {1};
    first.return_list = 0;
    first.next = 2;
    VcdCdiList second;
    second.refs = {2};
    second.return_list = 0;
    second.previous = 1;
    second.next = 3;
    VcdCdiList end;
    end.kind = VcdCdiListKind::end;
    plan.lists = {menu, first, second, end};
    plan.first_list = 0;
    return plan;
}

/// Reads a big-endian 16-bit number.
u16 be16(const std::vector<u8>& b, usize at) {
    return static_cast<u16>((b[at] << 8) | b[at + 1]);
}

/// Reads a big-endian 32-bit number.
u32 be32(const std::vector<u8>& b, usize at) {
    return (u32{be16(b, at)} << 16) | be16(b, at + 2);
}

/// The player module is a correct OS-9 program with the code at its entry.
TEST(VcdCdi, PlayerModule) {
    ASSERT_GT(vcd_player_code().size(), 2000U);
    EXPECT_EQ(vcd_player_code().size() % 2, 0U);
    auto module = vcd_player_module();
    ASSERT_TRUE(module.ok()) << module.error().message;
    auto info = formats::read_os9_module(module.value());
    ASSERT_TRUE(info.ok()) << info.error().message;
    EXPECT_EQ(info.value().name, kVcdPlayerModule);
    EXPECT_EQ(info.value().type, formats::Os9ModuleType::program);
    EXPECT_EQ(info.value().stack_size, 8192U);
    const auto code = vcd_player_code();
    EXPECT_TRUE(std::equal(code.begin(), code.end(), module.value().begin() + info.value().entry));
}

/// The index has the layout that the player reads: the header, 40-byte items, 24-byte lists and
/// the references.
TEST(VcdCdi, IndexLayout) {
    auto index = vcd_cdi_index(menu_plan());
    ASSERT_TRUE(index.ok()) << index.error().message;
    const auto& b = index.value();
    ASSERT_EQ(b.size(), 16U + 3 * 40 + 4 * 24 + 4 * 2);
    EXPECT_EQ(std::vector<u8>(b.begin(), b.begin() + 4), (std::vector<u8>{'D', 'C', 'V', 'C'}));
    EXPECT_EQ(be16(b, 4), 1);   // version
    EXPECT_EQ(be16(b, 6), 3);   // items
    EXPECT_EQ(be16(b, 8), 4);   // lists
    EXPECT_EQ(be16(b, 10), 0);  // first list
    EXPECT_EQ(be16(b, 12), 4);  // references
    EXPECT_EQ(be16(b, 14), 1);  // PAL

    // Item 2: the name with zeros to 24 bytes, the sectors, the channels, the kind and the track.
    const usize item = 16 + 2 * 40;
    EXPECT_EQ(std::string(reinterpret_cast<const char*>(&b[item])), "MPEGAV/AVSEQ01.DAT");
    EXPECT_EQ(b[item + 23], 0);
    EXPECT_EQ(be32(b, item + 24), 600U);
    EXPECT_EQ(be32(b, item + 28), 300U);
    EXPECT_EQ(b[item + 32], 1);
    EXPECT_EQ(b[item + 33], 1);
    EXPECT_EQ(b[item + 34], 0);
    EXPECT_EQ(be16(b, item + 36), 2);
    // Item 0 is a still without audio.
    EXPECT_EQ(b[16 + 33], kVcdNoChannel);
    EXPECT_EQ(b[16 + 34], 1);

    // List 0: a selection list with two choices from reference 0.
    const usize lists = 16 + 3 * 40;
    EXPECT_EQ(b[lists], 2);
    EXPECT_EQ(b[lists + 1], 2);
    EXPECT_EQ(be16(b, lists + 10), 3);   // timeout list
    EXPECT_EQ(be16(b, lists + 12), 30);  // wait
    EXPECT_EQ(be16(b, lists + 14), 1);   // base number
    EXPECT_EQ(be16(b, lists + 16), 0);   // background item
    EXPECT_EQ(be16(b, lists + 18), 0);   // first reference
    // List 2: a play list whose reference starts at 3, with previous 1 and next 3.
    const usize second = lists + 2 * 24;
    EXPECT_EQ(b[second], 1);
    EXPECT_EQ(be16(b, second + 2), 1);
    EXPECT_EQ(be16(b, second + 4), 3);
    EXPECT_EQ(be16(b, second + 6), 0);
    EXPECT_EQ(be16(b, second + 18), 3);
    // List 3: an end list.
    EXPECT_EQ(b[lists + 3 * 24], 3);
    // The references: 1, 2 (menu), 1 (list 1), 2 (list 2).
    const usize refs = lists + 4 * 24;
    EXPECT_EQ(be16(b, refs), 1);
    EXPECT_EQ(be16(b, refs + 2), 2);
    EXPECT_EQ(be16(b, refs + 4), 1);
    EXPECT_EQ(be16(b, refs + 6), 2);
}

/// A plan without lists plays the tracks one after the other.
TEST(VcdCdi, TrackMode) {
    VcdCdiPlan plan;
    plan.items.push_back({"MPEGAV/AVSEQ01.DAT", 0, 0, 1, 1, false, 2});
    auto index = vcd_cdi_index(plan);
    ASSERT_TRUE(index.ok());
    EXPECT_EQ(index.value().size(), 56U);
    EXPECT_EQ(be16(index.value(), 10), kVcdNone);
    EXPECT_EQ(be16(index.value(), 14), 0);  // NTSC
}

/// Plans that the player cannot use are refused.
TEST(VcdCdi, BadPlans) {
    EXPECT_FALSE(vcd_cdi_index(VcdCdiPlan{}).ok());
    auto bad = menu_plan();
    bad.items[1].file = "mpegav/avseq01.dat";
    EXPECT_FALSE(vcd_cdi_index(bad).ok());
    bad = menu_plan();
    bad.items[1].file = "MPEGAV/A_VERY_LONG_NAME_01.DAT";
    EXPECT_FALSE(vcd_cdi_index(bad).ok());
    bad = menu_plan();
    bad.items[0].video_channel = 32;
    EXPECT_FALSE(vcd_cdi_index(bad).ok());
    bad = menu_plan();
    bad.lists[1].next = 4;
    EXPECT_FALSE(vcd_cdi_index(bad).ok());
    bad = menu_plan();
    bad.lists[1].refs = {3};
    EXPECT_FALSE(vcd_cdi_index(bad).ok());
    bad = menu_plan();
    bad.lists[0].refs = {9};
    EXPECT_FALSE(vcd_cdi_index(bad).ok());
    bad = menu_plan();
    bad.lists[0].background = 3;
    EXPECT_FALSE(vcd_cdi_index(bad).ok());
    bad = menu_plan();
    bad.first_list = 7;
    EXPECT_FALSE(vcd_cdi_index(bad).ok());
    bad = menu_plan();
    bad.lists[1].refs.assign(256, 1);
    EXPECT_FALSE(vcd_cdi_index(bad).ok());
    bad = menu_plan();
    const VcdCdiItem copy = bad.items[1];
    bad.items.assign(900, copy);  // 36 KB: more than the player reads
    EXPECT_FALSE(vcd_cdi_index(bad).ok());
}

/// The folder has the player and the index.
TEST(VcdCdi, Folder) {
    auto files = vcd_cdi_folder(menu_plan());
    ASSERT_TRUE(files.ok()) << files.error().message;
    ASSERT_EQ(files.value().size(), 2U);
    EXPECT_EQ(files.value()[0].name, kVcdPlayerFile);
    EXPECT_EQ(files.value()[0].data, vcd_player_module().value());
    EXPECT_EQ(files.value()[1].name, kVcdPlayIndexFile);
    EXPECT_EQ(files.value()[1].data, vcd_cdi_index(menu_plan()).value());
    EXPECT_EQ(kVcdPlayerPath, "CDI/" + std::string(kVcdPlayerFile));
}

}  // namespace
}  // namespace dc::dub
