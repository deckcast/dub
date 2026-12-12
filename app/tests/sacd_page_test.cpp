// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/base/types.hpp>

#include <gtest/gtest.h>

#include <deque>
#include <filesystem>
#include <fstream>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

#include "app_settings.hpp"
#include "sacd_image.hpp"
#include "sacd_page.hpp"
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

/// Writes bytes to a file.
void write_file(const std::filesystem::path& file, const std::vector<u8>& bytes) {
    std::ofstream out(file, std::ios::binary);
    out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
}

/// Gives a stereo test image of two short tracks.
fs::test::SacdTestDisc two_tracks() {
    fs::test::SacdTestDisc d;
    d.tracks.push_back({80, "Signal Orange", "The DeckCast Band", "ZZDC02600001"});
    d.tracks.push_back({40, "Neon", "Vox", ""});
    return d;
}

/// The window parts that the page needs.
struct Fixture {
    test::TestDir dir;
    ui::Root root{ui::Theme::make(ui::Product::dub, ui::Mode::light)};
    Shell shell{root, {}, true};
    PostQueue posts;
    AppSettings settings;

    /// Opens an image in the page and waits for the read.
    void open(SacdPage& page, const std::filesystem::path& image) {
        page.open_image(image);
        page.wait_for_worker();
        posts.drain();
    }
};

/// Checks that the page reads an image, shows its tracks, and copies them to DSDIFF files.
TEST(SacdPage, ReadsAndCopiesAnImage) {
    Fixture f;
    f.settings.output_dir = f.dir.path() / "out";
    SacdPage page(f.root, f.shell, f.posts.poster(), f.settings);
    EXPECT_EQ(page.state(), SacdPage::State::empty);
    EXPECT_FALSE(page.can_copy());

    const auto image = f.dir.path() / "disc.iso";
    write_file(image, fs::test::build_sacd(two_tracks()));
    f.open(page, image);
    ASSERT_EQ(page.state(), SacdPage::State::ready) << page.notice_text();
    ASSERT_TRUE(page.disc().has_value());
    const auto& model = page.track_model();
    ASSERT_EQ(model.row_count(), 2U);
    EXPECT_EQ(model.cell(0, 1), "Signal Orange");
    EXPECT_EQ(model.cell(0, 3), "0:01");
    EXPECT_EQ(model.cell(1, 2), "Vox");

    page.choose_output(SacdOutput::dsdiff);
    EXPECT_EQ(f.settings.sacd_output, 1);
    ASSERT_TRUE(page.can_copy());
    page.start_copy();
    EXPECT_EQ(page.state(), SacdPage::State::copying);
    page.wait_for_worker();
    f.posts.drain();
    EXPECT_EQ(page.state(), SacdPage::State::ready);
    ASSERT_TRUE(page.last_report().has_value()) << page.notice_text();
    ASSERT_EQ(page.last_report()->tracks.size(), 2U);
    for (const auto& t : page.last_report()->tracks) {
        EXPECT_TRUE(std::filesystem::exists(t.output)) << t.output;
        EXPECT_EQ(t.output.extension(), ".dff");
    }
    EXPECT_EQ(model.cell(1, 5), "Copied");
    EXPECT_NE(page.notice_text().find("2 tracks copied"), std::string::npos) << page.notice_text();

    // A second copy without "Replace files" finds the files and fails.
    page.start_copy();
    page.wait_for_worker();
    f.posts.drain();
    EXPECT_FALSE(page.last_report().has_value());
    EXPECT_NE(page.notice_text().find("The copy failed"), std::string::npos) << page.notice_text();
}

/// Checks that a DST area copies to each format (frames that are not real DST count as bad frames), and that a
/// file that is not SACD gives a notice.
TEST(SacdPage, DstAreaAndBadImage) {
    Fixture f;
    f.settings.output_dir = f.dir.path() / "out";
    SacdPage page(f.root, f.shell, f.posts.poster(), f.settings);

    auto d = two_tracks();
    d.dst = true;
    for (u32 i = 0; i < 120; ++i) {
        d.dst_frames.push_back(std::vector<u8>(100 + i, static_cast<u8>(0x80U | i)));
    }
    const auto image = f.dir.path() / "dst.iso";
    write_file(image, fs::test::build_sacd(d));
    f.open(page, image);
    ASSERT_EQ(page.state(), SacdPage::State::ready) << page.notice_text();
    page.choose_output(SacdOutput::dsf);
    ASSERT_TRUE(page.can_copy());
    page.start_copy();
    page.wait_for_worker();
    f.posts.drain();
    ASSERT_TRUE(page.last_report().has_value()) << page.notice_text();
    EXPECT_EQ(page.track_model().cell(0, 5), "Copied, 80 bad DST frames");
    EXPECT_NE(page.notice_text().find("did not decode"), std::string::npos) << page.notice_text();
    page.choose_output(SacdOutput::dsdiff);
    EXPECT_TRUE(page.can_copy());

    const auto bad = f.dir.path() / "bad.iso";
    write_file(bad, std::vector<u8>(600 * 2048, 0));
    f.open(page, bad);
    EXPECT_EQ(page.state(), SacdPage::State::empty);
    EXPECT_FALSE(page.disc().has_value());
    EXPECT_NE(page.notice_text().find("not an SACD image"), std::string::npos) << page.notice_text();
}

/// Checks the area text and the time format.
TEST(SacdPage, DescribesTheArea) {
    EXPECT_EQ(format_sacd_time(0), "0:00");
    EXPECT_EQ(format_sacd_time(75 * 61 + 10), "1:01");
    fs::SacdArea a;
    a.channels = 6;
    a.multichannel = true;
    a.format = fs::SacdFrameFormat::dst;
    a.play_frames = 75 * 600;
    a.tracks.resize(3);
    EXPECT_EQ(describe_sacd_area(a), "Multi-channel: 6 channels, DST, 3 tracks, 10:00");
}

}  // namespace
}  // namespace dc::dub::app
