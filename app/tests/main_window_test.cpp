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
#include "post_queue.hpp"

namespace dc::dub::app {
namespace {

using test::PostQueue;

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

/// A window with online demo data, ready to rip to WAV files in a new folder.
class OnlineRip {
public:
    /// Reads the demo disc with damaged sectors and a drive in the drive offset list.
    OnlineRip(const std::string& name, AppSettings settings, std::vector<s32> damaged, s32 listed_offset = 0)
        : dir_(std::filesystem::temp_directory_path() / name) {
        std::filesystem::remove_all(dir_, ec_);
        settings.output_dir = dir_;
        settings.format = OutputFormat::wav;
        window_.emplace(root_, posts_.poster(), make_demo_online_source(std::move(damaged), listed_offset), settings,
                        std::filesystem::path{});
        root_.layout({1280, 800});
        wait();
    }

    /// Stops the window, then removes the files.
    ~OnlineRip() {
        window_.reset();
        std::filesystem::remove_all(dir_, ec_);
    }
    OnlineRip(const OnlineRip&) = delete;
    OnlineRip& operator=(const OnlineRip&) = delete;

    /// Waits for the worker and the cover, and runs their events.
    void wait() {
        window_->wait_for_worker();
        window_->wait_for_cover();
        posts_.drain();
    }

    /// Rips the disc and gives the report.
    const RipReport& rip() {
        window_->start_rip();
        wait();
        return window_->last_report().value();
    }

    /// Gives the window.
    MainWindow& window() { return *window_; }

private:
    std::filesystem::path dir_;
    std::error_code ec_;
    ui::Root root_{ui::Theme::make(ui::Product::dub, ui::Mode::light)};
    PostQueue posts_;
    std::optional<MainWindow> window_;
};

/// Checks test and copy and the CTDB submission of a good rip: each status shows the test, and CTDB answers.
TEST(MainWindow, TestsCopiesAndSends) {
    AppSettings settings;
    settings.test_and_copy = true;
    settings.ctdb_submit = true;
    OnlineRip rip("dub_test_main_window_test_copy", settings, {});
    ASSERT_EQ(rip.window().state(), MainWindow::State::ready);
    const auto& report = rip.rip();
    EXPECT_TRUE(report.ok());
    for (const auto& t : report.tracks) {
        ASSERT_TRUE(t.test.has_value());
        EXPECT_TRUE(t.test->matches());
    }
    const auto status = rip.window().track_model().cell(0, 8);
    EXPECT_NE(status.find("test OK"), std::string::npos) << status;
    EXPECT_FALSE(report.ctdb_repair.has_value());
    EXPECT_EQ(rip.window().last_submission(), "CTDB submission: success.");
}

/// Checks the CTDB repair of the window: a damaged sector is repaired, and a repaired rip is not sent. Without the
/// setting, the rip keeps the damage.
TEST(MainWindow, RepairsWithCtdb) {
    AppSettings settings;
    settings.ctdb_submit = true;
    {
        OnlineRip rip("dub_test_main_window_repair", settings, {700});
        const auto& report = rip.rip();
        ASSERT_TRUE(report.ctdb_repair.has_value());
        EXPECT_TRUE(report.ctdb_repair->repaired) << report.ctdb_repair->error;
        EXPECT_EQ(report.ctdb_repair->sectors, std::vector<s32>{700});
        EXPECT_EQ(rip.window().last_submission(), "CTDB submission: none, the rip was repaired.");
    }
    settings.ctdb_repair = false;
    settings.ctdb_submit = false;
    OnlineRip rip("dub_test_main_window_repair", settings, {700});
    EXPECT_FALSE(rip.rip().ctdb_repair.has_value());
    EXPECT_FALSE(rip.window().last_report()->ok());
    EXPECT_TRUE(rip.window().last_submission().empty());
}

/// Checks the read offset: the drive offset list gives it, an offset of the user stays, and the search gives one.
TEST(MainWindow, FindsTheReadOffset) {
    {
        OnlineRip rip("dub_test_main_window_offset", AppSettings{}, {}, 30);
        EXPECT_EQ(rip.window().settings().read_offset, 30);
        EXPECT_FALSE(rip.window().settings().read_offset_set);
        rip.window().find_read_offset();
        rip.wait();
        ASSERT_TRUE(rip.window().last_offset_search().has_value());
        EXPECT_EQ(rip.window().last_offset_search()->best(), 6);
        rip.window().set_read_offset(6);
        EXPECT_EQ(rip.window().settings().read_offset, 6);
        EXPECT_TRUE(rip.window().settings().read_offset_set);
    }
    AppSettings settings;
    settings.read_offset = 102;
    settings.read_offset_set = true;
    OnlineRip rip("dub_test_main_window_offset", settings, {}, 30);
    EXPECT_EQ(rip.window().settings().read_offset, 102);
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

/// Forensic mode locks the writes, saves the restore data, shows the menu check mark, and comes back at the next start.
TEST(MainWindow, TurnsForensicModeOnAndOff) {
    const auto dir = std::filesystem::temp_directory_path() / "dub_test_forensic_mode";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    std::filesystem::create_directories(dir);
    const auto file = dir / "settings.json";
    ui::Root root(ui::Theme::make(ui::Product::dub, ui::Mode::light));
    AppSettings settings;
    settings.output_dir = dir;
    settings.online = false;
    {
        PostQueue posts;  // A queue for each window: a post of a closed window must not run.
        MainWindow window(root, posts.poster(), make_demo_source(0), settings, file);
        window.wait_for_worker();
        posts.drain();
        window.set_forensic_mode(true);
        window.wait_for_forensic();
        posts.drain();
        EXPECT_TRUE(window.source().forensic_mode());
        EXPECT_TRUE(window.forensic_mode());
        EXPECT_TRUE(window.commands().checked("tools.forensic_mode"));
        EXPECT_TRUE(window.settings().forensic_mode);
        EXPECT_EQ(window.settings().mount_block_restore, "demo");
        // The restore data is in the file at once, for a crash.
        EXPECT_EQ(load_settings(file).mount_block_restore, "demo");
        auto write = window.source().open_usb("demo-usb-1", fs::DriveAccess::read_write);
        ASSERT_FALSE(write.ok());
        EXPECT_EQ(write.error().code, ErrorCode::unsupported);
        EXPECT_TRUE(window.source().open_usb("demo-usb-1", fs::DriveAccess::read_only).ok());
        EXPECT_FALSE(window.source().check_usb_volume("demo-usb-1", 1048576).ok());
    }
    // A close stops the mount block but keeps the setting: the next window turns it on again.
    const AppSettings saved = load_settings(file);
    EXPECT_TRUE(saved.forensic_mode);
    EXPECT_TRUE(saved.mount_block_restore.empty());
    EXPECT_TRUE(saved.ask_admin_at_start);  // The default: Windows asks for administrator rights at the start.
    {
        PostQueue posts;
        MainWindow window(root, posts.poster(), make_demo_source(0), saved, file);
        window.wait_for_worker();
        window.wait_for_forensic();
        posts.drain();
        EXPECT_TRUE(window.source().forensic_mode());
        window.set_forensic_mode(false);
        window.wait_for_forensic();
        posts.drain();
        EXPECT_FALSE(window.source().forensic_mode());
        EXPECT_FALSE(window.commands().checked("tools.forensic_mode"));
        EXPECT_FALSE(window.settings().forensic_mode);
        EXPECT_TRUE(window.source().open_usb("demo-usb-1", fs::DriveAccess::read_write).ok());
    }
    std::filesystem::remove_all(dir, ec);
}

/// Checks that the commands and the menus have no fault, and that the settings window opens over the real pages.
TEST(MainWindow, HasTheCommandsOfTheFrame) {
    ui::Root root(ui::Theme::make(ui::Product::dub, ui::Mode::light));
    PostQueue posts;
    AppSettings settings;
    settings.online = false;
    MainWindow window(root, posts.poster(), make_demo_source(0), settings, {});
    window.wait_for_worker();
    posts.drain();
    EXPECT_TRUE(window.problems().empty());
    EXPECT_FALSE(window.commands().enabled("file.open_folder"));
    EXPECT_TRUE(window.commands().run("page.burn-usb"));
    EXPECT_EQ(window.current(), PageId::burn_usb);
    EXPECT_EQ(window.settings().last_page, "burn-usb");
    EXPECT_TRUE(window.commands().run("file.new"));
    EXPECT_EQ(window.current(), PageId::create_audio_cd);

    int closed = 0;
    window.set_actions({.close = [&] { ++closed; }, .save_hot_keys = [](const dc::app::HotKeys&) {}});
    EXPECT_TRUE(window.commands().run("app.exit"));
    EXPECT_EQ(closed, 1);
    EXPECT_NE(window.show_settings(), nullptr);
}

/// Restore data of a crashed run is used at the start, also with forensic mode off.
TEST(MainWindow, RestoresTheMountSettingsAfterACrash) {
    ui::Root root(ui::Theme::make(ui::Product::dub, ui::Mode::light));
    PostQueue posts;
    AppSettings settings;
    settings.online = false;
    settings.mount_block_restore = "demo";
    MainWindow window(root, posts.poster(), make_demo_source(0), settings, {});
    window.wait_for_worker();
    window.wait_for_forensic();
    posts.drain();
    EXPECT_FALSE(window.source().forensic_mode());
    EXPECT_TRUE(window.settings().mount_block_restore.empty());
}

}  // namespace
}  // namespace dc::dub::app
