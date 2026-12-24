// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/base/types.hpp>

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <system_error>

#include "app_settings.hpp"
#include "shell.hpp"

namespace dc::dub::app {
namespace {

/// Checks that each page has its own key, that the key finds the page, and that the table order agrees with the
/// enumeration.
TEST(Shell, FindsEachPageFromItsKey) {
    for (usize i = 0; i < kPageCount; ++i) {
        const auto& info = page_infos()[i];
        EXPECT_EQ(static_cast<usize>(info.page), i);
        EXPECT_EQ(page_from_key(info.key), info.page) << info.key;
    }
    EXPECT_FALSE(page_from_key("no-such-page").has_value());
    EXPECT_EQ(first_page(Tab::create), PageId::create_audio_cd);
    EXPECT_EQ(first_page(Tab::copy), PageId::copy_disc);
    EXPECT_EQ(first_page(Tab::burn), PageId::burn_disc);
    EXPECT_EQ(first_page(Tab::explore), PageId::explore_files);
    EXPECT_EQ(first_page(Tab::convert), PageId::convert_disc_image);
    EXPECT_EQ(tab_name(Tab::convert), "Convert");
    EXPECT_TRUE(info_of(PageId::convert_disc_image).plan.empty());
    EXPECT_FALSE(info_of(PageId::convert_video).plan.empty());
}

/// Checks that the shell starts on the start page and that show makes only one page visible.
TEST(Shell, ShowsOnePageAtATime) {
    ui::Root root(ui::Theme::make(ui::Product::dub, ui::Mode::light));
    Shell shell(root, {}, true);
    EXPECT_EQ(shell.current(), PageId::start);
    EXPECT_TRUE(shell.page(PageId::start).visible());
    shell.show(PageId::burn_usb);
    EXPECT_EQ(shell.current(), PageId::burn_usb);
    for (const auto& info : page_infos()) {
        EXPECT_EQ(shell.page(info.page).visible(), info.page == PageId::burn_usb) << info.key;
    }
}

/// Checks that the sub-tabs show while the pointer is over the tabs or the sub-tabs, stay a short time after it
/// leaves, and then hide.
TEST(Shell, ShowsTheSubTabsOnHover) {
    ui::Root root(ui::Theme::make(ui::Product::dub, ui::Mode::light));
    Shell shell(root, {}, true);
    shell.show(PageId::create_floppy);
    root.layout({1280, 800});
    root.tick(0.0);
    EXPECT_FALSE(shell.sub_tabs_shown());

    // The frame is the menu bar, the header (the tabs), the rows of sub-tabs and the body.
    const auto& frame = *root.content();
    const ui::Rect header = frame.children()[1]->bounds();
    ui::PointerEvent move;
    move.type = ui::PointerType::move;
    move.position = {header.x + header.width / 2.0f, header.y + header.height / 2.0f};
    root.dispatch(move);
    root.tick(1.0);
    EXPECT_TRUE(shell.sub_tabs_shown());
    root.layout({1280, 800});

    // Move down into the row of sub-tabs: the row stays.
    const ui::Rect header_now = frame.children()[1]->bounds();
    move.position = {header_now.x + 40.0f, header_now.bottom() + 20.0f};
    root.dispatch(move);
    root.tick(2.0);
    EXPECT_TRUE(shell.sub_tabs_shown());

    // Leave to the page: the row stays for the delay, then hides.
    move.position = {640.0f, 700.0f};
    root.dispatch(move);
    root.tick(3.0);
    EXPECT_TRUE(shell.sub_tabs_shown());
    root.tick(3.1);
    EXPECT_TRUE(shell.sub_tabs_shown());
    root.tick(3.5);
    EXPECT_FALSE(shell.sub_tabs_shown());
}

/// Checks the media groups of the sub-tabs.
TEST(Shell, GroupsTheSubTabsByMedia) {
    EXPECT_EQ(media_group(PageId::create_floppy), MediaGroup::floppy);
    EXPECT_EQ(media_group(PageId::convert_floppy), MediaGroup::floppy);
    EXPECT_EQ(media_group(PageId::create_audio_cd), MediaGroup::cd);
    EXPECT_EQ(media_group(PageId::create_video_cd), MediaGroup::cd);
    EXPECT_EQ(media_group(PageId::copy_photo_cd), MediaGroup::cd);
    EXPECT_EQ(media_group(PageId::create_dvd_menus), MediaGroup::dvd);
    EXPECT_EQ(media_group(PageId::copy_disc), MediaGroup::any);
    EXPECT_EQ(media_group_name(MediaGroup::dvd), "DVD");
    ui::Root root(ui::Theme::make(ui::Product::dub, ui::Mode::light));
    Shell shell(root, {}, true);
    shell.show(PageId::create_data);
    shell.pin_sub_tabs(true);
    root.tick(0.0);
    EXPECT_TRUE(shell.sub_tabs_shown());
    shell.pin_sub_tabs(false);
    root.tick(1.0);
    root.tick(2.0);
    EXPECT_FALSE(shell.sub_tabs_shown());
}

/// Checks the File menu shortcuts: Ctrl+O, Ctrl+Shift+O and Ctrl+N call their actions, and Ctrl+Q closes the program. A
/// key without an action is not used.
TEST(Shell, CallsTheFileMenuShortcuts) {
    ui::Root root(ui::Theme::make(ui::Product::dub, ui::Mode::light));
    int open = 0;
    int folder = 0;
    int quit = 0;
    int fresh = 0;
    ShellActions actions;
    actions.new_file = [&] { ++fresh; };
    actions.open = [&] { ++open; };
    actions.open_folder = [&] { ++folder; };
    Shell shell(root, std::move(actions), true);
    shell.set_actions({.close = [&] { ++quit; }});
    const auto press = [&](const ui::KeyEvent& event) { return shell.commands().handle_key(root, event); };
    ui::KeyEvent key;
    key.modifiers = ui::mod_control;
    key.character = 'o';
    EXPECT_TRUE(press(key));
    key.modifiers = ui::mod_control | ui::mod_shift;
    EXPECT_TRUE(press(key));
    key.modifiers = ui::mod_control;
    key.character = 'q';
    EXPECT_TRUE(press(key));
    key.character = 'n';
    EXPECT_TRUE(press(key));
    key.character = 's';
    EXPECT_FALSE(press(key));
    key.modifiers = ui::mod_none;
    key.character = 'o';
    EXPECT_FALSE(press(key));
    EXPECT_EQ(open, 1);
    EXPECT_EQ(folder, 1);
    EXPECT_EQ(quit, 1);
    EXPECT_EQ(fresh, 1);
}

/// Checks that the command table and the menus of the shell have no fault, and that each page has a command.
TEST(Shell, HasACommandForEachPage) {
    ui::Root root(ui::Theme::make(ui::Product::dub, ui::Mode::light));
    PageId changed = PageId::start;
    ShellActions actions;
    actions.page_changed = [&](PageId page) { changed = page; };
    Shell shell(root, std::move(actions), true);
    EXPECT_TRUE(shell.problems().empty());
    for (const auto& info : page_infos()) {
        EXPECT_TRUE(shell.commands().run("page." + std::string(info.key))) << info.key;
        EXPECT_EQ(shell.current(), info.page);
        EXPECT_EQ(changed, info.page);
    }
    EXPECT_TRUE(shell.commands().run("tab.explore"));
    EXPECT_EQ(shell.current(), first_page(Tab::explore));
    EXPECT_FALSE(shell.commands().enabled("tools.database"));
}

/// Checks that the jobs rail shows "No jobs" with no job, and the name of a job.
TEST(Shell, ShowsTheJob) {
    ui::Root root(ui::Theme::make(ui::Product::dub, ui::Mode::light));
    Shell shell(root, {}, true);
    EXPECT_EQ(shell.job_text(), "No jobs");
    shell.show_job("Copy · Album", "Track 1 of 8", 0.1f);
    EXPECT_EQ(shell.job_text(), "Copy · Album");
    shell.show_job("", "", 0.0f);
    EXPECT_EQ(shell.job_text(), "No jobs");
}

/// Checks that the start page setting and the last page stay in the settings file.
TEST(Shell, KeepsTheStartPageSetting) {
    const auto file = std::filesystem::temp_directory_path() / "dub_test_shell_settings.json";
    std::error_code ec;
    std::filesystem::remove(file, ec);
    EXPECT_TRUE(load_settings(file).show_start_page);
    AppSettings settings;
    settings.show_start_page = false;
    settings.last_page = "burn-usb";
    save_settings(settings, file);
    const auto loaded = load_settings(file);
    EXPECT_FALSE(loaded.show_start_page);
    EXPECT_EQ(loaded.last_page, "burn-usb");
    std::filesystem::remove(file, ec);
}

/// Checks that the options of the rip stay in the settings file, and that a read offset in an older file, which does
/// not tell who gave it, counts as an offset of the user.
TEST(Shell, KeepsTheRipSettings) {
    const auto file = std::filesystem::temp_directory_path() / "dub_test_rip_settings.json";
    std::error_code ec;
    std::filesystem::remove(file, ec);
    const auto fresh = load_settings(file);
    EXPECT_FALSE(fresh.test_and_copy);
    EXPECT_TRUE(fresh.ctdb_repair);
    EXPECT_FALSE(fresh.ctdb_submit);
    EXPECT_FALSE(fresh.read_offset_set);
    AppSettings settings;
    settings.test_and_copy = true;
    settings.ctdb_repair = false;
    settings.ctdb_submit = true;
    settings.read_offset = 6;
    save_settings(settings, file);
    auto loaded = load_settings(file);
    EXPECT_TRUE(loaded.test_and_copy);
    EXPECT_FALSE(loaded.ctdb_repair);
    EXPECT_TRUE(loaded.ctdb_submit);
    EXPECT_EQ(loaded.read_offset, 6);
    EXPECT_FALSE(loaded.read_offset_set);
    std::ofstream(file) << R"({"read_offset": 6})";
    EXPECT_TRUE(load_settings(file).read_offset_set);
    std::filesystem::remove(file, ec);
}

}  // namespace
}  // namespace dc::dub::app
