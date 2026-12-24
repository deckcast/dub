// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/base/path.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/dub/dvd_project.hpp>
#include <deckcast/dvd/navigation.hpp>
#include <deckcast/media/dvd_video.hpp>

#include <gtest/gtest.h>

#include <deque>
#include <fstream>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

#include "app_settings.hpp"
#include "counting_painter.hpp"
#include "dvd_menu_view.hpp"
#include "dvd_page.hpp"
#include "dvd_video_frames.hpp"
#include "shell.hpp"
#include "test_dir.hpp"

namespace dc::dub::app {
namespace {

/// The window parts that the page needs. The page runs no worker, so posted functions run at once.
struct Fixture {
    test::TestDir dir;
    ui::Root root{ui::Theme::make(ui::Product::dub, ui::Mode::light)};
    Shell shell{root, {}, true};
    AppSettings settings;

    /// Gives a post function that runs the function at once.
    static Post poster() {
        return [](std::function<void()> fn) { fn(); };
    }

    /// Shows the page and lays out the window.
    void show() {
        shell.show(PageId::create_dvd_menus);
        root.layout({1400, 1000});
    }

    /// Sends a pointer event of a type at a point, with the left button for down and up.
    void pointer(ui::PointerType type, ui::Point at) {
        ui::PointerEvent e;
        e.type = type;
        e.position = at;
        e.button = type == ui::PointerType::move ? ui::PointerButton::none : ui::PointerButton::left;
        root.dispatch(e);
    }

    /// Sends a key press.
    void key(ui::Key k) {
        ui::KeyEvent e;
        e.key = k;
        root.dispatch(e);
    }
};

/// Gives the point of the window at a point of the frame of the view.
ui::Point frame_point(DvdMenuView& view, dvd::Aspect aspect, f64 x, f64 y) {
    const ui::Rect frame = dvd_frame_rect(view.bounds(), aspect);
    return {frame.x + static_cast<f32>(x) * frame.width, frame.y + static_cast<f32>(y) * frame.height};
}

/// Fits 4:3 and 16:9 frames into the view, and finds the top item and the top button at a point.
TEST(DvdMenuView, FitsTheFrameAndFindsItems) {
    const ui::Rect wide = dvd_frame_rect({0, 0, 800, 300}, dvd::Aspect::standard);
    EXPECT_FLOAT_EQ(wide.height, 300.0f);
    EXPECT_FLOAT_EQ(wide.width, 400.0f);
    EXPECT_FLOAT_EQ(wide.x, 200.0f);
    const ui::Rect tall = dvd_frame_rect({0, 0, 320, 600}, dvd::Aspect::widescreen);
    EXPECT_FLOAT_EQ(tall.width, 320.0f);
    EXPECT_FLOAT_EQ(tall.height, 180.0f);
    EXPECT_FLOAT_EQ(tall.y, 210.0f);

    dvd::MenuPage page;
    page.items.push_back(dvd::MenuItem{1, {0.1, 0.1, 0.9, 0.9}, dvd::PictureItem{"back.png", 1.0}});
    dvd::ButtonItem button;
    button.label = "Play";
    page.items.push_back(dvd::MenuItem{2, {0.4, 0.4, 0.6, 0.5}, button});
    page.items.push_back(dvd::MenuItem{3, {0.45, 0.42, 0.55, 0.48}, dvd::TextItem{}});
    EXPECT_EQ(dvd_item_at(page, 0.5, 0.45), 3U);
    EXPECT_EQ(dvd_item_at(page, 0.5, 0.45, true), 2U);
    EXPECT_EQ(dvd_item_at(page, 0.2, 0.2), 1U);
    EXPECT_EQ(dvd_item_at(page, 0.2, 0.2, true), 0U);
    EXPECT_EQ(dvd_item_at(page, 0.95, 0.95), 0U);
}

/// Adds video titles with their buttons, a chapter and a scene menu, and lists the parts.
TEST(DvdPage, AddsTitlesChaptersAndSceneMenus) {
    Fixture f;
    DvdPage page(f.root, f.shell, Fixture::poster(), f.settings);
    ASSERT_EQ(page.parts().size(), 1U);
    EXPECT_FALSE(page.dirty());
    page.add_video(f.dir.path() / "Beach.mp4");
    page.add_video(f.dir.path() / "Party.mp4");
    page.add_slideshow({f.dir.path() / "a.jpg", f.dir.path() / "b.jpg"});
    EXPECT_TRUE(page.dirty());
    ASSERT_EQ(page.parts().size(), 4U);
    EXPECT_EQ(page.part_model().cell(1, 0), "Beach");
    EXPECT_EQ(page.part_model().cell(1, 1), "Title");
    EXPECT_EQ(page.part_model().cell(3, 1), "Slideshow");
    EXPECT_EQ(dvd::page_buttons(page.project().menus[0].pages[0]).size(), 3U);
    EXPECT_FALSE(dvd::has_errors(page.issues()));

    EXPECT_FALSE(page.add_chapter("1:30"));  // No title is selected.
    page.select_part(1);
    EXPECT_FALSE(page.add_chapter("soon"));
    EXPECT_TRUE(page.add_chapter("1:30"));
    EXPECT_EQ(page.project().titles[0].chapters.size(), 2U);
    page.add_scene_menu();
    ASSERT_EQ(page.project().menus.size(), 2U);
    EXPECT_EQ(page.view().menu(), page.project().menus[1].id);
    EXPECT_EQ(dvd::page_buttons(page.project().menus[0].pages[0]).size(), 4U);
    page.select_part(0);
    EXPECT_EQ(page.view().menu(), page.project().menus[0].id);
    page.delete_part();
    EXPECT_NE(page.notice_text().find("main menu stays"), std::string::npos) << page.notice_text();
    page.select_part(1);
    page.delete_part();
    EXPECT_EQ(page.project().menus.size(), 1U);

    page.new_project("Trip", dvd::VideoStandard::pal, dvd::Aspect::widescreen);
    EXPECT_EQ(page.project().name, "Trip");
    EXPECT_EQ(page.parts().size(), 1U);
    EXPECT_TRUE(page.file().empty());
}

/// Adds, names, links, moves and deletes items on the canvas, and adds and turns pages.
TEST(DvdPage, EditsTheItemsOfAPage) {
    Fixture f;
    DvdPage page(f.root, f.shell, Fixture::poster(), f.settings);
    page.add_video(f.dir.path() / "Beach.mp4");
    f.show();

    page.add_text();
    const u64 text = page.view().selected();
    ASSERT_NE(text, 0U);
    page.set_item_text("Welcome");
    page.add_button();
    const u64 button = page.view().selected();
    ASSERT_NE(button, text);
    page.set_item_text("Watch");
    const auto options = page.link_options();
    const usize title_option =
        static_cast<usize>(std::find(options.begin(), options.end(), "Title: Beach") - options.begin());
    ASSERT_LT(title_option, options.size());
    page.set_item_link(title_option);
    EXPECT_EQ(options.back(), "Stop");

    const auto& items = page.project().menus[0].pages[0].items;
    const auto* watch = items.back().button();
    ASSERT_NE(watch, nullptr);
    EXPECT_EQ(watch->label, "Watch");
    EXPECT_EQ(watch->link.kind, dvd::LinkKind::title);
    EXPECT_EQ(std::get<dvd::TextItem>(items[items.size() - 2].content).text, "Welcome");

    // Drag the button by a tenth of the frame to the right, then move it one pixel down with a key.
    const dvd::Rect before = items.back().rect;
    auto& view = page.view();
    const f64 cx = (before.left + before.right) / 2.0;
    const f64 cy = (before.top + before.bottom) / 2.0;
    f.pointer(ui::PointerType::down, frame_point(view, dvd::Aspect::standard, cx, cy));
    EXPECT_EQ(view.selected(), button);
    f.pointer(ui::PointerType::move, frame_point(view, dvd::Aspect::standard, cx + 0.1, cy));
    f.pointer(ui::PointerType::up, frame_point(view, dvd::Aspect::standard, cx + 0.1, cy));
    EXPECT_NEAR(items.back().rect.left, before.left + 0.1, 0.01);
    EXPECT_NEAR(items.back().rect.top, before.top, 0.01);
    const f64 top = items.back().rect.top;
    f.key(ui::Key::down);
    EXPECT_NEAR(items.back().rect.top, top + 1.0 / 720.0, 1e-9);

    // Drag the corner handle to make the button larger.
    const dvd::Rect moved = items.back().rect;
    f.pointer(ui::PointerType::down, frame_point(view, dvd::Aspect::standard, moved.right, moved.bottom));
    f.pointer(ui::PointerType::move, frame_point(view, dvd::Aspect::standard, moved.right + 0.05, moved.bottom + 0.05));
    f.pointer(ui::PointerType::up, frame_point(view, dvd::Aspect::standard, moved.right + 0.05, moved.bottom + 0.05));
    EXPECT_NEAR(items.back().rect.right, moved.right + 0.05, 0.01);
    EXPECT_NEAR(items.back().rect.left, moved.left, 1e-9);

    const usize count = items.size();
    f.key(ui::Key::del);
    EXPECT_EQ(page.project().menus[0].pages[0].items.size(), count - 1);
    EXPECT_EQ(page.view().selected(), 0U);

    page.add_page();
    EXPECT_EQ(page.project().menus[0].pages.size(), 2U);
    EXPECT_EQ(page.view().page(), 1U);
    page.turn_page(-1);
    EXPECT_EQ(page.view().page(), 0U);
    page.turn_page(-1);
    EXPECT_EQ(page.view().page(), 0U);
}

/// Adds, renames and edits a script on Create › DVD programming, links a button and a start script to it, and deletes
/// it with its links.
TEST(DvdPage, EditsScripts) {
    Fixture f;
    DvdPage page(f.root, f.shell, Fixture::poster(), f.settings);
    page.add_video(f.dir.path() / "Beach.mp4");
    f.show();
    EXPECT_EQ(page.selected_script(), 0U);
    EXPECT_TRUE(info_of(PageId::create_dvd_program).plan.empty());

    page.add_script();
    ASSERT_EQ(page.project().scripts.size(), 1U);
    const u64 script = page.project().scripts.front().id;
    EXPECT_EQ(page.selected_script(), script);
    EXPECT_EQ(page.parts().size(), 2U);  // The menu and the title: scripts are not parts of the list.
    page.rename_script("Pick");
    EXPECT_EQ(page.project().scripts.front().name, "Pick");
    page.rename_script("");
    EXPECT_EQ(page.project().scripts.front().name, "Pick");

    f.shell.show(PageId::create_dvd_program);
    f.root.layout({1400, 1000});
    page.script_editor().set_text_mode(true);
    page.script_editor().set_text("r0 = random 2\nif r0 == 1 go title " +
                                  std::to_string(page.project().titles.front().id) + "\n");
    EXPECT_EQ(page.project().scripts.front().commands.size(), 2U);
    EXPECT_TRUE(page.dirty());

    // A second script shows in the editor; the first one shows again when it is selected.
    page.add_script();
    EXPECT_NE(page.selected_script(), script);
    EXPECT_TRUE(page.script_editor().commands().empty());
    page.select_script(script);
    EXPECT_EQ(page.script_editor().commands().size(), 2U);

    // The first menu: a button runs the script, and the script runs before each page.
    page.add_button();
    const auto options = page.link_options();
    const usize script_option =
        static_cast<usize>(std::find(options.begin(), options.end(), "Script: Pick") - options.begin());
    ASSERT_LT(script_option, options.size());
    page.set_item_link(script_option);
    EXPECT_EQ(page.project().menus[0].pages[0].items.back().button()->link.kind, dvd::LinkKind::script);
    EXPECT_EQ(page.start_script_options(), (std::vector<std::string>{"None", "Pick", "Script 2"}));
    page.set_start_script(1);
    EXPECT_EQ(page.project().menus[0].start_script, script);

    // Delete the script: the links to it go, and the other script shows.
    page.delete_script();
    ASSERT_EQ(page.project().scripts.size(), 1U);
    EXPECT_NE(page.selected_script(), script);
    EXPECT_EQ(page.project().menus[0].start_script, 0U);
    EXPECT_EQ(page.project().menus[0].pages[0].items.back().button()->link.kind, dvd::LinkKind::none);
}

/// Sets the background, the music and the length of the shown menu, and the canvas draws the background picture.
TEST(DvdPage, SetsMenuBackgroundsAndMusic) {
    Fixture f;
    DvdPage page(f.root, f.shell, Fixture::poster(), f.settings);
    f.show();
    test::write_bmp(f.dir.path() / "back.bmp", 8, 6, 0, 0, 200);
    const auto back = path_to_utf8(f.dir.path() / "back.bmp");
    page.set_menu_background(back);
    EXPECT_EQ(page.project().menus[0].background, back);
    EXPECT_EQ(page.menu_media_text(), "Background: back.bmp, music: none");
    page.set_menu_background("sea.mp4");
    EXPECT_EQ(page.menu_media_text(), "Background: sea.mp4 (video, loops), music: none");
    page.set_menu_music("song.mp3");
    EXPECT_EQ(page.project().menus[0].music, "song.mp3");
    EXPECT_TRUE(page.set_menu_length("0:20"));
    EXPECT_EQ(page.project().menus[0].length, 20 * dvd::kTicksPerSecond);
    EXPECT_FALSE(page.set_menu_length("later"));
    EXPECT_EQ(page.project().menus[0].length, 20 * dvd::kTicksPerSecond);
    EXPECT_TRUE(page.set_menu_length("auto"));
    EXPECT_EQ(page.project().menus[0].length, 0);
    page.set_menu_music("");
    page.set_menu_background(back);
    EXPECT_TRUE(page.dirty());

    // The canvas draws the background picture.
    CountingPainter painter;
    f.root.paint(painter);
    EXPECT_GE(painter.images, 1U);
}

/// Saves the project, opens it again, and reports a file that is not a project.
TEST(DvdPage, SavesAndOpensProjects) {
    Fixture f;
    DvdPage page(f.root, f.shell, Fixture::poster(), f.settings);
    page.add_video(f.dir.path() / "Beach.mp4");
    const auto file = f.dir.path() / "trip.dubdvd";
    ASSERT_TRUE(page.save(file).ok());
    EXPECT_FALSE(page.dirty());
    EXPECT_EQ(page.file(), file);
    page.new_project("Other", dvd::VideoStandard::ntsc, dvd::Aspect::standard);
    ASSERT_TRUE(page.open(file).ok());
    EXPECT_EQ(page.parts().size(), 2U);
    EXPECT_FALSE(page.dirty());
    EXPECT_FALSE(page.open(f.dir.path() / "missing.dubdvd").ok());
    EXPECT_NE(page.notice_text().find("could not be opened"), std::string::npos) << page.notice_text();
}

/// Runs the preview: the arrow keys move the highlight, Enter plays a title after the activated time, and Esc goes
/// back to the menu. The edit controls are off while the preview runs.
TEST(DvdPage, PreviewsLikeAPlayer) {
    Fixture f;
    DvdPage page(f.root, f.shell, Fixture::poster(), f.settings);
    page.add_video(f.dir.path() / "Beach.mp4");
    page.add_video(f.dir.path() / "Party.mp4");
    f.show();
    page.start_preview();
    ASSERT_TRUE(page.previewing());
    EXPECT_TRUE(page.view().previewing());
    EXPECT_NE(page.notice_text().find("arrow keys"), std::string::npos) << page.notice_text();
    page.add_text();  // The canvas has no selection in the preview, so nothing is added.
    EXPECT_EQ(page.project().menus[0].pages[0].items.size(), 3U);

    f.key(ui::Key::down);
    f.key(ui::Key::enter);
    page.view().advance_preview(dvd::kActivatedTime);
    EXPECT_NE(page.view().accessible_name().find("Party"), std::string::npos) << page.view().accessible_name();
    f.key(ui::Key::escape);
    EXPECT_NE(page.view().accessible_name().find("Main Menu"), std::string::npos) << page.view().accessible_name();

    f.root.layout({1400, 1000});  // The preview notice moved the canvas.
    const auto& items = page.project().menus[0].pages[0].items;
    const auto& first = items[1].rect;
    f.pointer(ui::PointerType::down, frame_point(page.view(), dvd::Aspect::standard, (first.left + first.right) / 2,
                                                 (first.top + first.bottom) / 2));
    page.view().advance_preview(dvd::kActivatedTime);
    EXPECT_NE(page.view().accessible_name().find("Beach"), std::string::npos) << page.view().accessible_name();

    page.stop_preview();
    EXPECT_FALSE(page.previewing());
    EXPECT_FALSE(page.view().previewing());
}

/// A queue of posted functions that the test runs on its own thread, as the event loop does.
class PostQueue {
public:
    /// Gives the post function of the queue.
    Post poster() {
        return [this](std::function<void()> fn) {
            const std::lock_guard lock(mutex_);
            queue_.push_back(std::move(fn));
        };
    }

    /// Runs the posted functions until the queue is empty.
    void drain() {
        for (;;) {
            std::function<void()> fn;
            {
                const std::lock_guard lock(mutex_);
                if (queue_.empty()) {
                    return;
                }
                fn = std::move(queue_.front());
                queue_.pop_front();
            }
            fn();
        }
    }

private:
    std::mutex mutex_;
    std::deque<std::function<void()>> queue_;
};

/// Writes a binary PPM picture of one colour.
void write_ppm(const std::filesystem::path& file, u32 width, u32 height, u8 r, u8 g, u8 b) {
    std::ofstream out(file, std::ios::binary);
    out << "P6\n" << width << " " << height << "\n255\n";
    for (u32 i = 0; i < width * height; ++i) {
        out.put(static_cast<char>(r)).put(static_cast<char>(g)).put(static_cast<char>(b));
    }
}

/// Encodes a saved slideshow project on the worker, with relative paths, then stops a second encode at once.
TEST(DvdPage, EncodesTheTitles) {
    Fixture f;
    PostQueue posts;
    DvdPage page(f.root, f.shell, posts.poster(), f.settings);
    f.show();
    write_ppm(f.dir.path() / "red.ppm", 32, 24, 220, 30, 30);
    write_ppm(f.dir.path() / "green.ppm", 24, 32, 30, 220, 30);
    page.add_slideshow({"red.ppm", "green.ppm"});
    ASSERT_TRUE(page.save(f.dir.path() / "slides.dubdvd").ok());
    ASSERT_EQ(page.project().titles.size(), 1U);

    page.encode(f.dir.path() / "out");
    EXPECT_TRUE(page.encoding());
    page.start_preview();  // Off while the encode runs.
    EXPECT_FALSE(page.previewing());
    page.wait_for_worker();
    posts.drain();
    EXPECT_FALSE(page.encoding());
    ASSERT_EQ(page.encoded().size(), 1U) << page.notice_text();
    EXPECT_EQ(page.encoded()[0].file, f.dir.path() / "out" / "TITLE_01.mpg");
    EXPECT_GT(std::filesystem::file_size(page.encoded()[0].file), 0U);
    EXPECT_NE(page.notice_text().find("encoded"), std::string::npos) << page.notice_text();

    page.encode(f.dir.path() / "again");
    page.cancel_encode();
    page.wait_for_worker();
    posts.drain();
    EXPECT_FALSE(page.encoding());
    EXPECT_TRUE(page.encoded().empty());
    EXPECT_NE(page.notice_text().find("cancelled"), std::string::npos) << page.notice_text();
}

/// Draws the menus, encodes the titles and the menus on the worker and writes the VIDEO_TS folder.
TEST(DvdPage, MakesTheVideoTsFolder) {
    Fixture f;
    PostQueue posts;
    DvdPage page(f.root, f.shell, posts.poster(), f.settings);
    f.show();
    write_ppm(f.dir.path() / "red.ppm", 32, 24, 220, 30, 30);
    page.add_slideshow({"red.ppm"});
    ASSERT_TRUE(page.save(f.dir.path() / "slides.dubdvd").ok());

    page.author(f.dir.path() / "disc");
    EXPECT_TRUE(page.encoding());
    page.wait_for_worker();
    posts.drain();
    EXPECT_FALSE(page.encoding());
    ASSERT_TRUE(page.authored().has_value()) << page.notice_text();
    EXPECT_EQ(page.authored()->titles, 1U);
    EXPECT_EQ(page.authored()->menu_pages, 1U);
    EXPECT_TRUE(std::filesystem::is_regular_file(f.dir.path() / "disc" / "VIDEO_TS" / "VIDEO_TS.IFO"));
    EXPECT_NE(page.notice_text().find("ready"), std::string::npos) << page.notice_text();

    page.author(f.dir.path() / "again");
    page.cancel_encode();
    page.wait_for_worker();
    posts.drain();
    EXPECT_FALSE(page.authored().has_value());
    EXPECT_NE(page.notice_text().find("cancelled"), std::string::npos) << page.notice_text();
}

/// Writes the disc image of an authored folder on the worker. The engine test DvdImage.StopsWhenCancelled covers
/// Cancel: this image is too small to stop it in time on each machine.
TEST(DvdPage, MakesTheDiscImage) {
    Fixture f;
    PostQueue posts;
    DvdPage page(f.root, f.shell, posts.poster(), f.settings);
    f.show();
    write_ppm(f.dir.path() / "red.ppm", 32, 24, 220, 30, 30);
    page.add_slideshow({"red.ppm"});
    ASSERT_TRUE(page.save(f.dir.path() / "slides.dubdvd").ok());
    page.author(f.dir.path() / "disc");
    page.wait_for_worker();
    posts.drain();
    ASSERT_TRUE(page.authored().has_value()) << page.notice_text();

    page.make_image(f.dir.path() / "disc", f.dir.path() / "slides.iso");
    EXPECT_TRUE(page.encoding());
    page.wait_for_worker();
    posts.drain();
    EXPECT_FALSE(page.encoding());
    ASSERT_TRUE(page.imaged().has_value()) << page.notice_text();
    EXPECT_EQ(page.imaged()->layer_break, 0U);
    EXPECT_EQ(std::filesystem::file_size(f.dir.path() / "slides.iso"), page.imaged()->sectors * 2048);
    EXPECT_NE(page.notice_text().find("ready"), std::string::npos) << page.notice_text();

    page.make_image(f.dir.path() / "missing", f.dir.path() / "again.iso");
    page.wait_for_worker();
    posts.drain();
    EXPECT_FALSE(page.imaged().has_value());
    EXPECT_FALSE(std::filesystem::exists(f.dir.path() / "again.iso"));
    EXPECT_NE(page.notice_text().find("not made"), std::string::npos) << page.notice_text();
}

/// Makes a VIDEO_TS folder, then opens it as a new project: the page opens the project and names it.
TEST(DvdPage, OpensAVideoTsFolder) {
    Fixture f;
    PostQueue posts;
    DvdPage page(f.root, f.shell, posts.poster(), f.settings);
    f.show();
    write_ppm(f.dir.path() / "red.ppm", 32, 24, 220, 30, 30);
    page.add_slideshow({"red.ppm"});
    ASSERT_TRUE(page.save(f.dir.path() / "slides.dubdvd").ok());
    page.author(f.dir.path() / "disc");
    page.wait_for_worker();
    posts.drain();
    ASSERT_TRUE(page.authored().has_value()) << page.notice_text();

    const auto file = f.dir.path() / "imported" / "copy.dubdvd";
    page.import_folder(f.dir.path() / "disc", file);
    EXPECT_TRUE(page.encoding());
    page.wait_for_worker();
    posts.drain();
    EXPECT_FALSE(page.encoding());
    EXPECT_EQ(page.file(), file) << page.notice_text();
    EXPECT_EQ(page.project().titles.size(), 1U);
    EXPECT_NE(page.notice_text().find("Opened the VIDEO_TS folder"), std::string::npos) << page.notice_text();
    EXPECT_TRUE(std::filesystem::is_regular_file(f.dir.path() / "imported" / "TITLE_01.mpg"));

    page.import_folder(f.dir.path() / "missing", f.dir.path() / "other.dubdvd");
    page.wait_for_worker();
    posts.drain();
    EXPECT_NE(page.notice_text().find("could not be opened"), std::string::npos) << page.notice_text();
}

/// Writes a DVD stream of a number of frames of one grey level, as a menu video.
void write_grey_video(const std::filesystem::path& file, u32 frames, u8 grey) {
    auto writer = media::DvdStreamWriter::create(file, {});
    ASSERT_TRUE(writer.ok()) << writer.error().message;
    const media::RgbFrame picture{160, 120, std::vector<u8>(160 * 120 * 3, grey)};
    for (u32 i = 0; i < frames; ++i) {
        ASSERT_TRUE(writer.value()->write_frame(picture).ok());
    }
    ASSERT_TRUE(writer.value()->finish().ok());
}

/// Reads the frames of a video on its thread, loops them, and calls the function after the read on the UI thread.
TEST(DvdVideoFrames, ReadsAndLoopsFrames) {
    test::TestDir dir;
    write_grey_video(dir.path() / "sea.mpg", 60, 150);  // About 2 s.
    PostQueue posts;
    int loaded = 0;
    DvdVideoFrames frames(dir.path(), posts.poster(), [&loaded] {
        /// Counts the reads.
        ++loaded;
    });
    EXPECT_EQ(frames.frame("sea.mpg", 0, 0), nullptr);  // The read starts.
    EXPECT_EQ(frames.length("sea.mpg", 0), 0);
    frames.wait();
    EXPECT_FALSE(frames.loading());
    posts.drain();
    EXPECT_EQ(loaded, 1);
    const auto first = frames.frame("sea.mpg", 0, 0);
    ASSERT_NE(first, nullptr);
    EXPECT_EQ(first->width, 320);
    EXPECT_NEAR(first->pixels[0].r, 150, 6);
    const s64 length = frames.length("sea.mpg", 0);
    EXPECT_NEAR(static_cast<f64>(length), 2.0 * dvd::kTicksPerSecond, 0.3 * dvd::kTicksPerSecond);
    EXPECT_EQ(frames.frame("sea.mpg", 0, length), first);  // It loops.
    EXPECT_NE(frames.frame("sea.mpg", 0, dvd::kTicksPerSecond), first);

    EXPECT_EQ(frames.frame("missing.mpg", 0, 0), nullptr);
    frames.wait();
    EXPECT_EQ(frames.frame("missing.mpg", 0, 0), nullptr);
    EXPECT_EQ(frames.length("missing.mpg", 0), 0);

    dvd::Menu menu;
    menu.id = 7;
    menu.background = "sea.mpg";
    EXPECT_NEAR(static_cast<f64>(frames.play_length(menu)), 2.0 * dvd::kTicksPerSecond, 0.3 * dvd::kTicksPerSecond);
    menu.length = 5 * dvd::kTicksPerSecond;
    EXPECT_EQ(frames.play_length(menu), 5 * dvd::kTicksPerSecond);
}

/// The canvas asks for the frames of the background video and of a moving scene button, and draws them.
TEST(DvdPage, PlaysMenuVideosOnTheCanvas) {
    Fixture f;
    PostQueue posts;
    DvdPage page(f.root, f.shell, posts.poster(), f.settings);
    f.show();
    write_grey_video(f.dir.path() / "sea.mpg", 45, 90);
    write_grey_video(f.dir.path() / "film.mpg", 30, 200);
    const auto sea = path_to_utf8(f.dir.path() / "sea.mpg");
    const auto film = path_to_utf8(f.dir.path() / "film.mpg");
    page.set_menu_background(sea);
    page.add_video(f.dir.path() / "film.mpg");
    page.select_part(1);
    page.add_scene_menu();  // The scene button shows the film, and the menu keeps the background.
    const auto* scenes = page.project().find_menu(page.view().menu());
    ASSERT_NE(scenes, nullptr);
    ASSERT_EQ(scenes->background, sea);

    CountingPainter painter;
    f.root.paint(painter);
    page.video_frames().wait();
    posts.drain();
    EXPECT_GT(page.video_frames().length(sea, 0), 0);
    EXPECT_GT(page.video_frames().length(film, 0), 0);
    ASSERT_EQ(page.video_frames().page_videos(page.project(), scenes->pages[0]).size(), 1U);
    CountingPainter again;
    f.root.paint(again);
    EXPECT_GE(again.images, 2U);  // The background frame and the button frame.
}

}  // namespace
}  // namespace dc::dub::app
