// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/base/types.hpp>

#include <gtest/gtest.h>

#include <deque>
#include <filesystem>
#include <fstream>
#include <functional>
#include <mutex>
#include <system_error>

#include "main_window.hpp"

namespace dc::dub::app {
namespace {

/// A queue of posted functions that the test runs on its own thread, as the event loop does.
class PostQueue {
public:
    /// Gives the post function of the queue.
    Poster poster() {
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

/// Checks the whole flow with the demo disc: the read, the album from CD-TEXT, and a rip to WAV files.
TEST(MainWindow, ReadsAndRipsTheDemoDisc) {
    const auto dir = std::filesystem::temp_directory_path() / "dub_test_main_window";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    ui::Root root(ui::Theme::make(ui::Product::dub, ui::Mode::light));
    PostQueue posts;
    AppSettings settings;
    settings.output_dir = dir;
    settings.format = OutputFormat::wav;
    settings.online = false;
    settings.hdcd_decode = true;
    MainWindow window(root, posts.poster(), make_demo_source(0), settings, {});
    root.layout({1280, 800});
    window.wait_for_worker();
    posts.drain();
    ASSERT_EQ(window.state(), MainWindow::State::ready);
    EXPECT_EQ(window.album().title, "Rip. Tag. Mix. Sing. Cast.");
    EXPECT_EQ(window.album().tracks.size(), 8U);
    // The demo source gives a cover, which the window shows and the rip puts in the files.
    window.wait_for_cover();
    posts.drain();
    ASSERT_TRUE(window.album().cover.has_value());
    EXPECT_EQ(window.album().cover->mime_type, "image/png");
    ASSERT_NE(window.cover_view().image(), nullptr);
    EXPECT_EQ(window.cover_view().image()->width, 320);

    window.start_rip();
    EXPECT_EQ(window.state(), MainWindow::State::ripping);
    window.wait_for_worker();
    posts.drain();
    EXPECT_EQ(window.state(), MainWindow::State::ready);
    ASSERT_TRUE(window.last_report().has_value());
    EXPECT_TRUE(window.last_report()->ok());
    ASSERT_EQ(window.last_report()->tracks.size(), 8U);
    for (const auto& t : window.last_report()->tracks) {
        EXPECT_TRUE(std::filesystem::exists(t.output)) << t.output;
    }
    EXPECT_TRUE(std::filesystem::exists(window.last_report()->cue));
    // The demo disc is a CD+G disc: each track gets a .cdg file with all graphics.
    ASSERT_TRUE(window.last_report()->cdg.has_value());
    EXPECT_EQ(window.last_report()->cdg->tracks.size(), 8U);
    EXPECT_EQ(window.last_report()->cdg->dropped(), 0);
    EXPECT_TRUE(std::filesystem::exists(cdg_file_for(window.last_report()->tracks.front().output)));
    // Track 6 of the demo disc has HDCD: the status says so, and the decoded 24-bit file is made.
    const auto& hdcd = window.last_report()->tracks[5];
    ASSERT_TRUE(hdcd.hdcd.has_value());
    EXPECT_TRUE(std::filesystem::exists(hdcd.hdcd_output)) << hdcd.hdcd_output;
    EXPECT_EQ(window.track_model().cell(5, 8), "Secure, HDCD");
    EXPECT_EQ(window.track_model().cell(4, 8), "Secure");
    EXPECT_EQ(window.last_report()->cover.filename(), "cover.png");
    EXPECT_TRUE(std::filesystem::exists(window.last_report()->cover));
    std::filesystem::remove_all(dir, ec);
}

/// Checks the album data flow: the read shows the CD-TEXT, the lookup by the TOC opens the release list with covers,
/// a search gives releases whose tracks come when the user picks one, and "Use CD-TEXT" goes back.
TEST(MainWindow, LooksUpAndSearchesReleases) {
    ui::Root root(ui::Theme::make(ui::Product::dub, ui::Mode::light));
    PostQueue posts;
    AppSettings settings;
    settings.online = false;
    MainWindow window(root, posts.poster(), make_demo_source(0), settings, {});
    root.layout({1280, 800});
    window.wait_for_worker();
    posts.drain();
    ASSERT_EQ(window.state(), MainWindow::State::ready);
    EXPECT_EQ(window.album().title, "Rip. Tag. Mix. Sing. Cast.");
    EXPECT_TRUE(window.album().release_id.empty());
    EXPECT_TRUE(window.candidates().empty());

    window.look_up_online();
    window.wait_for_worker();
    posts.drain();
    ASSERT_EQ(window.candidates().size(), 2U);
    ASSERT_EQ(window.thumbnails().size(), 2U);
    EXPECT_NE(window.thumbnails()[1], nullptr);
    EXPECT_TRUE(window.release_list_open());
    window.use_release(1);
    EXPECT_FALSE(window.release_list_open());
    EXPECT_EQ(window.album().title, "Rip. Tag. Mix. Sing. Cast. (Deluxe Edition)");
    EXPECT_EQ(window.album().release_id, "demo-release-2");
    ASSERT_EQ(window.album().tracks.size(), 8U);
    EXPECT_NE(window.album().tracks[0].title.find("(Remastered)"), std::string::npos);
    EXPECT_EQ(window.track_model().cell(0, 1), window.album().tracks[0].title);

    net::ReleaseQuery query;
    query.title = "deluxe";
    window.search_online(query);
    window.wait_for_worker();
    posts.drain();
    ASSERT_EQ(window.candidates().size(), 1U);
    EXPECT_TRUE(window.candidates()[0].media[0].tracks.empty());
    EXPECT_TRUE(window.release_list_open());
    window.use_release(0);
    window.wait_for_worker();
    posts.drain();
    EXPECT_EQ(window.album().release_id, "demo-release-2");
    EXPECT_EQ(window.album().tracks.size(), 8U);

    window.use_cd_text();
    EXPECT_EQ(window.album().title, "Rip. Tag. Mix. Sing. Cast.");
    EXPECT_TRUE(window.album().release_id.empty());
    window.wait_for_cover();
    posts.drain();
}

/// Checks that a status with a percentage shows a progress bar in its cell and other statuses do not.
TEST(MainWindow, ShowsTrackProgressInTheStatus) {
    ui::Root root(ui::Theme::make(ui::Product::dub, ui::Mode::light));
    PostQueue posts;
    AppSettings settings;
    settings.online = false;
    MainWindow window(root, posts.poster(), make_demo_source(0), settings, {});
    root.layout({1280, 800});
    window.wait_for_worker();
    posts.drain();
    ASSERT_EQ(window.state(), MainWindow::State::ready);
    window.show_sample_progress();
    const auto& model = window.track_model();
    constexpr usize status_column = 8;
    EXPECT_FALSE(model.cell_progress(0, status_column).has_value());  // "Accurate (AR 24, CTDB 12)"
    ASSERT_TRUE(model.cell_progress(2, status_column).has_value());   // "Encoding 64%"
    EXPECT_FLOAT_EQ(*model.cell_progress(2, status_column), 0.64F);
    ASSERT_TRUE(model.cell_progress(3, status_column).has_value());  // "Ripping 38%"
    EXPECT_FLOAT_EQ(*model.cell_progress(3, status_column), 0.38F);
    EXPECT_FALSE(model.cell_progress(4, status_column).has_value());  // "Waiting"
    EXPECT_FALSE(model.cell_progress(3, 1).has_value());              // the title
    window.wait_for_cover();
    posts.drain();
}

/// Checks the disc image rip of the window: the box makes the rip button rip an image.
TEST(MainWindow, RipsADiscImage) {
    const auto dir = std::filesystem::temp_directory_path() / "dub_test_main_window_image";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    ui::Root root(ui::Theme::make(ui::Product::dub, ui::Mode::light));
    PostQueue posts;
    AppSettings settings;
    settings.output_dir = dir;
    settings.online = false;
    settings.disc_image = true;
    MainWindow window(root, posts.poster(), make_demo_source(0), settings, {});
    root.layout({1280, 800});
    window.wait_for_worker();
    posts.drain();
    ASSERT_EQ(window.state(), MainWindow::State::ready);
    EXPECT_TRUE(window.image_mode());
    window.start_rip();
    window.wait_for_worker();
    posts.drain();
    ASSERT_TRUE(window.last_image().has_value());
    const auto& image = window.last_image()->rip;
    EXPECT_TRUE(image.secure());
    EXPECT_FALSE(window.last_report().has_value());
    EXPECT_EQ(std::filesystem::file_size(image.bin), 12450U * 2352U);
    EXPECT_EQ(std::filesystem::file_size(image.sub), 12450U * 96U);
    EXPECT_NE(image.cue_text.find("TRACK 08 AUDIO"), std::string::npos);
    EXPECT_EQ(image.bin.parent_path().filename(), "Rip. Tag. Mix. Sing. Cast");
    EXPECT_TRUE(std::filesystem::exists(window.last_image()->log));
    std::filesystem::remove_all(dir, ec);
}

/// Checks that a disc image of another container goes through the conversion: a CloneCD image with its log.
TEST(MainWindow, RipsADiscImageToCloneCd) {
    const auto dir = std::filesystem::temp_directory_path() / "dub_test_main_window_image_ccd";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    ui::Root root(ui::Theme::make(ui::Product::dub, ui::Mode::light));
    PostQueue posts;
    AppSettings settings;
    settings.output_dir = dir;
    settings.online = false;
    settings.disc_image = true;
    settings.image_format = 1;  // CloneCD.
    MainWindow window(root, posts.poster(), make_demo_source(0), settings, {});
    root.layout({1280, 800});
    window.wait_for_worker();
    posts.drain();
    ASSERT_EQ(window.state(), MainWindow::State::ready);
    window.start_rip();
    window.wait_for_worker();
    posts.drain();
    ASSERT_TRUE(window.last_image().has_value());
    const auto& files = window.last_image()->files;
    ASSERT_FALSE(files.empty());
    EXPECT_EQ(files.front().extension(), ".ccd");
    auto img = files.front();
    EXPECT_EQ(std::filesystem::file_size(img.replace_extension(".img")), 12450U * 2352U);
    std::filesystem::remove_all(dir, ec);
}

/// Reads the demo DVD-ROM to an ISO file: the disc needs an image, the read keeps a sector that fails as zeros,
/// and the notice and the log tell about it.
TEST(MainWindow, ReadsADvdToAnIsoFile) {
    const auto dir = std::filesystem::temp_directory_path() / "dub_test_main_window_dvd";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    ui::Root root(ui::Theme::make(ui::Product::dub, ui::Mode::light));
    PostQueue posts;
    AppSettings settings;
    settings.output_dir = dir;
    settings.online = false;
    MainWindow window(root, posts.poster(), make_demo_dvd_source(0, {100}), settings, {});
    root.layout({1280, 800});
    window.wait_for_worker();
    posts.drain();
    ASSERT_EQ(window.state(), MainWindow::State::ready);
    window.start_rip();
    window.wait_for_worker();
    posts.drain();
    ASSERT_TRUE(window.last_data_read().has_value());
    const auto& r = *window.last_data_read();
    EXPECT_EQ(r.iso.extension(), ".iso");
    EXPECT_EQ(r.sectors, 4096);
    EXPECT_EQ(r.unreadable, std::vector<s32>{100});
    EXPECT_EQ(std::filesystem::file_size(r.iso), 4096U * 2048U);
    EXPECT_FALSE(r.log.empty());
    EXPECT_FALSE(window.last_image().has_value());
    std::ifstream in(r.iso, std::ios::binary);
    in.seekg(101 * 2048);
    EXPECT_EQ(in.get(), 101);
    std::filesystem::remove_all(dir, ec);
}

/// Checks that a rip adds the tracks to the library, and that a second read of the disc tells about the rip.
TEST(MainWindow, AddsTheRipToTheLibrary) {
    const auto dir = std::filesystem::temp_directory_path() / "dub_test_main_window_library";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    ui::Root root(ui::Theme::make(ui::Product::dub, ui::Mode::light));
    PostQueue posts;
    AppSettings settings;
    settings.output_dir = dir;
    settings.format = OutputFormat::flac;
    settings.online = false;
    MainWindow window(root, posts.poster(), make_demo_source(0), settings, {}, memory_catalog);
    root.layout({1280, 800});
    window.wait_for_worker();
    posts.drain();
    ASSERT_EQ(window.state(), MainWindow::State::ready);
    EXPECT_TRUE(window.database_name().empty());
    window.connect_database(memory_catalog);
    window.wait_for_database();
    posts.drain();
    EXPECT_EQ(window.database_name(), "SQLite");
    EXPECT_TRUE(window.earlier_rips().empty());

    window.start_rip();
    window.wait_for_worker();
    posts.drain();
    ASSERT_TRUE(window.last_report().has_value());
    ASSERT_TRUE(window.last_library().has_value());
    EXPECT_TRUE(window.last_library()->ok) << window.last_library()->text;
    EXPECT_EQ(window.last_library()->text, "Library: 8 new and 0 updated tracks in SQLite.");

    window.read_disc();
    window.wait_for_worker();
    posts.drain();
    EXPECT_EQ(window.earlier_rips().rfind("Last rip: ", 0), 0U) << window.earlier_rips();
    // Track 6 of the demo disc has HDCD.
    EXPECT_NE(window.earlier_rips().find("8 tracks, no problems, HDCD."), std::string::npos) << window.earlier_rips();
    std::filesystem::remove_all(dir, ec);
}

/// Checks that the window does not touch a library when it has none or the user turns it off.
TEST(MainWindow, SkipsTheLibraryWhenOff) {
    const auto dir = std::filesystem::temp_directory_path() / "dub_test_main_window_no_library";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    ui::Root root(ui::Theme::make(ui::Product::dub, ui::Mode::light));
    PostQueue posts;
    AppSettings settings;
    settings.output_dir = dir;
    settings.format = OutputFormat::wav;
    settings.online = false;
    settings.add_to_library = false;
    MainWindow window(root, posts.poster(), make_demo_source(0), settings, {}, memory_catalog);
    root.layout({1280, 800});
    window.wait_for_worker();
    posts.drain();
    window.connect_database(memory_catalog);
    window.wait_for_database();
    posts.drain();
    window.start_rip();
    window.wait_for_worker();
    posts.drain();
    ASSERT_TRUE(window.last_report().has_value());
    EXPECT_FALSE(window.last_library().has_value());
    std::filesystem::remove_all(dir, ec);
}

/// Checks that the window starts with no database, rips to files only, and says so in the status bar.
TEST(MainWindow, WorksWithoutADatabase) {
    const auto dir = std::filesystem::temp_directory_path() / "dub_test_main_window_files_only";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    ui::Root root(ui::Theme::make(ui::Product::dub, ui::Mode::light));
    PostQueue posts;
    AppSettings settings;
    settings.output_dir = dir;
    settings.format = OutputFormat::wav;
    settings.online = false;
    MainWindow window(root, posts.poster(), make_demo_source(0), settings, {});
    root.layout({1280, 800});
    window.wait_for_worker();
    posts.drain();
    EXPECT_TRUE(window.database_name().empty());
    EXPECT_NE(window.status_right().find("No database"), std::string::npos) << window.status_right();
    window.start_rip();
    window.wait_for_worker();
    posts.drain();
    ASSERT_TRUE(window.last_report().has_value());
    EXPECT_TRUE(window.last_report()->ok());
    EXPECT_FALSE(window.last_library().has_value());
    std::filesystem::remove_all(dir, ec);
}

/// Checks a connect to a database file, a failed connect that keeps the old database, and a disconnect.
TEST(MainWindow, ConnectsAndDisconnects) {
    const auto dir = std::filesystem::temp_directory_path() / "dub_test_main_window_connect";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    std::filesystem::create_directories(dir, ec);
    const auto file = dir / "studio.sqlite";
    {
        db::Config config;
        config.file = file;
        ASSERT_TRUE(RipCatalog::open(db::Connection::open(config).value()).ok());
    }
    ui::Root root(ui::Theme::make(ui::Product::dub, ui::Mode::light));
    PostQueue posts;
    AppSettings settings;
    settings.output_dir = dir;
    settings.online = false;
    MainWindow window(root, posts.poster(), make_demo_source(0), settings, {});
    root.layout({1280, 800});
    window.wait_for_worker();
    posts.drain();

    window.connect_database([file] { return file_catalog(file); });
    window.wait_for_database();
    posts.drain();
    EXPECT_EQ(window.database_name(), "studio.sqlite");
    EXPECT_NE(window.status_right().find("Database: studio.sqlite"), std::string::npos) << window.status_right();

    window.connect_database([dir] { return file_catalog(dir / "missing.sqlite"); });
    window.wait_for_database();
    posts.drain();
    EXPECT_EQ(window.database_name(), "studio.sqlite");

    window.show_database_dialog();
    window.disconnect_database();

    window.set_output_folder(dir / "Rips");
    window.choose_output_folder();
    root.layout({1280, 800});
    EXPECT_TRUE(window.database_name().empty());
    EXPECT_NE(window.status_right().find("No database"), std::string::npos) << window.status_right();
    std::filesystem::remove_all(dir, ec);
}

}  // namespace
}  // namespace dc::dub::app
