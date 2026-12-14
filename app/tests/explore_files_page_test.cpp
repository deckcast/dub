// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/base/path.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/dub/image_convert.hpp>
#include <deckcast/fs/block_sink.hpp>
#include <deckcast/fs/disc_image.hpp>
#include <deckcast/fs/dmg.hpp>
#include <deckcast/fs/iso_builder.hpp>

#include <gtest/gtest.h>

#include <deque>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "app_settings.hpp"
#include "disc_source.hpp"
#include "explore_files_page.hpp"
#include "shell.hpp"
#include "test_dir.hpp"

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

/// Reads all bytes of a file.
std::vector<u8> read_all(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

/// Writes an ISO file with Joliet names: "/Music/Album/01 Intro.flac" (6000 bytes), "/Music/notes.txt" (5 bytes)
/// and "/readme.txt" (3 bytes).
void make_iso(const std::filesystem::path& file) {
    fs::IsoBuilder builder;
    fs::DateTime date;
    date.year = 2026;
    date.month = 12;
    date.day = 14;
    date.hour = 9;
    date.minute = 30;
    ASSERT_TRUE(
        builder.add_file("/Music/Album/01 Intro.flac", 6000, date, fs::bytes_reader(std::vector<u8>(6000, 'f'))).ok());
    ASSERT_TRUE(builder.add_file("/Music/notes.txt", 5, date, fs::bytes_reader(std::vector<u8>(5, 'n'))).ok());
    ASSERT_TRUE(builder.add_file("/readme.txt", 3, date, fs::bytes_reader(std::vector<u8>(3, 'r'))).ok());
    fs::IsoBuildOptions options;
    options.header.label = "EXPLORE";
    auto sink = fs::FileSink::create(file, 2048);
    ASSERT_TRUE(sink.ok());
    ASSERT_TRUE(builder.build(*sink.value(), options).ok());
}

/// The window parts that the page needs.
struct Fixture {
    test::TestDir dir;
    ui::Root root{ui::Theme::make(ui::Product::dub, ui::Mode::light)};
    Shell shell{root, {}, true};
    PostQueue posts;
    AppSettings settings;
    std::unique_ptr<DiscSource> source{make_demo_source(0)};

    /// Opens an image in the page and waits for the worker.
    void open(ExploreFilesPage& page, const std::filesystem::path& image) {
        page.open_image(image);
        page.wait_for_worker();
        posts.drain();
    }

    /// Waits for an extract.
    void finish(ExploreFilesPage& page) {
        page.wait_for_worker();
        posts.drain();
    }
};

/// Opens an ISO file, goes into a folder and back, and shows the rows.
TEST(ExploreFilesPage, OpensAnImageAndItsFolders) {
    Fixture f;
    ExploreFilesPage page(f.root, f.shell, f.posts.poster(), *f.source, f.settings);
    EXPECT_EQ(page.state(), ExploreFilesPage::State::empty);
    make_iso(f.dir.path() / "disc.iso");
    f.open(page, f.dir.path() / "disc.iso");
    ASSERT_EQ(page.state(), ExploreFilesPage::State::ready) << page.notice_text();
    ASSERT_TRUE(page.info().has_value());
    EXPECT_EQ(describe_browse(*page.info()), "ISO · session 1 of 1 · Joliet · EXPLORE");
    EXPECT_EQ(page.destination(), f.dir.path() / "disc");

    const auto& model = page.file_model();
    ASSERT_EQ(model.row_count(), 2U);
    EXPECT_EQ(model.cell(0, 0), "Music");
    EXPECT_EQ(model.cell(0, 3), "Folder");
    EXPECT_EQ(model.cell(1, 0), "readme.txt");
    EXPECT_EQ(model.cell(1, 1), "3 bytes");
    EXPECT_EQ(model.cell(1, 2), "2026-12-14 09:30");

    page.activate_row(0);
    EXPECT_EQ(page.folder(), "/Music");
    ASSERT_EQ(model.row_count(), 2U);
    EXPECT_EQ(model.cell(0, 0), "Album");
    page.activate_row(1);  // A file: nothing happens.
    EXPECT_EQ(page.folder(), "/Music");
    page.activate_row(0);
    EXPECT_EQ(page.folder(), "/Music/Album");
    EXPECT_EQ(model.cell(0, 1), "6.0 KB");
    page.go_up();
    page.go_up();
    EXPECT_EQ(page.folder(), "/");
}

/// Asks for the password of an encrypted DMG, refuses a wrong password, and opens the image with the right one.
TEST(ExploreFilesPage, UnlocksAnEncryptedDmg) {
    if (!fs::dmg_encryption_available()) {
        GTEST_SKIP() << "This build has no AES";
    }
    Fixture f;
    ExploreFilesPage page(f.root, f.shell, f.posts.poster(), *f.source, f.settings);
    make_iso(f.dir.path() / "disc.iso");
    ImageConvertSettings convert;
    convert.input = f.dir.path() / "disc.iso";
    convert.output = f.dir.path() / "secret.dmg";
    convert.format = ImageOutput::dmg;
    convert.output_password = "open sesame";
    auto written = convert_image(convert);
    ASSERT_TRUE(written.ok()) << written.error().message;
    ASSERT_TRUE(fs::image_needs_password(convert.output));

    f.open(page, convert.output);
    EXPECT_EQ(page.state(), ExploreFilesPage::State::empty);
    EXPECT_TRUE(page.asks_password());
    EXPECT_NE(page.notice_text().find("encrypted"), std::string::npos) << page.notice_text();

    page.unlock("wrong");
    f.finish(page);
    EXPECT_TRUE(page.asks_password());
    EXPECT_NE(page.notice_text().find("wrong"), std::string::npos) << page.notice_text();

    page.unlock("open sesame");
    f.finish(page);
    EXPECT_FALSE(page.asks_password());
    ASSERT_EQ(page.state(), ExploreFilesPage::State::ready) << page.notice_text();
    ASSERT_EQ(page.file_model().row_count(), 2U);
    EXPECT_EQ(page.file_model().cell(1, 0), "readme.txt");
}

/// Extracts the selected rows, then all files, and shows the result.
TEST(ExploreFilesPage, ExtractsSelectedAndAllFiles) {
    Fixture f;
    ExploreFilesPage page(f.root, f.shell, f.posts.poster(), *f.source, f.settings);
    make_iso(f.dir.path() / "disc.iso");
    f.open(page, f.dir.path() / "disc.iso");
    ASSERT_EQ(page.state(), ExploreFilesPage::State::ready);

    page.set_destination(f.dir.path() / "some");
    page.open_folder("/Music");
    page.select_rows({1});  // notes.txt
    page.start_extract_selected();
    EXPECT_EQ(page.state(), ExploreFilesPage::State::extracting);
    f.finish(page);
    ASSERT_EQ(page.state(), ExploreFilesPage::State::ready);
    ASSERT_TRUE(page.last_report().has_value()) << page.notice_text();
    EXPECT_EQ(page.last_report()->files, 1U);
    EXPECT_EQ(read_all(f.dir.path() / "some" / "notes.txt"), std::vector<u8>(5, 'n'));
    EXPECT_FALSE(std::filesystem::exists(f.dir.path() / "some" / "Album"));

    page.set_destination(f.dir.path() / "all");
    page.start_extract_all();
    f.finish(page);
    ASSERT_TRUE(page.last_report().has_value());
    EXPECT_EQ(page.last_report()->files, 3U);
    EXPECT_EQ(page.last_report()->bytes, 6008U);
    EXPECT_NE(page.notice_text().find("Extracted"), std::string::npos);
    EXPECT_EQ(read_all(f.dir.path() / "all" / "Music" / "Album" / "01 Intro.flac"), std::vector<u8>(6000, 'f'));
    EXPECT_EQ(read_all(f.dir.path() / "all" / "readme.txt"), std::vector<u8>(3, 'r'));
}

/// A file that is not a disc image shows an error, and the page stays empty.
TEST(ExploreFilesPage, ShowsAnErrorForABadImage) {
    Fixture f;
    ExploreFilesPage page(f.root, f.shell, f.posts.poster(), *f.source, f.settings);
    {
        std::ofstream blank(f.dir.path() / "blank.iso", std::ios::binary);
        const std::vector<char> zeros(2048 * 40, 0);
        blank.write(zeros.data(), static_cast<std::streamsize>(zeros.size()));
    }
    f.open(page, f.dir.path() / "blank.iso");
    EXPECT_EQ(page.state(), ExploreFilesPage::State::empty);
    EXPECT_NE(page.notice_text().find("Dub cannot read the file system"), std::string::npos);
    EXPECT_EQ(page.file_model().row_count(), 0U);
}

/// Sizes use bytes, then KB, MB and GB.
TEST(ExploreFilesPage, FormatsSizes) {
    EXPECT_EQ(format_size(0), "0 bytes");
    EXPECT_EQ(format_size(1), "1 byte");
    EXPECT_EQ(format_size(999), "999 bytes");
    EXPECT_EQ(format_size(70300), "70.3 KB");
    EXPECT_EQ(format_size(4200000000ULL), "4.2 GB");
}

/// Opens the disc in the demo drive: first blank, then with a data disc that the demo wrote.
TEST(ExploreFilesPage, OpensTheDiscInADrive) {
    Fixture f;
    f.settings.output_dir = f.dir.path() / "out";
    ExploreFilesPage page(f.root, f.shell, f.posts.poster(), *f.source, f.settings);
    EXPECT_EQ(page.selected_drive(), "Demo drive");
    page.open_disc(page.selected_drive());
    page.wait_for_worker();
    f.posts.drain();
    EXPECT_EQ(page.state(), ExploreFilesPage::State::empty);
    EXPECT_NE(page.notice_text().find("The disc has no data track"), std::string::npos) << page.notice_text();

    make_iso(f.dir.path() / "disc.iso");
    DataBurnSettings burn;
    auto burned = f.source->burn_data("Demo drive", f.dir.path() / "disc.iso", burn, {}, nullptr);
    ASSERT_TRUE(burned.ok()) << burned.error().message;
    page.open_disc("Demo drive");
    page.wait_for_worker();
    f.posts.drain();
    ASSERT_EQ(page.state(), ExploreFilesPage::State::ready) << page.notice_text();
    EXPECT_EQ(describe_browse(*page.info()), "Disc · session 1 of 1 · Joliet · EXPLORE");
    EXPECT_EQ(page.destination(), f.dir.path() / "out" / "EXPLORE");
    EXPECT_EQ(page.file_model().row_count(), 2U);
    page.start_extract_all();
    f.finish(page);
    ASSERT_TRUE(page.last_report().has_value());
    EXPECT_EQ(test::read_file(f.dir.path() / "out" / "EXPLORE" / "readme.txt").size(), 3U);
}

}  // namespace
}  // namespace dc::dub::app
