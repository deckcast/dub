// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/base/types.hpp>

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "app_settings.hpp"
#include "dvd_audio_page.hpp"
#include "post_queue.hpp"
#include "shell.hpp"
#include "test_dir.hpp"

namespace dc::dub::app {
namespace {

using test::PostQueue;

/// Writes a 16-bit WAV file of a quiet ramp.
void write_wav(const std::filesystem::path& file, u32 rate, u32 channels, u32 frames) {
    std::ofstream out(file, std::ios::binary);
    /// Writes a little-endian number of n bytes.
    const auto put = [&out](u64 v, int n) {
        for (int i = 0; i < n; ++i) {
            out.put(static_cast<char>((v >> (8 * i)) & 0xff));
        }
    };
    const u64 data = u64{frames} * channels * 2;
    out.write("RIFF", 4);
    put(36 + data, 4);
    out.write("WAVEfmt ", 8);
    put(16, 4);
    put(1, 2);
    put(channels, 2);
    put(rate, 4);
    put(u64{rate} * channels * 2, 4);
    put(channels * 2, 2);
    put(16, 2);
    out.write("data", 4);
    put(data, 4);
    for (u64 i = 0; i < u64{frames} * channels; ++i) {
        put(static_cast<u16>(i % 512), 2);
    }
}

/// The window parts that the page needs.
struct Fixture {
    test::TestDir dir;
    ui::Root root{ui::Theme::make(ui::Product::dub, ui::Mode::light)};
    Shell shell{root, {}, true};
    PostQueue posts;
    AppSettings settings;

    /// Adds files and waits for the read.
    void add(DvdAudioPage& page, const std::vector<std::filesystem::path>& files) {
        page.add_files(files);
        page.wait_for_worker();
        posts.drain();
    }
};

/// The format text gives the rate in kHz, the bits and the channels.
TEST(DvdAudioPage, DescribesFormats) {
    EXPECT_EQ(describe_dvd_audio_format({96'000, 24, 2}), "96 kHz, 24 bits, stereo");
    EXPECT_EQ(describe_dvd_audio_format({44'100, 16, 1}), "44.1 kHz, 16 bits, mono");
    EXPECT_EQ(describe_dvd_audio_format({176'400, 24, 2}), "176.4 kHz, 24 bits, stereo");
    EXPECT_EQ(describe_dvd_audio_format({48'000, 24, 6, 17, 0, 0}), "48 kHz, 24 bits, 5.1 (L R C | LFE Ls Rs)");
    EXPECT_EQ(describe_dvd_audio_format({88'200, 24, 6, 17, 44'100, 16}),
              "88.2 kHz, 24 bits, 5.1 (L R C | LFE Ls Rs), group 2 at 44.1 kHz 16 bits");
    EXPECT_EQ(describe_dvd_audio_format({48'000, 16, 5, 19, 0, 0}), "48 kHz, 16 bits, L R Ls Rs | C");
}

/// A surround format set on a group of stereo files makes a 5.1 disc.
TEST(DvdAudioPage, MakesASurroundDisc) {
    Fixture f;
    f.settings.output_dir = f.dir.path();
    write_wav(f.dir.path() / "a.wav", 48'000, 2, 4800);
    DvdAudioPage page(f.root, f.shell, f.posts.poster(), f.settings);
    f.add(page, {f.dir.path() / "a.wav"});
    page.set_group_format({48'000, 24, 6, 17, 0, 0});
    page.set_output_folder(f.dir.path() / "disc");
    page.set_image_file(f.dir.path() / "disc.iso");
    ASSERT_TRUE(page.can_make());
    page.start_make();
    page.wait_for_worker();
    f.posts.drain();
    ASSERT_TRUE(page.last_report().has_value()) << page.notice_text();
    EXPECT_TRUE(std::filesystem::exists(f.dir.path() / "disc" / "AUDIO_TS" / "ATS_01_1.AOB"));
    page.set_group_format({96'000, 24, 6, 17, 0, 0});  // 13.8 Mbit/s: too much for LPCM.
    EXPECT_FALSE(page.can_make());
}

/// The page groups files, takes the format of the first file of a group, and makes a disc with an image.
TEST(DvdAudioPage, MakesADisc) {
    Fixture f;
    f.settings.output_dir = f.dir.path();
    write_wav(f.dir.path() / "a.wav", 96'000, 2, 9600);
    write_wav(f.dir.path() / "b.wav", 96'000, 2, 4800);
    write_wav(f.dir.path() / "c.wav", 44'100, 1, 4410);
    DvdAudioPage page(f.root, f.shell, f.posts.poster(), f.settings);
    EXPECT_FALSE(page.can_make());
    page.new_group();  // The first group is empty, so no new group.
    EXPECT_EQ(page.groups().size(), 1U);

    f.add(page, {f.dir.path() / "a.wav", f.dir.path() / "b.wav"});
    ASSERT_EQ(page.groups()[0].tracks.size(), 2U) << page.notice_text();
    EXPECT_EQ(page.groups()[0].format, (dvd::DvdAudioFormat{96'000, 24, 2}));
    page.new_group();
    EXPECT_EQ(page.current_group(), 1U);
    EXPECT_FALSE(page.can_make());
    f.add(page, {f.dir.path() / "c.wav"});
    EXPECT_EQ(page.groups()[1].format, (dvd::DvdAudioFormat{44'100, 24, 1}));
    page.set_group_format({44'100, 16, 1});
    EXPECT_EQ(page.groups()[1].format.bits, 16U);
    EXPECT_EQ(page.track_model().row_count(), 3U);
    EXPECT_EQ(page.track_model().cell(2, 1), "2");
    EXPECT_EQ(page.track_model().cell(2, 2), "c.wav");

    page.set_output_folder(f.dir.path() / "disc");
    page.set_image_file(f.dir.path() / "disc.iso");
    ASSERT_TRUE(page.can_make());
    page.start_make();
    page.wait_for_worker();
    f.posts.drain();
    ASSERT_TRUE(page.last_report().has_value()) << page.notice_text();
    EXPECT_TRUE(std::filesystem::exists(f.dir.path() / "disc" / "AUDIO_TS" / "ATS_02_1.AOB"));
    EXPECT_TRUE(std::filesystem::exists(f.dir.path() / "disc.iso"));
    EXPECT_EQ(page.track_model().cell(0, 4), "On the disc");

    // A second make stops at the folder that exists.
    page.start_make();
    page.wait_for_worker();
    f.posts.drain();
    EXPECT_FALSE(page.last_report().has_value());
    EXPECT_NE(page.notice_text().find("could not be made"), std::string::npos);
}

/// Clear goes back to one empty group, and a file that does not decode is not added.
TEST(DvdAudioPage, ClearsAndRefusesABadFile) {
    Fixture f;
    write_wav(f.dir.path() / "a.wav", 48'000, 2, 480);
    DvdAudioPage page(f.root, f.shell, f.posts.poster(), f.settings);
    f.add(page, {f.dir.path() / "a.wav"});
    page.new_group();
    f.add(page, {f.dir.path() / "a.wav"});
    EXPECT_EQ(page.groups().size(), 2U);
    page.clear();
    EXPECT_EQ(page.groups().size(), 1U);
    EXPECT_TRUE(page.groups()[0].tracks.empty());
    f.add(page, {f.dir.path() / "missing.wav"});
    EXPECT_TRUE(page.groups()[0].tracks.empty());
    EXPECT_NE(page.notice_text().find("could not be read"), std::string::npos);
}

}  // namespace
}  // namespace dc::dub::app
