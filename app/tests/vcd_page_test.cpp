// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/base/path.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/dub/dvd_project.hpp>
#include <deckcast/dvd/navigation.hpp>

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <functional>
#include <string>

#include "app_settings.hpp"
#include "menu_preview.hpp"
#include "post_queue.hpp"
#include "shell.hpp"
#include "test_dir.hpp"
#include "vcd_page.hpp"

namespace dc::dub::app {
namespace {

constexpr s64 kSecond = dvd::kTicksPerSecond;

/// The window parts that the page needs, and the page.
struct Fixture {
    test::TestDir dir;
    ui::Root root{ui::Theme::make(ui::Product::dub, ui::Mode::light)};
    Shell shell{root, {}, true};
    AppSettings settings;
    test::PostQueue posts;
    VcdPage page{root, shell, posts.poster(), settings};

    /// Shows the page and lays out the window.
    void show() {
        shell.show(PageId::create_video_cd);
        root.layout({1400, 1000});
    }

    /// Sends a key press.
    void key(ui::Key k) {
        ui::KeyEvent e;
        e.key = k;
        root.dispatch(e);
    }

    /// Sends the key of a digit.
    void digit(char c) {
        ui::KeyEvent e;
        e.character = c;
        e.text = std::string(1, c);
        root.dispatch(e);
    }

    /// Gives the name of the part on the canvas.
    std::string shown() { return page.view().accessible_name(); }

    /// Adds a slideshow of one red picture.
    void add_red_slides() {
        std::ofstream out(dir.path() / "red.ppm", std::ios::binary);
        out << "P6\n32 24\n255\n";
        for (int i = 0; i < 32 * 24; ++i) {
            out.put(static_cast<char>(220)).put(30).put(30);
        }
        out.close();
        page.add_slideshow({"red.ppm"});
    }
};

/// Sets the settings of the disc, keeps them in the project file, and opens a DVD project too.
TEST(VcdPage, KeepsTheDiscSettings) {
    Fixture f;
    f.show();
    EXPECT_FALSE(f.page.dirty());
    f.page.add_video(f.dir.path() / "Beach.mp4");
    EXPECT_FALSE(dvd::has_errors(f.page.issues()));
    f.page.set_kind(vcd::DiscKind::super_video_cd);
    f.page.set_standard(dvd::VideoStandard::pal);
    f.page.set_album("trip_1");
    f.page.set_cdi_player(false);
    f.page.set_files("extras");
    EXPECT_TRUE(f.page.set_video_rate("1800"));
    EXPECT_FALSE(f.page.set_video_rate("fast"));
    const auto project = f.page.vcd_project();
    EXPECT_EQ(project.settings, (VcdSettings{vcd::DiscKind::super_video_cd, "TRIP_1", false, 1800, "extras"}));
    EXPECT_EQ(project.content.standard, dvd::VideoStandard::pal);
    f.page.set_album("a-b");
    EXPECT_TRUE(dvd::has_errors(f.page.issues()));
    f.page.set_album("TRIP_1");

    const auto file = f.dir.path() / "trip.dubvcd";
    ASSERT_TRUE(f.page.save(file).ok());
    f.page.new_project("New", vcd::DiscKind::video_cd, dvd::VideoStandard::ntsc);
    EXPECT_EQ(f.page.parts().size(), 1U);
    ASSERT_TRUE(f.page.open(file).ok());
    EXPECT_EQ(f.page.vcd_project(), project);
    EXPECT_FALSE(f.page.open(f.dir.path() / "none.dubvcd").ok());
    EXPECT_NE(f.page.notice_text().find("Video CD project could not be opened"), std::string::npos);
    EXPECT_EQ(f.page.vcd_project(), project);
}

/// Types numbers and presses the keys of the remote control. The labels show the numbers only in the preview.
TEST(VcdPage, PreviewsLikeAVideoCdPlayer) {
    Fixture f;
    f.page.add_video(f.dir.path() / "Beach.mp4");
    f.page.add_video(f.dir.path() / "Party.mp4");
    f.show();
    f.page.start_preview();
    ASSERT_TRUE(f.page.previewing());
    EXPECT_NE(f.page.notice_text().find("number"), std::string::npos) << f.page.notice_text();
    EXPECT_NE(f.shown().find("Main Menu"), std::string::npos) << f.shown();
    f.page.view().advance_preview(600 * kSecond);  // A still menu waits for a number.
    EXPECT_NE(f.shown().find("Main Menu"), std::string::npos) << f.shown();

    f.digit('2');
    EXPECT_NE(f.shown().find("Party"), std::string::npos) << f.shown();
    f.page.view().advance_preview(600 * kSecond);  // The length of the file is not known.
    EXPECT_NE(f.shown().find("Party"), std::string::npos) << f.shown();
    f.key(ui::Key::end);
    EXPECT_NE(f.shown().find("Main Menu"), std::string::npos) << f.shown();
    f.digit('9');  // The menu has no number 9.
    EXPECT_NE(f.shown().find("Main Menu"), std::string::npos) << f.shown();
    f.key(ui::Key::enter);
    EXPECT_NE(f.shown().find("Beach"), std::string::npos) << f.shown();
    f.key(ui::Key::escape);
    EXPECT_NE(f.shown().find("Main Menu"), std::string::npos) << f.shown();
    f.page.set_kind(vcd::DiscKind::super_video_cd);  // Off during the preview.

    f.page.stop_preview();
    EXPECT_FALSE(f.page.previewing());
    EXPECT_EQ(f.page.vcd_project().settings.kind, vcd::DiscKind::video_cd);
    EXPECT_EQ(f.page.project().menus[0].pages[0].items[1].button()->label, "Beach");
    EXPECT_NE(f.shown().find("Menu: "), std::string::npos) << f.shown();
}

/// Waits for a second digit when the disc has more than nine tracks, and clicks the buttons of a page.
TEST(VcdPreview, TakesTwoDigitsAndClicks) {
    auto project = new_vcd_project("Tracks", vcd::DiscKind::video_cd, dvd::VideoStandard::ntsc);
    project.content.menus.clear();
    for (int i = 1; i <= 12; ++i) {
        dvd::add_video_title(project.content, "T" + std::to_string(i), "t.mpg");
    }
    for (auto& t : project.content.titles) {
        t.end_action = {};
    }
    VcdPreview tracks(project, {});
    /// Gives the index of the title that plays.
    auto playing = [&] {
        const auto& titles = project.content.titles;
        usize i = 0;
        while (i < titles.size() && titles[i].id != tracks.state().title) {
            ++i;
        }
        return i;
    };
    /// Types a digit.
    auto type = [&](char c) {
        ui::KeyEvent e;
        e.character = c;
        EXPECT_TRUE(tracks.key(e));
    };
    EXPECT_EQ(playing(), 0U);
    type('1');
    EXPECT_EQ(playing(), 0U);
    type('2');
    EXPECT_EQ(playing(), 11U);
    type('5');  // 50 is more than 12, so 5 acts at once.
    EXPECT_EQ(playing(), 4U);
    type('1');
    EXPECT_EQ(playing(), 4U);
    tracks.advance(VcdPreview::number_time, 0);
    EXPECT_EQ(playing(), 0U);

    auto pages = new_vcd_project("Pages", vcd::DiscKind::video_cd, dvd::VideoStandard::ntsc);
    const u64 film = dvd::add_video_title(pages.content, "Film", "film.mpg");
    for (int i = 0; i < 9; ++i) {
        add_menu_button(pages.content, pages.content.menus.front().id, "Film", {dvd::LinkKind::title, film});
    }
    VcdPreview menu(pages, {});
    EXPECT_FALSE(menu.highlights());
    /// Gives the button with a link of the shown page.
    auto button = [&](dvd::LinkKind kind) {
        for (const auto& item : menu.project().menus[0].pages[menu.state().page].items) {
            if (item.button() != nullptr && item.button()->link.kind == kind) {
                return item.id;
            }
        }
        return u64{0};
    };
    menu.press(button(dvd::LinkKind::next_page));
    EXPECT_EQ(menu.state().page, 1U);
    menu.press(button(dvd::LinkKind::previous_page));
    EXPECT_EQ(menu.state().page, 0U);
    menu.press(button(dvd::LinkKind::title));
    EXPECT_EQ(menu.state().mode, dvd::PlayerMode::title);
}

/// Ends a title at the length of its files.
TEST(VcdPage, EndsATitleAtItsLength) {
    Fixture f;
    ASSERT_TRUE(f.page.save(f.dir.path() / "slides.dubvcd").ok());
    f.add_red_slides();
    f.show();
    f.page.start_preview();
    f.digit('1');
    EXPECT_NE(f.shown().find("Slideshow"), std::string::npos) << f.shown();
    f.page.view().advance_preview(3600 * kSecond);
    EXPECT_NE(f.shown().find("Main Menu"), std::string::npos) << f.shown();
}

/// Makes the image with the CD-i player on the worker and gives it to the Burn page. A change forgets the image.
TEST(VcdPage, MakesAndBurnsTheImage) {
    Fixture f;
    f.show();
    ASSERT_TRUE(f.page.save(f.dir.path() / "slides.dubvcd").ok());
    f.add_red_slides();
    std::filesystem::path burnt;
    f.page.set_burn_action([&](const std::filesystem::path& cue) { burnt = cue; });

    f.page.make_image(f.dir.path() / "slides.bin");
    EXPECT_TRUE(f.page.encoding());
    f.page.wait_for_worker();
    f.posts.drain();
    EXPECT_FALSE(f.page.encoding());
    ASSERT_TRUE(f.page.imaged().has_value()) << f.page.notice_text();
    EXPECT_TRUE(f.page.imaged()->cdi_player);
    EXPECT_EQ(f.page.imaged()->menu_pages, 1U);
    EXPECT_TRUE(std::filesystem::is_regular_file(f.dir.path() / "slides.cue"));
    EXPECT_NE(f.page.notice_text().find("ready"), std::string::npos) << f.page.notice_text();
    f.page.burn();
    EXPECT_EQ(burnt, f.dir.path() / "slides.cue");
    f.page.set_cdi_player(false);
    EXPECT_FALSE(f.page.imaged().has_value());

    f.page.make_image(f.dir.path() / "again.bin");
    f.page.cancel_encode();
    f.page.wait_for_worker();
    f.posts.drain();
    EXPECT_FALSE(f.page.imaged().has_value());
    EXPECT_NE(f.page.notice_text().find("cancelled"), std::string::npos) << f.page.notice_text();
}

}  // namespace
}  // namespace dc::dub::app
