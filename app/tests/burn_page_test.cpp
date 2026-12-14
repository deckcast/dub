// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/base/types.hpp>
#include <deckcast/formats/wav.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <deque>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "app_settings.hpp"
#include "burn_page.hpp"
#include "disc_source.hpp"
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

/// Writes a 16-bit WAV file of CD audio with a number of seconds of a ramp.
void write_wav(const std::filesystem::path& file, int seconds) {
    formats::PcmAudio audio;
    audio.sample_rate = 44100;
    audio.channels = 2;
    audio.samples.resize(static_cast<usize>(seconds) * 44100 * 2);
    for (usize i = 0; i < audio.samples.size(); ++i) {
        audio.samples[i] = static_cast<f32>(static_cast<int>(i % 2000) - 1000) / 32768.0F;
    }
    ASSERT_TRUE(formats::write_wav(file, audio, formats::SampleFormat::int16).ok());
}

/// The window parts that the page needs, with the demo drive.
struct Fixture {
    test::TestDir dir;
    ui::Root root{ui::Theme::make(ui::Product::dub, ui::Mode::light)};
    Shell shell{root, {}, true};
    PostQueue posts;
    AppSettings settings;
    std::unique_ptr<DiscSource> source{make_demo_source(0)};

    /// Writes a CUE sheet of two tracks of 5 s with text, and gives its path.
    std::filesystem::path album() {
        write_wav(dir.path() / "album.wav", 10);
        const auto cue = dir.path() / "album.cue";
        std::ofstream(cue) << "PERFORMER \"The Band\"\nTITLE \"An Album\"\nFILE album.wav WAVE\n"
                              "TRACK 01 AUDIO\nTITLE \"One\"\nINDEX 01 00:00:00\n"
                              "TRACK 02 AUDIO\nTITLE \"Two\"\nISRC GBAYE9900002\nINDEX 01 00:05:00\n";
        return cue;
    }

    /// Runs the worker job and the posted functions.
    void settle(BurnPage& page) {
        page.wait_for_worker();
        posts.drain();
    }
};

/// Checks the speed list: the fastest, then multiples of 176 kB/s.
TEST(BurnPage, SpeedList) {
    EXPECT_EQ(burn_speed_kbps(0), 0xFFFF);
    EXPECT_EQ(burn_speed_kbps(1), 4 * 176);
    EXPECT_EQ(burn_speed_kbps(static_cast<int>(kBurnSpeeds.size())), 48 * 176);
    EXPECT_EQ(burn_speed_kbps(99), 0xFFFF);
}

/// Opens a sheet, shows its tracks, and writes two copies with a wait for the second disc.
TEST(BurnPage, OpensSheetAndWritesCopies) {
    Fixture f;
    BurnPage page(f.root, f.shell, f.posts.poster(), *f.source, f.settings);
    EXPECT_FALSE(page.can_burn());
    page.open_cue(f.album());
    EXPECT_EQ(page.state(), BurnPage::State::reading);
    f.settle(page);
    ASSERT_TRUE(page.plan().has_value()) << page.notice_text();
    EXPECT_EQ(page.track_model().row_count(), 2U);
    EXPECT_EQ(page.track_model().cell(1, 1), "Two");
    EXPECT_EQ(page.track_model().cell(1, 5), "GBAYE9900002");
    EXPECT_TRUE(page.can_burn());

    page.set_copies(2);
    page.start_burn();
    EXPECT_EQ(page.state(), BurnPage::State::writing);
    f.settle(page);
    EXPECT_EQ(page.state(), BurnPage::State::waiting);
    EXPECT_EQ(page.copies_written(), 1);
    EXPECT_NE(page.notice_text().find("Copy 1 of 2"), std::string::npos) << page.notice_text();
    page.next_copy();
    f.settle(page);
    EXPECT_EQ(page.state(), BurnPage::State::idle);
    EXPECT_EQ(page.copies_written(), 2);
    EXPECT_NE(page.notice_text().find("Wrote 2 discs"), std::string::npos) << page.notice_text();

    // Cancel during the wait stops the copies.
    page.set_test_write(true);
    page.start_burn();
    f.settle(page);
    EXPECT_EQ(page.state(), BurnPage::State::waiting);
    page.cancel();
    EXPECT_EQ(page.state(), BurnPage::State::idle);
    EXPECT_NE(page.notice_text().find("1 of 2"), std::string::npos) << page.notice_text();
}

/// Checks the disc state before and after a write, and the erasure of the demo CD-RW.
TEST(BurnPage, DiscStateAndErase) {
    Fixture f;
    BurnPage page(f.root, f.shell, f.posts.poster(), *f.source, f.settings);
    page.check_disc();
    EXPECT_EQ(page.state(), BurnPage::State::checking);
    f.settle(page);
    EXPECT_EQ(page.state(), BurnPage::State::idle);
    EXPECT_EQ(page.media_text().rfind("Blank CD-RW: ", 0), 0U) << page.media_text();

    page.open_cue(f.album());
    f.settle(page);
    page.start_burn();
    f.settle(page);  // The write; then the page reads the disc state again.
    f.settle(page);
    EXPECT_EQ(page.state(), BurnPage::State::idle);
    EXPECT_EQ(page.media_text(), "Closed CD-RW: 1 session, 2 tracks, 0:10.00 used. Erase it to write again");

    page.erase(false);
    EXPECT_EQ(page.state(), BurnPage::State::erasing);
    f.settle(page);
    EXPECT_EQ(page.state(), BurnPage::State::idle);
    EXPECT_NE(page.notice_text().find("The disc is blank"), std::string::npos) << page.notice_text();
    EXPECT_EQ(page.media_text().rfind("Blank CD-RW: ", 0), 0U) << page.media_text();
}

/// Shows the error of a sheet that Dub cannot write, and keeps no plan.
TEST(BurnPage, BadSheet) {
    Fixture f;
    BurnPage page(f.root, f.shell, f.posts.poster(), *f.source, f.settings);
    const auto cue = f.dir.path() / "bad.cue";
    std::ofstream(cue) << "FILE missing.wav WAVE\nTRACK 01 AUDIO\nINDEX 01 00:00:00\n";
    page.open_cue(cue);
    f.settle(page);
    EXPECT_FALSE(page.plan().has_value());
    EXPECT_FALSE(page.can_burn());
    EXPECT_NE(page.notice_text().find("cannot write"), std::string::npos) << page.notice_text();
}

/// Writes a disc with Verify on, then verifies it again with the Verify disc button.
TEST(BurnPage, VerifiesDisc) {
    Fixture f;
    BurnPage page(f.root, f.shell, f.posts.poster(), *f.source, f.settings);
    page.open_cue(f.album());
    f.settle(page);
    ASSERT_TRUE(page.plan().has_value()) << page.notice_text();

    // The demo disc has no audio before a write with verify.
    page.verify_disc();
    EXPECT_EQ(page.state(), BurnPage::State::verifying);
    f.settle(page);
    EXPECT_NE(page.notice_text().find("could not be verified"), std::string::npos) << page.notice_text();

    page.set_verify(true);
    EXPECT_TRUE(f.settings.burn_verify);
    page.start_burn();
    f.settle(page);
    EXPECT_EQ(page.state(), BurnPage::State::idle);
    EXPECT_NE(page.notice_text().find("The verify found no difference"), std::string::npos) << page.notice_text();
    ASSERT_FALSE(page.verify_lines().empty());
    EXPECT_EQ(page.verify_lines().front(), "Verify: the disc is the same as the image");

    page.verify_disc();
    f.settle(page);
    EXPECT_NE(page.notice_text().find("The disc is the same as the image"), std::string::npos) << page.notice_text();
}

/// Opens a data image, writes it with Verify and Leave the disc open on, and refuses a bad size.
TEST(BurnPage, WritesDataImage) {
    Fixture f;
    BurnPage page(f.root, f.shell, f.posts.poster(), *f.source, f.settings);
    const auto image = f.dir.path() / "backup.iso";
    {
        std::ofstream out(image, std::ios::binary);
        const std::string sector(2048, 'd');
        for (int i = 0; i < 40; ++i) {
            out << sector;
        }
    }
    page.open_cue(image);
    f.settle(page);
    ASSERT_TRUE(page.data_image().has_value()) << page.notice_text();
    EXPECT_FALSE(page.plan().has_value());
    EXPECT_EQ(page.data_image()->sectors, 40);
    EXPECT_TRUE(page.can_burn());

    page.set_verify(true);
    page.set_keep_open(true);
    page.start_burn();
    EXPECT_EQ(page.state(), BurnPage::State::writing);
    f.settle(page);
    f.settle(page);
    EXPECT_EQ(page.state(), BurnPage::State::idle);
    EXPECT_EQ(page.copies_written(), 1);
    EXPECT_NE(page.notice_text().find("DVD+R"), std::string::npos) << page.notice_text();
    EXPECT_NE(page.notice_text().find("appendable"), std::string::npos) << page.notice_text();
    EXPECT_NE(page.notice_text().find("The verify found no difference"), std::string::npos) << page.notice_text();
    ASSERT_FALSE(page.verify_lines().empty());
    EXPECT_EQ(page.verify_lines().front().rfind("Verify: the disc is the same as the image", 0), 0U);

    // Half of the data on each layer makes the demo disc a DVD+R DL.
    page.set_keep_open(false);
    page.set_layer_break_half(true);
    page.start_burn();
    f.settle(page);
    f.settle(page);
    EXPECT_EQ(page.state(), BurnPage::State::idle);
    EXPECT_NE(page.notice_text().find("DVD+R DL"), std::string::npos) << page.notice_text();

    // A file that is not whole 2048-byte sectors is refused.
    const auto bad = f.dir.path() / "bad.iso";
    std::ofstream(bad, std::ios::binary) << "short";
    page.open_cue(bad);
    f.settle(page);
    EXPECT_FALSE(page.data_image().has_value());
    EXPECT_FALSE(page.can_burn());
    EXPECT_NE(page.notice_text().find("cannot write"), std::string::npos) << page.notice_text();
}

/// Opens a two-session CUE sheet with data tracks as a disc image, shows its tracks and writes it with Verify.
TEST(BurnPage, WritesDiscImage) {
    Fixture f;
    BurnPage page(f.root, f.shell, f.posts.poster(), *f.source, f.settings);
    {
        std::ofstream data(f.dir.path() / "s1.bin", std::ios::binary);
        std::string sector(2352, 'x');
        sector[15] = 1;
        for (int i = 0; i < 600; ++i) {
            data << sector;
        }
        std::ofstream more(f.dir.path() / "s2.bin", std::ios::binary);
        for (int i = 0; i < 300; ++i) {
            more << sector;
        }
    }
    const auto cue = f.dir.path() / "mixed.cue";
    std::ofstream(cue) << "FILE \"s1.bin\" BINARY\n  TRACK 01 MODE1/2352\n    INDEX 01 00:00:00\n"
                          "  TRACK 02 AUDIO\n    INDEX 01 00:04:00\n"
                          "REM SESSION 02\nFILE \"s2.bin\" BINARY\n  TRACK 03 MODE1/2352\n    INDEX 01 00:00:00\n";
    page.open_cue(cue);
    f.settle(page);
    ASSERT_TRUE(page.disc_image().has_value()) << page.notice_text();
    EXPECT_FALSE(page.plan().has_value());
    EXPECT_FALSE(page.data_image().has_value());
    EXPECT_TRUE(page.can_burn());
    ASSERT_EQ(page.track_model().row_count(), 3U);
    EXPECT_EQ(page.track_model().cell(0, 1), "Mode 1, session 1");
    EXPECT_EQ(page.track_model().cell(1, 1), "Audio, session 1");
    EXPECT_EQ(page.track_model().cell(2, 1), "Mode 1, session 2");

    page.set_verify(true);
    page.start_burn();
    EXPECT_EQ(page.state(), BurnPage::State::writing);
    f.settle(page);
    f.settle(page);
    EXPECT_EQ(page.state(), BurnPage::State::idle);
    EXPECT_EQ(page.copies_written(), 1);
    EXPECT_NE(page.notice_text().find("CUE sheet, 2 sessions, 3 tracks"), std::string::npos) << page.notice_text();
    EXPECT_NE(page.notice_text().find("found no difference"), std::string::npos) << page.notice_text();

    // A file that is not an image is refused.
    const auto text = f.dir.path() / "notes.txt";
    std::ofstream(text) << "text";
    page.open_cue(text);
    f.settle(page);
    EXPECT_FALSE(page.disc_image().has_value());
    EXPECT_FALSE(page.can_burn());
    EXPECT_NE(page.notice_text().find("cannot write"), std::string::npos) << page.notice_text();
}

/// Adds a session to the demo disc: a first session from Create › Data disc settings, left open, then a second
/// session with a new file and a changed file. The demo disc keeps the files of the first session.
TEST(BurnPage, AddsASession) {
    Fixture f;
    BurnPage page(f.root, f.shell, f.posts.poster(), *f.source, f.settings);
    std::filesystem::create_directories(f.dir.path() / "one");
    std::filesystem::create_directories(f.dir.path() / "two");
    std::ofstream(f.dir.path() / "one" / "a.txt") << "first";
    std::ofstream(f.dir.path() / "one" / "b.txt") << "old";
    std::ofstream(f.dir.path() / "two" / "b.txt") << "new";
    std::ofstream(f.dir.path() / "two" / "c.txt") << "third";
    DataBuildSettings first;
    first.sources = {f.dir.path() / "one"};
    first.output = f.dir.path() / "one.iso";
    first.label = "BACKUP";
    first.systems = FileSystems::iso9660_joliet;

    // A blank disc cannot take a session.
    page.open_session(first);
    ASSERT_TRUE(page.session().has_value());
    EXPECT_TRUE(page.can_burn());
    page.start_burn();
    f.settle(page);
    EXPECT_FALSE(page.last_session().has_value());
    EXPECT_NE(page.notice_text().find("not appendable"), std::string::npos) << page.notice_text();

    ASSERT_TRUE(build_data_image(first).ok());
    page.open_cue(first.output);
    f.settle(page);
    EXPECT_FALSE(page.session().has_value());
    page.set_keep_open(true);
    page.start_burn();
    f.settle(page);
    f.settle(page);

    DataBuildSettings second = first;
    second.sources = {f.dir.path() / "two"};
    second.output = f.dir.path() / "two.iso";
    second.label.clear();
    page.open_session(second);
    page.start_burn();
    EXPECT_EQ(page.state(), BurnPage::State::writing);
    f.settle(page);
    f.settle(page);
    ASSERT_TRUE(page.last_session().has_value()) << page.notice_text();
    const auto& r = *page.last_session();
    EXPECT_EQ(r.target.sessions, 1);
    EXPECT_EQ(r.build.label, "BACKUP");
    EXPECT_EQ(r.build.kept_files, 1U);
    EXPECT_EQ(r.build.replaced, 1U);
    EXPECT_GT(r.build.session_start, 0U);
    EXPECT_NE(page.notice_text().find("Added session 2"), std::string::npos) << page.notice_text();
}

/// Copies the demo disc with one drive: the page reads the original to an image, waits for a blank
/// disc, writes and verifies the copy, and removes the image. With Keep the image, the files stay.
TEST(BurnPage, CopiesDisc) {
    Fixture f;
    BurnPage page(f.root, f.shell, f.posts.poster(), *f.source, f.settings);
    page.set_copy_mode(true);
    EXPECT_TRUE(page.copy_mode());
    EXPECT_TRUE(page.can_burn());
    page.set_copy_folder(f.dir.path(), false);
    page.set_verify(true);
    page.start_burn();
    EXPECT_EQ(page.state(), BurnPage::State::copying);
    f.settle(page);
    ASSERT_EQ(page.state(), BurnPage::State::waiting) << page.notice_text();
    EXPECT_NE(page.notice_text().find("The original is in the image"), std::string::npos) << page.notice_text();
    ASSERT_TRUE(page.copy_image().has_value());
    const auto bin = page.copy_image()->bin;
    EXPECT_TRUE(std::filesystem::exists(bin));
    EXPECT_EQ(page.track_model().row_count(), 8U);
    EXPECT_EQ(page.track_model().cell(0, 1), "Signal Orange");

    page.next_copy();
    EXPECT_EQ(page.state(), BurnPage::State::writing);
    f.settle(page);
    EXPECT_EQ(page.state(), BurnPage::State::idle);
    EXPECT_EQ(page.copies_written(), 1);
    EXPECT_NE(page.notice_text().find("The verify found no difference"), std::string::npos) << page.notice_text();
    EXPECT_FALSE(page.copy_image().has_value());
    EXPECT_FALSE(std::filesystem::exists(bin));

    page.set_copy_folder(f.dir.path(), true);
    page.start_burn();
    f.settle(page);
    page.cancel();
    EXPECT_EQ(page.state(), BurnPage::State::idle);
    ASSERT_TRUE(page.copy_image().has_value());
    EXPECT_TRUE(std::filesystem::exists(page.copy_image()->cue));

    page.set_copy_mode(false);
    EXPECT_FALSE(page.can_burn());
}

/// Checks the job log and "When done: close Dub" after a write.
TEST(BurnPage, LogAndWhenDone) {
    Fixture f;
    BurnPage page(f.root, f.shell, f.posts.poster(), *f.source, f.settings);
    bool closed = false;
    page.set_close_action([&closed] { closed = true; });
    page.open_cue(f.album());
    f.settle(page);
    const auto has = [&page](const std::string& text) {
        const auto& log = page.log_lines();
        return std::any_of(log.begin(), log.end(),
                           [&text](const std::string& l) { return l.find(text) != std::string::npos; });
    };
    EXPECT_TRUE(has("album.cue: 2 tracks"));

    page.set_when_done(2);
    EXPECT_EQ(f.settings.burn_when_done, 2);
    page.start_burn();
    f.settle(page);
    EXPECT_TRUE(closed);
    EXPECT_TRUE(has("Writing in Demo drive at Fastest"));
    EXPECT_TRUE(has("Wrote 1 disc"));
    EXPECT_TRUE(has("When done: Dub closes"));
    page.show_log();
}

}  // namespace
/// Runs drive tools on the demo writer: the drive facts, the tray lock, a sector of the written data image, the
/// close of the disc, a region change, and the refusal of a BD-RE format.
TEST(BurnPage, DriveTools) {
    Fixture f;
    BurnPage page(f.root, f.shell, f.posts.poster(), *f.source, f.settings);
    const auto run = [&](DriveTool tool, s64 value = 0) {
        page.run_drive_tool({tool, value});
        f.settle(page);
        EXPECT_EQ(page.state(), BurnPage::State::idle);
        return page.tool_lines();
    };
    auto lines = run(DriveTool::info);
    ASSERT_FALSE(lines.empty());
    EXPECT_EQ(lines.front(), "Drive: DeckCast Demo Writer 1.0");
    EXPECT_EQ(lines.back(), "Region: 2 (RPC Phase II, region set), 4 user changes and 4 vendor resets left");
    EXPECT_EQ(run(DriveTool::lock_tray).front(), "The tray is locked");

    // A data image on the demo disc: sector 16 has the bytes of the image.
    const auto image = f.dir.path() / "backup.iso";
    {
        std::ofstream out(image, std::ios::binary);
        for (int i = 0; i < 32; ++i) {
            out << std::string(2048, static_cast<char>('A' + i % 26));
        }
    }
    page.open_cue(image);
    f.settle(page);
    page.set_keep_open(true);
    page.start_burn();
    f.settle(page);
    f.settle(page);
    lines = run(DriveTool::view_sector, 16);
    ASSERT_EQ(lines.size(), 129U);
    EXPECT_EQ(lines[1].substr(lines[1].size() - 16), "QQQQQQQQQQQQQQQQ");

    EXPECT_EQ(run(DriveTool::close_disc).front(), "The disc is closed");
    EXPECT_NE(page.media_text().find("Closed"), std::string::npos) << page.media_text();
    EXPECT_EQ(run(DriveTool::set_region, 1).back(),
              "Region: 1 (RPC Phase II, region set), 3 user changes and 4 vendor resets left");
    lines = run(DriveTool::format_bd_re);
    EXPECT_NE(lines.front().find("not a BD-RE"), std::string::npos) << lines.front();
}

}  // namespace dc::dub::app
