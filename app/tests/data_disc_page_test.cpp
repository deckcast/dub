// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/base/types.hpp>
#include <deckcast/dub/data_build.hpp>

#include <gtest/gtest.h>

#include <deque>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "app_settings.hpp"
#include "data_disc_page.hpp"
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

/// Writes a file of n bytes.
void write_file(const std::filesystem::path& file, usize n) {
    std::filesystem::create_directories(file.parent_path());
    std::ofstream out(file, std::ios::binary);
    for (usize i = 0; i < n; ++i) {
        out.put(static_cast<char>(i * 3));
    }
}

/// The window parts that the page needs.
struct Fixture {
    test::TestDir dir;
    ui::Root root{ui::Theme::make(ui::Product::dub, ui::Mode::light)};
    Shell shell{root, {}, true};
    PostQueue posts;
    AppSettings settings;

    /// Makes the output folder.
    Fixture() {
        settings.output_dir = dir.path() / "out";
        std::filesystem::create_directories(settings.output_dir);
    }

    /// Waits for the worker and runs its results.
    void finish(DataDiscPage& page) {
        page.wait_for_worker();
        posts.drain();
        page.wait_for_worker();
        posts.drain();
    }
};

/// Measures files and folders, and writes sizes as text.
TEST(DataDiscPage, MeasuresItems) {
    test::TestDir dir;
    write_file(dir.path() / "Trip" / "a.txt", 1500);
    write_file(dir.path() / "Trip" / "Sub" / "b.bin", 2500);
    const DataItem folder = measure_data_item(dir.path() / "Trip");
    EXPECT_TRUE(folder.folder);
    EXPECT_EQ(folder.files, 2U);
    EXPECT_EQ(folder.bytes, 4000U);
    const DataItem file = measure_data_item(dir.path() / "Trip" / "a.txt");
    EXPECT_FALSE(file.folder);
    EXPECT_EQ(file.bytes, 1500U);
    EXPECT_FALSE(measure_data_item(dir.path() / "missing").error.empty());
    EXPECT_EQ(data_size_text(999), "999 B");
    EXPECT_EQ(data_size_text(1500), "2 KB");
    EXPECT_EQ(data_size_text(4'700'000), "4.7 MB");
    EXPECT_EQ(data_size_text(4'700'000'000), "4.70 GB");
}

/// Adds a folder, shows the planned space, builds the image and gives it to the burn action.
TEST(DataDiscPage, BuildsAnImage) {
    Fixture f;
    write_file(f.dir.path() / "Trip" / "a.txt", 1500);
    write_file(f.dir.path() / "Trip" / "Sub" / "b.bin", 2500);
    DataDiscPage page(f.root, f.shell, f.posts.poster(), f.settings);
    EXPECT_FALSE(page.can_build());
    EXPECT_EQ(page.space_text(), "Empty");

    page.add_items({f.dir.path() / "Trip"});
    f.finish(page);
    ASSERT_EQ(page.items().size(), 1U) << page.notice_text();
    EXPECT_EQ(page.item_model().cell(0, 1), "Trip");
    EXPECT_EQ(page.item_model().cell(0, 2), "Folder, 2 files");
    ASSERT_TRUE(page.plan().has_value()) << page.notice_text();
    EXPECT_EQ(page.plan()->label, "Trip");
    EXPECT_TRUE(page.fits());
    EXPECT_NE(page.space_text().find(" free"), std::string::npos) << page.space_text();
    ASSERT_TRUE(page.can_build());

    // The same folder again adds nothing.
    page.add_items({f.dir.path() / "Trip"});
    f.finish(page);
    EXPECT_EQ(page.items().size(), 1U);
    EXPECT_NE(page.notice_text().find("No new files"), std::string::npos) << page.notice_text();

    // "Add session..." gives the settings without UDF, with the image in the temporary folder.
    std::optional<DataBuildSettings> session;
    page.set_session_action([&session](DataBuildSettings build) { session = std::move(build); });
    page.set_file_systems(2);
    f.finish(page);
    page.start_session();
    ASSERT_TRUE(session.has_value());
    EXPECT_EQ(session->systems, FileSystems::iso9660_joliet);
    EXPECT_EQ(session->sources.size(), 1U);
    EXPECT_EQ(session->output.filename(), "deckcast-dub-session.iso");
    page.set_file_systems(3);
    f.finish(page);

    // UDF alone plans an image of another size.
    const u64 bridge = page.plan()->sectors;
    page.set_file_systems(4);
    f.finish(page);
    ASSERT_TRUE(page.plan().has_value());
    EXPECT_NE(page.plan()->sectors, bridge);
    session.reset();
    page.start_session();
    EXPECT_FALSE(session.has_value());
    EXPECT_NE(page.notice_text().find("needs ISO 9660"), std::string::npos) << page.notice_text();
    page.set_file_systems(3);
    f.finish(page);

    std::filesystem::path burned;
    page.set_burn_action([&](const std::filesystem::path& image) { burned = image; });
    page.set_label("TRIP_2026");
    page.start_build(true);
    f.finish(page);
    ASSERT_TRUE(page.last_report().has_value()) << page.notice_text();
    EXPECT_EQ(page.last_report()->image, f.settings.output_dir / "TRIP_2026.iso");
    EXPECT_EQ(burned, page.last_report()->image);
    EXPECT_EQ(std::filesystem::file_size(burned), page.last_report()->sectors * 2048);
    EXPECT_EQ(page.last_report()->sectors, page.plan()->sectors);

    // The image exists now: a second build fails and tells why.
    page.start_build(false);
    f.finish(page);
    EXPECT_NE(page.notice_text().find("could not be built"), std::string::npos) << page.notice_text();
}

/// Builds a bootable image with header fields: the boot record and the publisher are in the image.
TEST(DataDiscPage, HeaderAndBoot) {
    Fixture f;
    write_file(f.dir.path() / "Disc" / "a.txt", 100);
    write_file(f.dir.path() / "boot" / "loader.bin", 2048);
    write_file(f.dir.path() / "boot" / "efi.img", 4096);
    DataDiscPage page(f.root, f.shell, f.posts.poster(), f.settings);
    page.add_items({f.dir.path() / "Disc"});
    f.finish(page);
    ASSERT_TRUE(page.plan().has_value()) << page.notice_text();
    const u64 plain = page.plan()->sectors;

    // The dialogs open with the fields of the page.
    page.edit_header();
    page.edit_boot();

    HeaderFields header;
    header.publisher = "DECKCAST";
    page.set_header(header);
    f.finish(page);
    EXPECT_EQ(page.header().publisher, "DECKCAST");
    DataBootSettings boot;
    boot.bios = f.dir.path() / "boot" / "loader.bin";
    boot.efi = f.dir.path() / "boot" / "efi.img";
    boot.hybrid = true;
    page.set_boot(boot);
    f.finish(page);
    ASSERT_TRUE(page.plan().has_value()) << page.notice_text();
    EXPECT_GT(page.plan()->sectors, plain);

    page.start_build(false);
    f.finish(page);
    ASSERT_TRUE(page.last_report().has_value()) << page.notice_text();
    std::ifstream in(page.last_report()->image, std::ios::binary);
    const std::vector<char> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    ASSERT_GT(bytes.size(), 18U * 2048);
    EXPECT_EQ(std::string(bytes.data() + 17 * 2048 + 7, 23), "EL TORITO SPECIFICATION");
    EXPECT_EQ(static_cast<u8>(bytes[510]), 0x55);  // The hybrid partition table.
    EXPECT_EQ(std::string(bytes.data() + 16 * 2048 + 318, 8), "DECKCAST");

    // A missing boot image stops the plan and tells why.
    boot.efi = f.dir.path() / "boot" / "missing.img";
    page.set_boot(boot);
    f.finish(page);
    EXPECT_FALSE(page.plan().has_value());
    EXPECT_FALSE(page.can_build());
    EXPECT_NE(page.notice_text().find("cannot be built"), std::string::npos) << page.notice_text();
}

/// Keeps an item that does not read out of the plan until it is removed, and clears the list.
TEST(DataDiscPage, UnreadItemsAndClear) {
    Fixture f;
    write_file(f.dir.path() / "big.bin", 1000);
    DataDiscPage page(f.root, f.shell, f.posts.poster(), f.settings);
    page.add_items({f.dir.path() / "big.bin", f.dir.path() / "missing.bin"});
    f.finish(page);
    ASSERT_EQ(page.items().size(), 2U);
    EXPECT_FALSE(page.can_build());
    EXPECT_NE(page.notice_text().find("could not be read"), std::string::npos) << page.notice_text();
    page.select(1);
    page.remove_selected();
    f.finish(page);
    ASSERT_EQ(page.items().size(), 1U);
    ASSERT_TRUE(page.plan().has_value()) << page.notice_text();
    EXPECT_TRUE(page.fits());
    page.clear();
    f.finish(page);
    EXPECT_FALSE(page.plan().has_value());
    EXPECT_EQ(page.space_text(), "Empty");
}

/// Writes an MP3 file of MPEG-1 Layer III frames that change between 128 and 192 kbit/s: a VBR file.
void write_vbr_mp3(const std::filesystem::path& file) {
    std::filesystem::create_directories(file.parent_path());
    std::vector<u8> bytes;
    for (int i = 0; i < 6; ++i) {
        const bool high = i % 2 == 1;
        const usize at = bytes.size();
        bytes.resize(at + (high ? 626 : 417), 0x55);
        bytes[at] = 0xFF;
        bytes[at + 1] = 0xFB;
        bytes[at + 2] = high ? 0xB0 : 0x90;
        bytes[at + 3] = 0x40;
    }
    std::ofstream out(file, std::ios::binary);
    out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
}

/// Turns the MP3 disc preset on: the plan has the check and the page shows the VBR file as a warning, the file
/// systems are ISO 9660 and Joliet, and "Add session..." is off. Off again removes the warning.
TEST(DataDiscPage, Mp3Disc) {
    Fixture f;
    write_vbr_mp3(f.dir.path() / "Music" / "Song.mp3");
    DataDiscPage page(f.root, f.shell, f.posts.poster(), f.settings);
    page.set_mp3(true);
    f.finish(page);
    EXPECT_TRUE(page.mp3());
    EXPECT_TRUE(f.settings.data_mp3);

    page.add_items({f.dir.path() / "Music"});
    f.finish(page);
    ASSERT_TRUE(page.plan().has_value()) << page.notice_text();
    ASSERT_TRUE(page.plan()->mp3.has_value());
    EXPECT_EQ(page.plan()->mp3->vbr_files, 1U);
    EXPECT_NE(page.notice_text().find("variable bit rate"), std::string::npos) << page.notice_text();
    EXPECT_NE(page.notice_text().find("/01 - Song.mp3"), std::string::npos) << page.notice_text();

    page.set_mp3(false);
    f.finish(page);
    ASSERT_TRUE(page.plan().has_value());
    EXPECT_FALSE(page.plan()->mp3.has_value());
    EXPECT_EQ(page.notice_text().find("variable bit rate"), std::string::npos) << page.notice_text();
}

}  // namespace
}  // namespace dc::dub::app
