// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/base/types.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <string>

#include "app_settings.hpp"
#include "capture_page.hpp"
#include "capture_set.hpp"
#include "post_queue.hpp"
#include "raw_capture_set.hpp"
#include "shell.hpp"

namespace dc::dub::app {
namespace {

using test::PostQueue;

/// The window parts that the page needs.
struct Fixture {
    analog::test::ScratchFolder dir;
    ui::Root root{ui::Theme::make(ui::Product::dub, ui::Mode::light)};
    Shell shell{root, {}, true};
    PostQueue posts;
    AppSettings settings;

    /// Waits until the worker has nothing more to do.
    void settle(CapturePage& page) {
        do {
            page.wait_for_worker();
        } while (posts.drain());
    }
};

/// The page opens a capture and shows its facts, its chapters and its frames.
TEST(CapturePage, ShowsACapture) {
    Fixture f;
    CapturePage page(f.root, f.shell, f.posts.poster(), f.settings);
    EXPECT_EQ(page.state(), CapturePage::State::empty);
    EXPECT_FALSE(page.can_export());
    page.show_frame(3);  // Nothing is open.
    page.open_capture(test::write_capture(f.dir));
    EXPECT_EQ(page.state(), CapturePage::State::reading);
    f.settle(page);
    ASSERT_EQ(page.state(), CapturePage::State::ready) << page.notice_text();
    EXPECT_EQ(page.notice_text(), "");
    EXPECT_EQ(page.fact_model().cell(1, 1), "PAL");
    EXPECT_EQ(page.shown_frame(), 0U);
    ASSERT_NE(page.picture(), nullptr);
    EXPECT_EQ(page.picture()->height, 576);
    EXPECT_NE(page.frame_text().find("Frame 1 of 12, 0:00:00"), std::string::npos) << page.frame_text();
    EXPECT_NE(page.frame_text().find("Picture 101, chapter 1"), std::string::npos) << page.frame_text();

    // Only the last of the frames that the user asked for must show.
    page.show_frame(2);
    page.show_frame(7);
    page.show_frame(50);
    f.settle(page);
    EXPECT_EQ(page.shown_frame(), test::kCaptureFrames - 1);

    ASSERT_EQ(page.chapters().size(), 2U);
    page.show_chapter(1);
    f.settle(page);
    EXPECT_EQ(page.shown_frame(), test::kSecondChapter);
    EXPECT_NE(page.frame_text().find("chapter 2"), std::string::npos) << page.frame_text();
}

/// The page writes a video of a range and the frame on the screen, and does not replace a file.
TEST(CapturePage, Exports) {
    Fixture f;
    f.settings.output_dir = f.dir / "out";
    CapturePage page(f.root, f.shell, f.posts.poster(), f.settings);
    page.open_capture(test::write_capture(f.dir));
    f.settle(page);
    // No digital track: the video, the frame and one sound, each in two formats.
    ASSERT_EQ(page.choices().size(), 6U);

    page.set_range(5, 2);
    page.start_export();
    EXPECT_EQ(page.state(), CapturePage::State::ready);
    EXPECT_NE(page.notice_text().find("The frames are not correct"), std::string::npos);

    page.set_range(3, 6);
    page.start_export();
    EXPECT_EQ(page.state(), CapturePage::State::exporting);
    f.settle(page);
    EXPECT_EQ(page.state(), CapturePage::State::ready);
    EXPECT_EQ(page.exported().filename(), "disc.mkv");
    EXPECT_TRUE(std::filesystem::exists(page.exported()));
    EXPECT_NE(page.notice_text().find("4 frames, 1 sound track"), std::string::npos) << page.notice_text();

    page.start_export();
    f.settle(page);
    EXPECT_NE(page.notice_text().find("The export failed"), std::string::npos) << page.notice_text();
    EXPECT_TRUE(page.exported().empty());
    page.set_overwrite(true);
    page.start_export();
    f.settle(page);
    EXPECT_FALSE(page.exported().empty());

    const auto& choices = page.choices();
    const auto png = std::find_if(choices.begin(), choices.end(), [](const auto& c) { return c.extension == ".png"; });
    ASSERT_NE(png, choices.end());
    page.choose_export(static_cast<usize>(png - choices.begin()));
    page.show_frame(4);
    page.start_export();  // The worker can be busy with the frame.
    f.settle(page);
    EXPECT_EQ(page.exported().filename(), "disc-000005.png") << page.notice_text();
    EXPECT_EQ(page.shown_frame(), 4U);
}

/// A cancelled export leaves no file.
TEST(CapturePage, CancelsAnExport) {
    Fixture f;
    f.settings.output_dir = f.dir / "out";
    CapturePage page(f.root, f.shell, f.posts.poster(), f.settings);
    page.open_capture(test::write_capture(f.dir));
    f.settle(page);
    page.start_export();
    page.cancel();
    f.settle(page);
    EXPECT_EQ(page.state(), CapturePage::State::ready);
    // A fast computer can finish the export before the cancel.
    if (page.exported().empty()) {
        EXPECT_NE(page.notice_text().find("cancelled"), std::string::npos) << page.notice_text();
        EXPECT_FALSE(std::filesystem::exists(f.dir / "out/disc.mkv"));
    }
}

/// A file that is not a capture gives a notice, and the page is empty again.
TEST(CapturePage, RefusesOtherFiles) {
    Fixture f;
    CapturePage page(f.root, f.shell, f.posts.poster(), f.settings);
    page.open_capture(test::write_capture(f.dir));
    f.settle(page);
    const auto bad = f.dir / "bad.tbc";
    std::ofstream(bad) << "no metadata";
    page.open_capture(bad);
    f.settle(page);
    EXPECT_EQ(page.state(), CapturePage::State::empty);
    EXPECT_EQ(page.capture(), nullptr);
    EXPECT_EQ(page.picture(), nullptr);
    EXPECT_EQ(page.fact_model().row_count(), 0U);
    EXPECT_NE(page.notice_text().find("could not be opened"), std::string::npos) << page.notice_text();
}

/// The page decodes a raw capture, then shows the result.
TEST(CapturePage, DecodesARawCapture) {
    Fixture f;
    CapturePage page(f.root, f.shell, f.posts.poster(), f.settings);
    page.open_capture(test::write_raw_capture(f.dir));
    f.settle(page);
    ASSERT_EQ(page.state(), CapturePage::State::raw) << page.notice_text();
    ASSERT_TRUE(page.raw_capture().has_value());
    EXPECT_EQ(page.fact_model().cell(1, 1), "PAL");
    EXPECT_TRUE(page.can_export());
    f.settings.output_dir.clear();
    page.start_export();
    EXPECT_NE(page.notice_text().find("Choose an output folder"), std::string::npos) << page.notice_text();
    page.set_output_folder(f.dir / "out");
    page.set_range(5, 2);
    page.start_export();
    EXPECT_NE(page.notice_text().find("The times are not correct"), std::string::npos) << page.notice_text();

    page.set_range(0, 0);  // Empty fields decode all.
    page.start_export();
    EXPECT_EQ(page.state(), CapturePage::State::decoding);
    EXPECT_FALSE(page.can_export());
    f.settle(page);
    ASSERT_EQ(page.state(), CapturePage::State::ready) << page.notice_text();
    EXPECT_FALSE(page.raw_capture().has_value());
    EXPECT_NE(page.notice_text().find("The decode is complete"), std::string::npos) << page.notice_text();
    EXPECT_EQ(page.exported(), f.dir / "out/raw.tbc");
    EXPECT_NE(page.picture(), nullptr);
    EXPECT_NE(page.frame_text().find("Picture 12345"), std::string::npos) << page.frame_text();

    // The set exists now, so a second decode fails and the raw capture stays open.
    page.open_capture(f.dir / "raw.s16");
    f.settle(page);
    page.start_export();
    f.settle(page);
    EXPECT_EQ(page.state(), CapturePage::State::raw);
    EXPECT_NE(page.notice_text().find("The decode failed"), std::string::npos) << page.notice_text();
}

/// The page tells that it cannot decode a raw capture without a known signal.
TEST(CapturePage, RefusesARawCaptureWithoutASignal) {
    Fixture f;
    CapturePage page(f.root, f.shell, f.posts.poster(), f.settings);
    page.open_capture(test::write_empty_raw_capture(f.dir));
    f.settle(page);
    EXPECT_EQ(page.state(), CapturePage::State::raw);
    EXPECT_FALSE(page.can_export());
    EXPECT_NE(page.notice_text().find("does not know the signal"), std::string::npos) << page.notice_text();
    page.start_export();
    EXPECT_EQ(page.state(), CapturePage::State::raw);
}

}  // namespace
}  // namespace dc::dub::app
