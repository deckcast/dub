// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/base/types.hpp>

#include <gtest/gtest.h>

#include <filesystem>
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
    EXPECT_EQ(first_page(Tab::create), Page::create_audio_cd);
    EXPECT_EQ(first_page(Tab::copy), Page::copy_disc);
    EXPECT_EQ(first_page(Tab::burn), Page::burn_disc);
    EXPECT_EQ(first_page(Tab::explore), Page::explore_files);
    EXPECT_EQ(first_page(Tab::convert), Page::convert_disc_image);
    EXPECT_EQ(tab_name(Tab::convert), "Convert");
    EXPECT_TRUE(info_of(Page::convert_disc_image).plan.empty());
    EXPECT_FALSE(info_of(Page::convert_video).plan.empty());
}

/// Checks that the shell starts on the start page and that show makes only one page visible.
TEST(Shell, ShowsOnePageAtATime) {
    ui::Root root(ui::Theme::make(ui::Product::dub, ui::Mode::light));
    Shell shell(root, {}, true);
    EXPECT_EQ(shell.current(), Page::start);
    EXPECT_TRUE(shell.page(Page::start).visible());
    shell.show(Page::burn_usb);
    EXPECT_EQ(shell.current(), Page::burn_usb);
    for (const auto& info : page_infos()) {
        EXPECT_EQ(shell.page(info.page).visible(), info.page == Page::burn_usb) << info.key;
    }
}

/// Checks the File menu shortcuts: Ctrl+O, Ctrl+Shift+O and Ctrl+Q call their actions, and a key without an action is
/// not used.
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
    actions.quit = [&] { ++quit; };
    Shell shell(root, std::move(actions), true);
    ui::KeyEvent key;
    key.modifiers = ui::mod_control;
    key.character = 'o';
    EXPECT_TRUE(shell.handle_key(key));
    key.modifiers = ui::mod_control | ui::mod_shift;
    EXPECT_TRUE(shell.handle_key(key));
    key.modifiers = ui::mod_control;
    key.character = 'q';
    EXPECT_TRUE(shell.handle_key(key));
    key.character = 'n';
    EXPECT_TRUE(shell.handle_key(key));
    key.character = 's';
    EXPECT_FALSE(shell.handle_key(key));
    key.modifiers = ui::mod_none;
    key.character = 'o';
    EXPECT_FALSE(shell.handle_key(key));
    EXPECT_EQ(open, 1);
    EXPECT_EQ(folder, 1);
    EXPECT_EQ(quit, 1);
    EXPECT_EQ(fresh, 1);
}

/// Checks that the jobs rail shows "No jobs" with no job, and the name of a job.
TEST(Shell, ShowsTheJob) {
    ui::Root root(ui::Theme::make(ui::Product::dub, ui::Mode::light));
    Shell shell(root, {}, true);
    EXPECT_EQ(shell.job_text(), "No jobs");
    shell.set_job("Copy · Album", "Track 1 of 8", 0.1f);
    EXPECT_EQ(shell.job_text(), "Copy · Album");
    shell.set_job("", "", 0.0f);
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

}  // namespace
}  // namespace dc::dub::app
