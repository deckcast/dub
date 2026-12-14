// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/base/path.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/fs/cd_sector.hpp>
#include <deckcast/fs/disc_image.hpp>
#include <deckcast/fs/dmg.hpp>

#include <gtest/gtest.h>

#include <deque>
#include <filesystem>
#include <fstream>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

#include "app_settings.hpp"
#include "convert_image_page.hpp"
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
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
}

/// Writes text to a file.
void write_text(const std::filesystem::path& file, const std::string& text) {
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    out << text;
}

/// Writes a BIN and CUE disc and gives the CUE path. With data, track 1 is a Mode 1 track of 300 sectors; then an
/// audio track of 400 sectors with a pregap of 150 sectors follows.
std::filesystem::path make_disc(const std::filesystem::path& folder, bool data) {
    std::vector<u8> bin;
    const s32 first = data ? 300 : 0;
    for (s32 lba = 0; lba < first; ++lba) {
        std::array<u8, fs::kUserSectorBytes> user{};
        user.fill(static_cast<u8>(lba));
        std::vector<u8> raw(fs::kRawSectorBytes);
        fs::encode_mode1_sector(static_cast<u32>(lba), user,
                                std::span<u8, fs::kRawSectorBytes>(raw.data(), fs::kRawSectorBytes));
        bin.insert(bin.end(), raw.begin(), raw.end());
    }
    for (s32 lba = first; lba < first + 550; ++lba) {
        bin.insert(bin.end(), fs::kRawSectorBytes, static_cast<u8>(lba * 3));
    }
    const std::string name = data ? "mixed" : "audio";
    write_file(folder / (name + ".bin"), bin);
    std::string cue = "FILE \"" + name + ".bin\" BINARY\r\n";
    if (data) {
        cue +=
            "  TRACK 01 MODE1/2352\r\n    INDEX 01 00:00:00\r\n  TRACK 02 AUDIO\r\n    ISRC USABC2600001\r\n"
            "    INDEX 00 00:04:00\r\n    INDEX 01 00:06:00\r\n";
    } else {
        cue += "  TRACK 01 AUDIO\r\n    INDEX 01 00:00:00\r\n";
    }
    write_text(folder / (name + ".cue"), cue);
    return folder / (name + ".cue");
}

/// The window parts that the page needs.
struct Fixture {
    test::TestDir dir;
    ui::Root root{ui::Theme::make(ui::Product::dub, ui::Mode::light)};
    Shell shell{root, {}, true};
    PostQueue posts;
    AppSettings settings;

    /// Opens an image in the page and waits for the read.
    void open(ConvertImagePage& page, const std::filesystem::path& image) {
        page.open_image(image);
        page.wait_for_worker();
        posts.drain();
    }

    /// Converts and waits for the result.
    void convert(ConvertImagePage& page) {
        page.start_convert();
        page.wait_for_worker();
        posts.drain();
    }
};

/// Checks that the page reads a mixed-mode image, shows its tracks, converts it to Nero with a SHA-256 file, and
/// refuses to replace the files without "Replace files".
TEST(ConvertImagePage, ReadsAndConvertsAnImage) {
    Fixture f;
    ConvertImagePage page(f.root, f.shell, f.posts.poster(), f.settings);
    EXPECT_EQ(page.state(), ConvertImagePage::State::empty);
    EXPECT_FALSE(page.can_convert());

    const auto cue = make_disc(f.dir.path(), true);
    f.open(page, cue);
    ASSERT_EQ(page.state(), ConvertImagePage::State::ready) << page.notice_text();
    ASSERT_TRUE(page.plan().has_value());
    const auto& model = page.track_model();
    ASSERT_EQ(model.row_count(), 2U);
    EXPECT_EQ(model.cell(0, 2), "Mode 1");
    EXPECT_EQ(model.cell(1, 2), "Audio");
    EXPECT_EQ(model.cell(1, 3), "00:06:00");
    EXPECT_EQ(model.cell(1, 4), "00:05:25");
    EXPECT_EQ(model.cell(1, 5), "00:02:00");
    EXPECT_EQ(model.cell(1, 6), "USABC2600001");
    // A BIN/CUE output next to a CUE input gets its own name.
    EXPECT_EQ(page.output_file(), f.dir.path() / "mixed (converted).cue");
    EXPECT_NE(page.losses_text().find("keeps all"), std::string::npos) << page.losses_text();

    page.choose_output(ImageOutput::iso);
    EXPECT_EQ(f.settings.convert_image_format, 4);
    EXPECT_EQ(page.output_file().extension(), ".iso");
    EXPECT_NE(page.losses_text().find("does not keep"), std::string::npos) << page.losses_text();

    page.choose_output(ImageOutput::nero);
    EXPECT_EQ(page.output_file().extension(), ".nrg");
    page.set_checksums(ChecksumKinds{}.with(ChecksumKind::sha256));
    EXPECT_EQ(page.checksums().mask, ChecksumKinds{}.with(ChecksumKind::sha256).mask);
    ASSERT_TRUE(page.can_convert());
    f.convert(page);
    EXPECT_EQ(page.state(), ConvertImagePage::State::ready);
    ASSERT_TRUE(page.last_report().has_value()) << page.notice_text();
    ASSERT_EQ(page.last_report()->files.size(), 1U);
    EXPECT_TRUE(std::filesystem::exists(page.last_report()->files.front()));
    ASSERT_EQ(page.last_report()->checksum_files.size(), 1U);
    EXPECT_EQ(page.last_report()->checksum_files.front().extension(), ".sha256");
    EXPECT_NE(page.notice_text().find("Converted to"), std::string::npos) << page.notice_text();

    // A second conversion without "Replace files" finds the files and fails; with it, it succeeds.
    f.convert(page);
    EXPECT_FALSE(page.last_report().has_value());
    EXPECT_NE(page.notice_text().find("The conversion failed"), std::string::npos) << page.notice_text();
    page.set_overwrite(true);
    f.convert(page);
    EXPECT_TRUE(page.last_report().has_value()) << page.notice_text();
}

/// Checks that "Check tracks" fills the CRC-32, SHA-1 and DAT columns, and verifies the disc against a DAT file.
TEST(ConvertImagePage, ChecksTheTracksAgainstADat) {
    Fixture f;
    ConvertImagePage page(f.root, f.shell, f.posts.poster(), f.settings);
    const auto cue = make_disc(f.dir.path(), true);
    f.open(page, cue);
    ASSERT_EQ(page.state(), ConvertImagePage::State::ready) << page.notice_text();

    // Without DAT files: the checksums only.
    page.start_check();
    page.wait_for_worker();
    f.posts.drain();
    ASSERT_TRUE(page.last_check().has_value()) << page.notice_text();
    const auto& items = page.last_check()->items;
    ASSERT_EQ(items.size(), 2U);
    const auto& model = page.track_model();
    EXPECT_EQ(model.cell(0, 7), items[0].of(ChecksumKind::crc32));
    EXPECT_EQ(model.cell(1, 8), items[1].of(ChecksumKind::sha1));
    EXPECT_NE(page.notice_text().find("checksums of the tracks are ready"), std::string::npos) << page.notice_text();

    // A DAT with both tracks verifies the disc.
    std::string dat = "<?xml version=\"1.0\"?>\n<datafile><header><name>Test</name></header>\n<game name=\"Mixed\">\n";
    for (usize i = 0; i < items.size(); ++i) {
        dat += "<rom name=\"Mixed (Track " + std::to_string(i + 1) + ").bin\" size=\"" +
               std::to_string(items[i].bytes) + "\" crc=\"" + items[i].of(ChecksumKind::crc32) + "\" sha1=\"" +
               items[i].of(ChecksumKind::sha1) + "\"/>\n";
    }
    dat += "</game>\n</datafile>\n";
    write_text(f.dir.path() / "test.dat", dat);
    page.set_dat_paths(" " + path_to_utf8(f.dir.path() / "test.dat") + " ; ");
    EXPECT_EQ(f.settings.convert_dat_paths, " " + path_to_utf8(f.dir.path() / "test.dat") + " ; ");
    page.start_check();
    page.wait_for_worker();
    f.posts.drain();
    ASSERT_TRUE(page.last_check().has_value()) << page.notice_text();
    EXPECT_EQ(page.last_check()->verdict.status, DatVerdict::Status::verified);
    EXPECT_EQ(model.cell(1, 9), "Mixed (Track 2).bin");
    EXPECT_NE(page.notice_text().find("Verified good dump"), std::string::npos) << page.notice_text();

    // A DAT file that is missing gives an error notice.
    page.set_dat_paths(path_to_utf8(f.dir.path() / "missing.dat"));
    page.start_check();
    page.wait_for_worker();
    f.posts.drain();
    EXPECT_FALSE(page.last_check().has_value());
    EXPECT_NE(page.notice_text().find("The check failed"), std::string::npos) << page.notice_text();
    EXPECT_EQ(page.state(), ConvertImagePage::State::ready);
}

/// Checks that the page writes an encrypted DMG, asks for the password when it opens it, refuses a wrong password,
/// and opens the image with the right one.
TEST(ConvertImagePage, EncryptsAndUnlocksADmg) {
    if (!fs::dmg_encryption_available()) {
        GTEST_SKIP() << "This build has no AES";
    }
    Fixture f;
    ConvertImagePage page(f.root, f.shell, f.posts.poster(), f.settings);
    f.open(page, make_disc(f.dir.path(), true));
    ASSERT_EQ(page.state(), ConvertImagePage::State::ready) << page.notice_text();
    page.choose_output(ImageOutput::dmg);
    page.set_output_password("open sesame");
    ASSERT_TRUE(page.can_convert());
    f.convert(page);
    ASSERT_TRUE(page.last_report().has_value()) << page.notice_text();
    const auto dmg = page.last_report()->files.front();
    EXPECT_TRUE(fs::image_needs_password(dmg));

    f.open(page, dmg);
    EXPECT_EQ(page.state(), ConvertImagePage::State::empty);
    EXPECT_TRUE(page.asks_password());
    EXPECT_NE(page.notice_text().find("encrypted"), std::string::npos) << page.notice_text();

    page.unlock("wrong");
    page.wait_for_worker();
    f.posts.drain();
    EXPECT_TRUE(page.asks_password());
    EXPECT_NE(page.notice_text().find("wrong"), std::string::npos) << page.notice_text();

    page.unlock("open sesame");
    page.wait_for_worker();
    f.posts.drain();
    EXPECT_FALSE(page.asks_password());
    ASSERT_EQ(page.state(), ConvertImagePage::State::ready) << page.notice_text();
    EXPECT_EQ(page.track_model().row_count(), 1U);

    // The open password goes to the conversion of the encrypted image.
    page.choose_output(ImageOutput::iso);
    f.convert(page);
    EXPECT_TRUE(page.last_report().has_value()) << page.notice_text();
}

/// Checks that an image without a data track cannot go to an ISO file, and that a file that is not an image gives a
/// notice.
TEST(ConvertImagePage, AudioImageAndBadFile) {
    Fixture f;
    ConvertImagePage page(f.root, f.shell, f.posts.poster(), f.settings);
    f.open(page, make_disc(f.dir.path(), false));
    ASSERT_EQ(page.state(), ConvertImagePage::State::ready) << page.notice_text();
    page.choose_output(ImageOutput::dmg);
    EXPECT_FALSE(page.can_convert());
    EXPECT_NE(page.losses_text().find("no data track"), std::string::npos) << page.losses_text();
    page.choose_output(ImageOutput::clonecd);
    EXPECT_TRUE(page.can_convert());

    const auto bad = f.dir.path() / "bad.nrg";
    write_file(bad, std::vector<u8>(4096, 0));
    f.open(page, bad);
    EXPECT_EQ(page.state(), ConvertImagePage::State::empty);
    EXPECT_FALSE(page.plan().has_value());
    EXPECT_FALSE(page.can_convert());
    EXPECT_FALSE(page.notice_text().empty());
}

/// Checks the time format and the facts line.
TEST(ConvertImagePage, DescribesTheImage) {
    EXPECT_EQ(format_msf(0), "00:00:00");
    EXPECT_EQ(format_msf(75 * 61 + 10), "01:01:10");
    EXPECT_EQ(format_msf(-5), "00:00:00");
    ImageConvertPlan plan;
    plan.input_format = fs::ImageFormat::nero;
    plan.layout.sessions.resize(2);
    plan.layout.sessions.back().leadout = 75 * 60;
    plan.layout.tracks.resize(3);
    plan.subchannel = true;
    EXPECT_EQ(describe_image(plan), "Nero · 2 sessions · 3 tracks · 01:00:00 · sub-channel");
    EXPECT_TRUE(needs_data_track(ImageOutput::toast));
    EXPECT_FALSE(needs_data_track(ImageOutput::bin_cue));
}

}  // namespace
}  // namespace dc::dub::app
