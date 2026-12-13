// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <gtest/gtest.h>

#include <deque>
#include <filesystem>
#include <fstream>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

#include "app_settings.hpp"
#include "checksum_page.hpp"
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

/// The window parts that the page needs.
struct Fixture {
    test::TestDir dir;
    ui::Root root{ui::Theme::make(ui::Product::dub, ui::Mode::light)};
    Shell shell{root, {}, true};
    PostQueue posts;
    AppSettings settings;

    /// Waits for the worker and runs its results.
    void settle(ChecksumPage& page) {
        page.wait_for_worker();
        posts.drain();
    }
};

/// Writes a text file.
void write(const std::filesystem::path& file, const std::string& text) {
    std::filesystem::create_directories(file.parent_path());
    std::ofstream(file, std::ios::binary) << text;
}

/// Lists a folder, writes its checksum files, then checks them and finds a changed file.
TEST(ChecksumPage, WritesAndChecksAFolder) {
    Fixture f;
    ChecksumPage page(f.root, f.shell, f.posts.poster(), f.settings);
    EXPECT_FALSE(page.can_start());
    const auto album = f.dir.path() / "album";
    write(album / "a.wav", "abc");
    write(album / "sub" / "b.wav", "bb");

    page.add_items({album});
    EXPECT_EQ(page.state(), ChecksumPage::State::listing);
    f.settle(page);
    EXPECT_EQ(page.mode(), ChecksumPage::Mode::create);
    ASSERT_TRUE(page.plan().has_value()) << page.notice_text();
    EXPECT_EQ(page.file_model().row_count(), 2U);
    EXPECT_EQ(page.file_model().cell(1, 1), "sub/b.wav");

    ChecksumKinds kinds;
    kinds.set(ChecksumKind::md5);
    kinds.set(ChecksumKind::crc32);
    page.set_kinds(kinds);
    EXPECT_EQ(f.settings.checksum_kinds, kinds.mask);
    ASSERT_TRUE(page.can_start());
    page.start();
    f.settle(page);
    ASSERT_TRUE(page.last_run().has_value()) << page.notice_text();
    EXPECT_EQ(page.last_run()->written.size(), 2U);
    EXPECT_TRUE(std::filesystem::exists(album / "album.md5"));
    EXPECT_TRUE(std::filesystem::exists(album / "album.sfv"));
    EXPECT_EQ(page.file_model().cell(0, 3), "Done");
    EXPECT_EQ(page.file_model().cell(0, 4), "CRC-32 352441c2");
    EXPECT_NE(page.notice_text().find("2 checksum files for 2 files"), std::string::npos) << page.notice_text();

    // A checksum file in a new list selects the check mode.
    page.clear();
    page.add_items({album / "album.md5"});
    EXPECT_EQ(page.mode(), ChecksumPage::Mode::check);
    EXPECT_EQ(page.file_model().row_count(), 2U);
    page.start();
    f.settle(page);
    ASSERT_EQ(page.last_checks().size(), 1U);
    EXPECT_TRUE(page.last_checks()[0].all_ok());
    EXPECT_EQ(page.file_model().cell(0, 3), "OK");
    EXPECT_NE(page.notice_text().find("All 2 files match"), std::string::npos) << page.notice_text();

    write(album / "a.wav", "abd");
    page.start();
    f.settle(page);
    EXPECT_EQ(page.file_model().cell(0, 3), "FAILED");
    EXPECT_NE(page.notice_text().find("1 of 2 files do not match"), std::string::npos) << page.notice_text();

    // A file that is not a checksum file selects the create mode again.
    page.add_items({album / "a.wav"});
    f.settle(page);
    EXPECT_EQ(page.mode(), ChecksumPage::Mode::create);
    EXPECT_EQ(page.items().size(), 1U);
}

/// Shows the error of an item that does not exist, and writes a group of files to a chosen path.
TEST(ChecksumPage, GroupAndErrors) {
    Fixture f;
    ChecksumPage page(f.root, f.shell, f.posts.poster(), f.settings);
    page.add_items({f.dir.path() / "nope.iso"});
    f.settle(page);
    EXPECT_FALSE(page.plan().has_value());
    EXPECT_NE(page.notice_text().find("Cannot list the files"), std::string::npos) << page.notice_text();
    page.clear();

    write(f.dir.path() / "one.bin", "1");
    write(f.dir.path() / "two.bin", "2");
    page.add_items({f.dir.path() / "one.bin", f.dir.path() / "two.bin"});
    f.settle(page);
    page.set_output(f.dir.path() / "mine");
    f.settle(page);
    ChecksumKinds kinds;
    kinds.set(ChecksumKind::sha256);
    page.set_kinds(kinds);
    page.start();
    f.settle(page);
    ASSERT_TRUE(page.last_run().has_value()) << page.notice_text();
    EXPECT_TRUE(std::filesystem::exists(f.dir.path() / "mine.sha256"));

    page.set_kinds(ChecksumKinds{});
    EXPECT_FALSE(page.can_start());
}

}  // namespace
}  // namespace dc::dub::app
