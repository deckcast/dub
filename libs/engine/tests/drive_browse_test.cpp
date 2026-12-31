// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <gtest/gtest.h>

#include <deckcast/cd/mmc.hpp>
#include <deckcast/dub/data_session.hpp>
#include <deckcast/dub/drive_browse.hpp>

#include "emulated_burner.hpp"
#include "game_disc_images.hpp"
#include "game_drive.hpp"
#include "test_dir.hpp"

#include <memory>
#include <string>

namespace dc::dub {
namespace {

using test::TestDir;
using test::write_text;

/// Opens the disc in the emulated drive: a blank disc, one session, then two sessions. The emulated drive gives only
/// READ TOC format 1, so the browser opens the last session and refuses an earlier one.
TEST(DriveBrowser, OpensTheDiscInADrive) {
    TestDir dir;
    write_text(dir.path() / "one" / "old.txt", "old file");
    write_text(dir.path() / "two" / "new.txt", "new file");
    auto state = std::make_shared<cd::test::BurnerState>();
    state->profile = cd::profile::cd_r;
    state->last_lead_out = 359849;
    state->link_sectors = 7;
    auto open = [&state](const BrowseOptions& options = {}) {
        return open_drive_browser(std::make_unique<cd::Drive>(cd::test::make_drive(state)), options);
    };
    EXPECT_EQ(open().error().code, ErrorCode::not_found);

    DataBuildSettings first;
    first.sources = {dir.path() / "one"};
    first.output = dir.path() / "one.iso";
    first.label = "DRIVE_TEST";
    first.systems = FileSystems::iso9660_joliet;
    ASSERT_TRUE(DataBuildJob(first).run().ok());
    DataBurnSettings keep;
    keep.keep_appendable = true;
    auto burn_drive = cd::test::make_drive(state);
    auto burned = DataBurnJob(burn_drive, first.output, keep).run();
    ASSERT_TRUE(burned.ok()) << burned.error().message;
    state->appendable = burned.value().discs.at(0).appendable;

    auto browser = open();
    ASSERT_TRUE(browser.ok()) << browser.error().message;
    EXPECT_TRUE(browser.value()->info().disc);
    EXPECT_EQ(browser.value()->info().session, 1);
    EXPECT_EQ(browser.value()->info().file_system, BrowseFileSystem::joliet);
    EXPECT_EQ(browser.value()->info().label, "DRIVE_TEST");
    auto list = browser.value()->list("/");
    ASSERT_TRUE(list.ok()) << list.error().message;
    ASSERT_EQ(list.value().size(), 1U);
    EXPECT_EQ(list.value()[0].name, "old.txt");
    browser.value().reset();

    DataBuildSettings second;
    second.sources = {dir.path() / "two"};
    second.output = dir.path() / "two.iso";
    second.systems = FileSystems::iso9660_joliet;
    auto drive = cd::test::make_drive(state);
    auto added = append_data_session(drive, second, keep);
    ASSERT_TRUE(added.ok()) << added.error().message;
    state->appendable = added.value().burn.discs.at(0).appendable;

    browser = open();
    ASSERT_TRUE(browser.ok()) << browser.error().message;
    EXPECT_EQ(browser.value()->info().session, 2);
    EXPECT_EQ(browser.value()->info().sessions, 2);
    // The last session holds the file of the first session too.
    std::string text(8, '\0');
    auto n = browser.value()->read("/old.txt", 0, std::span<u8>(reinterpret_cast<u8*>(text.data()), text.size()));
    ASSERT_TRUE(n.ok()) << n.error().message;
    EXPECT_EQ(text, "old file");
    n = browser.value()->read("/new.txt", 0, std::span<u8>(reinterpret_cast<u8*>(text.data()), text.size()));
    ASSERT_TRUE(n.ok()) << n.error().message;
    EXPECT_EQ(text, "new file");

    BrowseOptions earlier;
    earlier.session = 1;
    EXPECT_EQ(open(earlier).error().code, ErrorCode::unsupported);
}

/// Shows the files of an Xbox disc in a drive with the Kreon firmware, and locks the drive when the browser closes.
TEST(DriveBrowser, OpensAnXboxDisc) {
    test::GameDriveState state;
    state.image = fs::test::make_xdvdfs_disc({{"default.xbe", std::vector<u8>(5000, 7)}});
    auto browser = open_drive_browser(test::make_game_drive(state), {});
    ASSERT_TRUE(browser.ok()) << browser.error().message;
    EXPECT_TRUE(browser.value()->info().disc);
    EXPECT_EQ(browser.value()->info().file_system, BrowseFileSystem::xdvdfs);
    auto list = browser.value()->list("/");
    ASSERT_TRUE(list.ok()) << list.error().message;
    ASSERT_EQ(list.value().size(), 1U);
    EXPECT_EQ(list.value()[0].name, "default.xbe");
    std::vector<u8> bytes(5000);
    ASSERT_TRUE(browser.value()->read("/default.xbe", 0, bytes).ok());
    EXPECT_EQ(bytes, std::vector<u8>(5000, 7));
    EXPECT_EQ(state.lock, 2);
    browser.value().reset();
    EXPECT_EQ(state.lock, 0);
}

}  // namespace
}  // namespace dc::dub
