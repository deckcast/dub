// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/base/types.hpp>
#include <deckcast/formats/dsd.hpp>
#include <deckcast/formats/wav.hpp>

#include <gtest/gtest.h>

#include <cmath>
#include <filesystem>
#include <numbers>
#include <vector>

#include "app_settings.hpp"
#include "post_queue.hpp"
#include "sacd_master_page.hpp"
#include "shell.hpp"
#include "test_dir.hpp"

namespace dc::dub::app {
namespace {

using test::PostQueue;

/// Writes a 24-bit stereo WAV file of a 1 kHz sine for a number of SACD frames at 88.2 kHz.
void write_wav(const std::filesystem::path& file, u64 frames) {
    constexpr u32 rate = 88'200;
    formats::PcmAudio pcm;
    pcm.sample_rate = rate;
    pcm.channels = 2;
    const u64 n = frames * rate / sacd::kFramesPerSecond;
    pcm.samples.resize(n * 2);
    for (u64 i = 0; i < n; ++i) {
        const auto v = static_cast<f32>(0.25 * std::sin(2.0 * std::numbers::pi * 1000.0 * static_cast<f64>(i) / rate));
        pcm.samples[2 * i] = v;
        pcm.samples[2 * i + 1] = v;
    }
    ASSERT_TRUE(formats::write_wav(file, pcm, formats::SampleFormat::int24).ok());
}

/// The window parts that the page needs.
struct Fixture {
    test::TestDir dir;
    ui::Root root{ui::Theme::make(ui::Product::dub, ui::Mode::light)};
    Shell shell{root, {}, true};
    PostQueue posts;
    AppSettings settings;

    /// Adds files to the page and waits for the probe.
    void add(SacdMasterPage& page, std::vector<std::filesystem::path> files) {
        page.add_files(std::move(files));
        page.wait_for_worker();
        posts.drain();
    }
};

/// Checks that files become tracks, that the editor changes the project, and that the page writes a master.
TEST(SacdMasterPage, AddsEditsAndMasters) {
    Fixture f;
    SacdMasterPage page(f.root, f.shell, f.posts.poster(), f.settings);
    EXPECT_EQ(page.state(), SacdMasterPage::State::ready);
    EXPECT_FALSE(page.can_master());
    const auto one = f.dir.path() / "One.wav";
    const auto two = f.dir.path() / "Two.wav";
    write_wav(one, 75);
    write_wav(two, 90);
    f.add(page, {one, two});
    ASSERT_EQ(page.track_model().row_count(), 2U);
    EXPECT_EQ(page.track_model().cell(1, 1), "000:01:00");
    EXPECT_TRUE(page.can_master());

    page.set_album("Album", "Band", "ALBUM");
    page.select_track(1);
    page.set_track_text("Neon", "Vox", "ZZDC02600001");
    page.set_clip_edits(-3.0F, 0, 15);
    EXPECT_EQ(page.track_model().cell(1, 3), "Neon");
    EXPECT_EQ(page.track_model().cell(1, 6), "-3.0 dB, out 000:00:15");
    page.run_check();
    EXPECT_FALSE(sacd::has_errors(page.issues()));

    page.move_track(-1);
    EXPECT_EQ(page.selected_track(), 0U);
    EXPECT_EQ(page.track_model().cell(0, 3), "Neon");
    EXPECT_EQ(page.track_model().cell(1, 1), "000:01:15");

    const auto master = f.dir.path() / "ALBUM_ST.dff";
    page.make_master(master);
    page.wait_for_worker();
    f.posts.drain();
    ASSERT_TRUE(page.last_report().has_value());
    EXPECT_EQ(page.last_report()->render.frames, 165U);
    EXPECT_EQ(page.last_report()->render.kept_clips, 1U);
    auto read = formats::read_dsd(master);
    ASSERT_TRUE(read.ok()) << read.error().message;
    EXPECT_EQ(read.value().channels.size(), 2U);
}

/// Checks that a project saves and opens again, and that New and Remove clear the tracks.
TEST(SacdMasterPage, SavesOpensAndRemoves) {
    Fixture f;
    SacdMasterPage page(f.root, f.shell, f.posts.poster(), f.settings);
    const auto one = f.dir.path() / "One.wav";
    write_wav(one, 30);
    f.add(page, {one});
    page.set_multichannel_channels(5);
    EXPECT_TRUE(page.project().discs[0].multichannel.has_value());
    const auto file = f.dir.path() / "Album.dubsacd";
    ASSERT_TRUE(page.save(file).ok());

    page.new_project("Other");
    EXPECT_EQ(page.track_model().row_count(), 0U);
    ASSERT_TRUE(page.open(file).ok());
    EXPECT_EQ(page.file(), file);
    EXPECT_EQ(page.track_model().row_count(), 1U);
    EXPECT_EQ(page.project().discs[0].multichannel->kind, sacd::AreaKind::five);

    page.choose_area(true);
    EXPECT_EQ(page.track_model().row_count(), 0U);
    EXPECT_FALSE(page.can_master());
    page.choose_area(false);
    page.select_track(0);
    page.remove_track();
    EXPECT_EQ(page.track_model().row_count(), 0U);
    EXPECT_FALSE(page.selected_track().has_value());
    EXPECT_FALSE(page.open(f.dir.path() / "missing.dubsacd").ok());
}

/// Checks that the page writes the SACD disc image, the CD layer and the audio DVD, and refuses a CD layer over files
/// that exist.
TEST(SacdMasterPage, MakesTheImageAndTheCdLayer) {
    Fixture f;
    SacdMasterPage page(f.root, f.shell, f.posts.poster(), f.settings);
    EXPECT_FALSE(page.can_make_image());
    EXPECT_FALSE(page.can_make_cd_layer());
    const auto one = f.dir.path() / "One.wav";
    write_wav(one, 300);
    f.add(page, {one});
    page.set_album("Album", "Band", "ALBUM");
    EXPECT_TRUE(page.can_make_image());
    EXPECT_TRUE(page.can_make_cd_layer());

    const auto image = f.dir.path() / "ALBUM.iso";
    page.make_image(image);
    EXPECT_EQ(page.state(), SacdMasterPage::State::mastering);
    EXPECT_FALSE(page.can_make_image());
    page.wait_for_worker();
    f.posts.drain();
    EXPECT_EQ(page.state(), SacdMasterPage::State::ready);
    ASSERT_TRUE(page.last_image().has_value());
    EXPECT_TRUE(page.last_image()->image.stereo.present);
    EXPECT_EQ(std::filesystem::file_size(image), page.last_image()->bytes);

    CdLayerSettings layer;
    layer.output_dir = f.dir.path() / "cd";
    layer.ddp_dir = f.dir.path() / "cd" / "DDP";
    page.make_cd_layer(layer);
    page.wait_for_worker();
    f.posts.drain();
    ASSERT_TRUE(page.last_cd_layer().has_value());
    EXPECT_EQ(page.last_cd_layer()->tracks.size(), 1U);
    EXPECT_EQ(page.last_cd_layer()->sectors, 300U);
    EXPECT_TRUE(page.last_cd_layer()->ddp.has_value());

    page.make_cd_layer(layer);
    page.wait_for_worker();
    f.posts.drain();
    EXPECT_FALSE(page.last_cd_layer().has_value()) << "the files are there";
    EXPECT_EQ(page.state(), SacdMasterPage::State::ready);

    AudioDvdSettings dvd;
    dvd.output_dir = f.dir.path() / "dvd";
    dvd.iso = f.dir.path() / "dvd.iso";
    page.make_audio_dvd(dvd);
    page.wait_for_worker();
    f.posts.drain();
    ASSERT_TRUE(page.last_audio_dvd().has_value());
    EXPECT_EQ(page.last_audio_dvd()->stereo.size(), 1U);
    EXPECT_TRUE(std::filesystem::exists(dvd.output_dir / "Album" / "Stereo" / "01 - One.dsf"));
    EXPECT_TRUE(page.last_audio_dvd()->iso.has_value());
}

}  // namespace
}  // namespace dc::dub::app
