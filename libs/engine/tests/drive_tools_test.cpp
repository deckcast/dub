// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <gtest/gtest.h>

#include <deckcast/base/types.hpp>
#include <deckcast/cd/mmc.hpp>

#include <algorithm>
#include <chrono>
#include <memory>
#include <string>
#include <vector>

#include "deckcast/dub/drive_tools.hpp"
#include "emulated_burner.hpp"

namespace dc::dub {
namespace {

using cd::test::BurnerState;
using cd::test::make_drive;

/// Gives waits with no pause.
cd::BurnOptions quick() {
    cd::BurnOptions options;
    options.poll_interval = std::chrono::milliseconds(0);
    return options;
}

/// Tells if a line in the lines starts with a prefix.
bool has_line(const std::vector<std::string>& lines, const std::string& prefix) {
    return std::any_of(lines.begin(), lines.end(), [&](const std::string& l) { return l.rfind(prefix, 0) == 0; });
}

/// Gives each tool a label, a unique command-line name, and the facts of its value and its permanence.
TEST(DriveTools, Names) {
    for (const DriveTool tool : kDriveTools) {
        EXPECT_FALSE(drive_tool_label(tool).empty());
        EXPECT_EQ(parse_drive_tool(drive_tool_command(tool)), tool);
    }
    EXPECT_FALSE(parse_drive_tool("explode").has_value());
    EXPECT_TRUE(drive_tool_has_value(DriveTool::set_region));
    EXPECT_FALSE(drive_tool_has_value(DriveTool::lock_tray));
    EXPECT_TRUE(drive_tool_is_permanent(DriveTool::close_disc));
    EXPECT_TRUE(drive_tool_is_permanent(DriveTool::set_region));
    EXPECT_TRUE(drive_tool_is_permanent(DriveTool::format_bd_re));
    EXPECT_FALSE(drive_tool_is_permanent(DriveTool::close_session));
    EXPECT_FALSE(check_drive_tool({DriveTool::close_track, 0}).ok());
    EXPECT_FALSE(check_drive_tool({DriveTool::set_region, 9}).ok());
    EXPECT_FALSE(check_drive_tool({DriveTool::read_speed, 70000}).ok());
    EXPECT_FALSE(check_drive_tool({DriveTool::view_sector, -1}).ok());
    EXPECT_TRUE(check_drive_tool({DriveTool::read_speed, 0}).ok());
}

/// Shows the drive: the disc, the media, the capabilities and the region.
TEST(DriveTools, Info) {
    auto state = std::make_shared<BurnerState>();
    state->profile = cd::profile::dvd_plus_r;
    auto drive = make_drive(state);
    auto lines = run_drive_tool(drive, {DriveTool::info, 0});
    ASSERT_TRUE(lines.ok()) << lines.error().message;
    EXPECT_TRUE(has_line(lines.value(), "Disc: DVD+R")) << lines.value().front();
    EXPECT_TRUE(has_line(lines.value(), "Media: CD-R, CD-RW"));
    EXPECT_TRUE(has_line(lines.value(), "Writes: CD-R, CD-RW, DVD-R (with test write)"));
    EXPECT_TRUE(has_line(lines.value(), "Tray: Tray, lock yes, eject yes"));
    EXPECT_TRUE(
        has_line(lines.value(), "Buffer: 2048 kB. Write speed: 7056 kB/s (speeds of the disc: 7056, 3528 kB/s)"));
    EXPECT_TRUE(
        has_line(lines.value(), "Region: 1 (RPC Phase II, region set), 4 user changes and 4 vendor resets left"));
    state->regions = false;
    lines = run_drive_tool(drive, {DriveTool::info, 0});
    ASSERT_TRUE(lines.ok());
    EXPECT_TRUE(has_line(lines.value(), "Region: none"));
}

/// Locks the tray, closes a track, the session and the disc, and changes the region.
TEST(DriveTools, Actions) {
    auto state = std::make_shared<BurnerState>();
    state->profile = cd::profile::dvd_plus_r;
    auto drive = make_drive(state);
    ASSERT_TRUE(run_drive_tool(drive, {DriveTool::lock_tray, 0}).ok());
    EXPECT_TRUE(state->tray_locked);
    ASSERT_TRUE(run_drive_tool(drive, {DriveTool::unlock_tray, 0}).ok());
    EXPECT_FALSE(state->tray_locked);
    ASSERT_TRUE(run_drive_tool(drive, {DriveTool::rezero, 0}).ok());
    EXPECT_TRUE(state->rezeroed);
    ASSERT_TRUE(run_drive_tool(drive, {DriveTool::sync_cache, 0}, quick()).ok());
    EXPECT_TRUE(state->synced);
    ASSERT_TRUE(run_drive_tool(drive, {DriveTool::close_track, 2}, quick()).ok());
    ASSERT_TRUE(run_drive_tool(drive, {DriveTool::close_session, 0}, quick()).ok());
    ASSERT_TRUE(run_drive_tool(drive, {DriveTool::close_disc, 0}, quick()).ok());
    EXPECT_EQ(state->closes, (std::vector<std::pair<int, int>>{{1, 2}, {2, 0}, {5, 0}}));
    auto speed = run_drive_tool(drive, {DriveTool::read_speed, 0});
    ASSERT_TRUE(speed.ok());
    EXPECT_EQ(speed.value().front(), "The read speed is the maximum");

    auto region = run_drive_tool(drive, {DriveTool::set_region, 2});
    ASSERT_TRUE(region.ok()) << region.error().message;
    EXPECT_EQ(region.value().back(), "Region: 2 (RPC Phase II, region set), 3 user changes and 4 vendor resets left");
    EXPECT_FALSE(run_drive_tool(drive, {DriveTool::set_region, 0}).ok());
    EXPECT_FALSE(run_drive_tool(drive, {DriveTool::format_bd_re, 0}, quick()).ok());
    state->profile = cd::profile::bd_re;
    ASSERT_TRUE(run_drive_tool(drive, {DriveTool::format_bd_re_no_spare, 0}, quick()).ok());
    EXPECT_EQ(state->format_list[8], 0x31 << 2);
}

/// Shows a written data sector as hexadecimal bytes, and gives the error of a sector that does not read.
TEST(DriveTools, Sector) {
    auto state = std::make_shared<BurnerState>();
    std::vector<u8> sector(2048, 0);
    const std::string text = "CD001 DUB";
    std::copy(text.begin(), text.end(), sector.begin() + 16);
    state->sectors[16] = sector;
    auto drive = make_drive(state);
    auto lines = run_drive_tool(drive, {DriveTool::view_sector, 16});
    ASSERT_TRUE(lines.ok()) << lines.error().message;
    ASSERT_EQ(lines.value().size(), 1U + 128U);
    EXPECT_EQ(lines.value()[0], "Sector 16: 2048 bytes");
    EXPECT_EQ(lines.value()[2], "00000010  43 44 30 30 31 20 44 55 42 00 00 00 00 00 00 00  CD001 DUB.......");
    EXPECT_FALSE(run_drive_tool(drive, {DriveTool::view_sector, 17}).ok());
    EXPECT_FALSE(run_drive_tool(drive, {DriveTool::view_raw_sector, 16}).ok());

    const std::vector<u8> three{0x41, 0x00, 0xFF};
    EXPECT_EQ(hex_dump(three, 0x20),
              (std::vector<std::string>{"00000020  41 00 ff                                         A.."}));
}

}  // namespace
}  // namespace dc::dub
