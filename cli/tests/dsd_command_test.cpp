// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "dsd_command.hpp"
#include "options.hpp"

#include <deckcast/dsp/dsd.hpp>
#include <deckcast/formats/dsd.hpp>
#include <deckcast/sacd/project_file.hpp>
#include <deckcast/sacd/render.hpp>

#include <gtest/gtest.h>

#include <cmath>
#include <filesystem>
#include <numbers>

namespace dc::dub::cli {
namespace {

namespace sacd = dc::sacd;

/// A folder for one test, removed at the end.
class DsdCommand : public ::testing::Test {
protected:
    /// Makes the folder (named after the test, so that tests can run at the same time) and a DSF file of 2 s of a
    /// sine.
    void SetUp() override {
        const auto* info = ::testing::UnitTest::GetInstance()->current_test_info();
        dir_ = std::filesystem::temp_directory_path() / ("dub_dsd_command_test_" + std::string(info->name()));
        std::filesystem::remove_all(dir_);
        std::filesystem::create_directories(dir_);
        const dc::u64 n = 150 * 1176;
        std::vector<float> pcm(n * 2);
        for (dc::u64 i = 0; i < n; ++i) {
            pcm[2 * i] = pcm[2 * i + 1] =
                static_cast<float>(0.25 * std::sin(2.0 * std::numbers::pi * 1000.0 * static_cast<double>(i) / 88'200));
        }
        auto conv = dc::dsp::PcmToDsd::make(88'200, sacd::kSacdDsdRate, 2);
        dc::formats::DsdAudio audio;
        audio.channels.resize(2);
        conv.value().process(pcm, audio.channels);
        conv.value().finish(audio.channels);
        audio.samples = 150 * sacd::kFrameBytes * 8;
        ASSERT_TRUE(dc::formats::write_dsf(dir_ / "song.dsf", audio).ok());
    }

    /// Removes the folder.
    void TearDown() override { std::filesystem::remove_all(dir_); }

    /// Gives a path in the folder as text.
    std::string at(const char* name) const { return (dir_ / name).string(); }

    std::filesystem::path dir_;  ///< The folder.
};

/// The options parser gives all arguments after "dsd" to the dsd command.
TEST_F(DsdCommand, ParsesTheCommand) {
    auto o = parse_options({"dsd", "add", "a.dubsacd", "x.dsf", "--multichannel"});
    ASSERT_TRUE(o.ok()) << o.error().message;
    EXPECT_EQ(o.value().command, Command::dsd);
    EXPECT_EQ(o.value().dsd_args, (std::vector<std::string>{"add", "a.dubsacd", "x.dsf", "--multichannel"}));
}

/// new, add, track, clip, album, info, check and master work one after the other on a project file.
TEST_F(DsdCommand, MakesAProjectAndAMaster) {
    const auto project = at("album.dubsacd");
    EXPECT_EQ(run_dsd({"new", project, "--title", "Album", "--artist", "Band", "--multichannel", "6"}), 0);
    EXPECT_EQ(run_dsd({"new", project}), 1);
    EXPECT_EQ(run_dsd({"add", project, at("song.dsf"), at("song.dsf")}), 0);
    EXPECT_EQ(run_dsd({"track", project, "2", "--title", "Second", "--isrc", "USABC2600002", "--index", "000:03:00"}),
              0);
    EXPECT_EQ(run_dsd({"clip", project, "1", "--length", "000:01:50", "--fade-out", "000:00:10"}), 0);
    EXPECT_EQ(run_dsd({"check", project}), 2);
    EXPECT_EQ(run_dsd({"album", project, "--image-name", "ALBUM", "--catalog", "CAT1", "--genre", "8", "--date",
                       "2026-12-22"}),
              0);
    EXPECT_EQ(run_dsd({"info", project}), 0);

    auto p = sacd::read_project(project);
    ASSERT_TRUE(p.ok());
    const auto& area = *p.value().discs[0].stereo;
    ASSERT_EQ(area.tracks.size(), 2U);
    EXPECT_EQ(area.clips[0].length, 125U);
    EXPECT_EQ(area.clips[0].fade_out, 10U);
    EXPECT_EQ(area.tracks[1].start, 125U);
    EXPECT_EQ(sacd::text_of(area.tracks[1].texts, 0, sacd::TextType::title), "Second");
    EXPECT_EQ(area.tracks[1].isrc, "USABC2600002");
    EXPECT_TRUE(area.tracks[1].indexes.empty());
    EXPECT_TRUE(p.value().discs[0].multichannel.has_value());
    EXPECT_EQ(p.value().discs[0].image_name, "ALBUM");
    EXPECT_EQ(p.value().date, (sacd::Date{2026, 12, 22}));

    EXPECT_EQ(run_dsd({"track", project, "2", "--index", "000:03:00"}), 0);
    EXPECT_EQ(run_dsd({"master", project, at("master.dff")}), 1) << "the multi-channel area has no clips";
    p = sacd::read_project(project);
    p.value().discs[0].multichannel.reset();
    ASSERT_TRUE(sacd::write_project(project, p.value()).ok());
    EXPECT_EQ(run_dsd({"check", project}), 0);
    EXPECT_EQ(run_dsd({"master", project, at("master.dff")}), 0);
    EXPECT_TRUE(std::filesystem::exists(at("master.dff")));
    EXPECT_EQ(run_dsd({"master", project, at("master.dff")}), 1);
    EXPECT_EQ(run_dsd({"master", project, at("dst.dff"), "--dst"}), 0);
    EXPECT_LT(std::filesystem::file_size(at("dst.dff")), std::filesystem::file_size(at("master.dff")));
}

/// Bad actions, counts, values and targets give 1.
TEST_F(DsdCommand, RefusesBadArguments) {
    const auto project = at("album.dubsacd");
    EXPECT_EQ(run_dsd({}), 1);
    EXPECT_EQ(run_dsd({"burn", project}), 1);
    EXPECT_EQ(run_dsd({"info"}), 1);
    EXPECT_EQ(run_dsd({"info", project}), 1);
    EXPECT_EQ(run_dsd({"new", project, "--multichannel", "7"}), 1);
    EXPECT_EQ(run_dsd({"new", project, "--no-stereo"}), 1);
    EXPECT_EQ(run_dsd({"new", project}), 0);
    EXPECT_EQ(run_dsd({"add", project}), 1);
    EXPECT_EQ(run_dsd({"add", project, at("missing.wav")}), 1);
    EXPECT_EQ(run_dsd({"add", project, at("song.dsf"), "--multichannel"}), 1);
    EXPECT_EQ(run_dsd({"add", project, at("song.dsf"), "--disc", "2"}), 1);
    EXPECT_EQ(run_dsd({"add", project, at("song.dsf")}), 0);
    EXPECT_EQ(run_dsd({"track", project, "3"}), 1);
    EXPECT_EQ(run_dsd({"track", project, "1", "--start", "1:99:00"}), 1);
    EXPECT_EQ(run_dsd({"track", project, "1", "--index", "x"}), 1);
    EXPECT_EQ(run_dsd({"clip", project, "1", "--gain", "loud"}), 1);
    EXPECT_EQ(run_dsd({"clip", project, "1", "--curve", "round"}), 1);
    EXPECT_EQ(run_dsd({"clip", project, "1", "--fade-in"}), 1);
    EXPECT_EQ(run_dsd({"album", project, "--genre", "30"}), 1);
    EXPECT_EQ(run_dsd({"album", project, "--date", "22-12-2026"}), 1);
    EXPECT_EQ(run_dsd({"master", project}), 1);
}

/// image writes an SACD disc image of the project, cd-layer writes WAV files, a CUE sheet and a DDP fileset, and
/// audio-dvd writes DSF files and a DVD image.
TEST_F(DsdCommand, MakesAnImageAndACdLayer) {
    const auto project = at("album.dubsacd");
    ASSERT_EQ(run_dsd({"new", project, "--title", "Album", "--artist", "Band"}), 0);
    ASSERT_EQ(run_dsd({"add", project, at("song.dsf"), at("song.dsf")}), 0);
    ASSERT_EQ(run_dsd({"album", project, "--image-name", "ALBUM"}), 0);

    EXPECT_EQ(run_dsd({"image", project, at("album.iso")}), 0);
    EXPECT_GT(std::filesystem::file_size(at("album.iso")), 540U * 2048U);
    EXPECT_EQ(run_dsd({"image", project, at("album.iso")}), 1) << "the file is there";
    EXPECT_EQ(run_dsd({"image", project, at("album.iso"), "--overwrite", "--dst-stereo"}), 0);
    EXPECT_EQ(run_dsd({"image", project, at("album.iso"), "--overwrite", "--no-dst"}), 1) << "not an option";
    EXPECT_FALSE(std::filesystem::exists(at("album.iso.part")));

    EXPECT_EQ(run_dsd({"cd-layer", project, at("cd")}), 1) << "each track is shorter than 4 s";
    auto p = sacd::read_project(project);
    ASSERT_TRUE(p.ok());
    p.value().discs[0].stereo->tracks.resize(1);
    p.value().discs[0].stereo->tracks[0].length = 300;
    ASSERT_TRUE(sacd::write_project(project, p.value()).ok());
    EXPECT_EQ(run_dsd({"cd-layer", project, at("cd"), "--ddp", at("ddp")}), 0);
    EXPECT_EQ(std::filesystem::file_size(dir_ / "cd" / "01 song.wav"), 44U + 300U * 2352U);
    EXPECT_TRUE(std::filesystem::exists(dir_ / "cd" / "album.cue"));
    EXPECT_FALSE(std::filesystem::is_empty(dir_ / "ddp"));
    EXPECT_EQ(run_dsd({"cd-layer", project, at("cd")}), 1) << "the files are there";
    EXPECT_EQ(run_dsd({"cd-layer", project, at("cd"), "--overwrite"}), 0);
    EXPECT_EQ(run_dsd({"cd-layer", project}), 1);
    EXPECT_EQ(run_dsd({"image", project}), 1);

    EXPECT_EQ(run_dsd({"audio-dvd", project, at("dvd"), "--iso", at("dvd.iso")}), 0);
    EXPECT_TRUE(std::filesystem::exists(dir_ / "dvd" / "Album" / "Stereo" / "01 - song.dsf"));
    EXPECT_TRUE(std::filesystem::exists(at("dvd.iso")));
    EXPECT_EQ(run_dsd({"audio-dvd", project, at("dvd")}), 1) << "the files are there";
    EXPECT_EQ(run_dsd({"audio-dvd", project}), 1);
}

}  // namespace
}  // namespace dc::dub::cli
