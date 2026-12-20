// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "test_dir.hpp"

#include <deckcast/dub/dvd_encode.hpp>

#include <gtest/gtest.h>

#include <fstream>

namespace dc::dub {
namespace {

/// Writes a 24-bit BMP file of one colour.
void write_bmp(const std::filesystem::path& file, u32 width, u32 height, u8 r, u8 g, u8 b) {
    const u32 row = (width * 3 + 3) & ~3U;
    const u32 size = 54 + row * height;
    std::vector<u8> bytes(size, 0);
    /// Stores a little-endian value of n bytes.
    auto put = [&bytes](usize at, u32 value, int n) {
        for (int i = 0; i < n; ++i) {
            bytes[at + static_cast<usize>(i)] = static_cast<u8>(value >> (8 * i));
        }
    };
    bytes[0] = 'B';
    bytes[1] = 'M';
    put(2, size, 4);
    put(10, 54, 4);
    put(14, 40, 4);
    put(18, width, 4);
    put(22, height, 4);
    put(26, 1, 2);
    put(28, 24, 2);
    put(34, row * height, 4);
    for (u32 y = 0; y < height; ++y) {
        for (u32 x = 0; x < width; ++x) {
            u8* p = &bytes[54 + static_cast<usize>(y) * row + x * 3];
            p[0] = b;
            p[1] = g;
            p[2] = r;
        }
    }
    std::ofstream(file, std::ios::binary)
        .write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
}

/// Names the output files from 1 with two digits.
TEST(DvdEncode, NamesTheTitleFiles) {
    EXPECT_EQ(dvd_title_file_name(0), "TITLE_01.mpg");
    EXPECT_EQ(dvd_title_file_name(11), "TITLE_12.mpg");
}

/// Maps the standard and the aspect, and copies the parts with full paths.
TEST(DvdEncode, MapsTheProject) {
    auto project = dvd::new_project("Trip", dvd::VideoStandard::pal, dvd::Aspect::widescreen);
    const u64 id = dvd::add_slideshow(project, "Slides", {"a.png", "/pictures/b.png"});
    auto* title = project.find_title(id);
    ASSERT_NE(title, nullptr);
    title->music = "song.flac";
    title->clips[0].duration = 2 * dvd::kTicksPerSecond;
    title->crossfade = 0;

    const auto format = dvd_video_format(project, {5000, 224});
    EXPECT_EQ(format.system, media::TvSystem::pal);
    EXPECT_TRUE(format.widescreen);
    EXPECT_EQ(format.video_kbps, 5000U);
    EXPECT_EQ(format.audio_kbps, 224U);

    const auto source = dvd_title_source(*title, "/home/me/dvd");
    ASSERT_EQ(source.clips.size(), 2U);
    EXPECT_EQ(source.clips[0].kind, media::DvdClip::Kind::picture);
    EXPECT_EQ(source.clips[0].path, std::filesystem::path("/home/me/dvd") / "a.png");
    EXPECT_EQ(source.clips[0].duration, 2 * dvd::kTicksPerSecond);
    EXPECT_EQ(source.clips[1].path, std::filesystem::path("/pictures/b.png"));
    EXPECT_EQ(source.music, std::filesystem::path("/home/me/dvd") / "song.flac");
    EXPECT_EQ(source.crossfade, 0);
}

/// Chooses a lower rate for a longer disc and keeps the rate in its range.
TEST(DvdEncode, FitsTheRateToTheDisc) {
    const s64 hour = 3600 * dvd::kTicksPerSecond;
    const u32 one_hour = fit_video_kbps(hour, dvd::DiscSize::dvd5, 192);
    const u32 two_hours = fit_video_kbps(2 * hour, dvd::DiscSize::dvd5, 192);
    EXPECT_EQ(one_hour, kDvdMaxVideoKbps);  // 4.7 GB holds one hour at the highest rate.
    EXPECT_LT(two_hours, one_hour);
    EXPECT_NEAR(static_cast<double>(two_hours), 4700.0, 200.0);
    EXPECT_GT(fit_video_kbps(2 * hour, dvd::DiscSize::dvd9, 192), two_hours);
    EXPECT_EQ(fit_video_kbps(20 * hour, dvd::DiscSize::dvd5, 192), kDvdMinVideoKbps);
    EXPECT_EQ(fit_video_kbps(0, dvd::DiscSize::dvd5, 192), kDvdMaxVideoKbps);
}

/// Refuses a project without titles, an empty title, a bad rate and a video that cannot be read.
TEST(DvdEncode, RefusesBadProjects) {
    test::TestDir dir;
    auto project = dvd::new_project("Empty", dvd::VideoStandard::ntsc, dvd::Aspect::standard);
    EXPECT_FALSE(plan_dvd_encode(project, dir.path(), dir.path() / "out", {}).ok());

    const u64 id = dvd::add_slideshow(project, "Slides", {"a.bmp"});
    EXPECT_FALSE(plan_dvd_encode(project, dir.path(), dir.path() / "out", {12000, 192}).ok());
    project.find_title(id)->clips.clear();
    EXPECT_FALSE(plan_dvd_encode(project, dir.path(), dir.path() / "out", {}).ok());

    dvd::add_video_title(project, "Missing", "missing.mpg");
    project.titles.erase(project.titles.begin());
    EXPECT_FALSE(plan_dvd_encode(project, dir.path(), dir.path() / "out", {}).ok());
}

/// Encodes two slideshow titles into two files, with the progress of both and the automatic rate.
TEST(DvdEncode, EncodesAllTitles) {
    test::TestDir dir;
    write_bmp(dir.path() / "red.bmp", 64, 48, 255, 0, 0);
    write_bmp(dir.path() / "blue.bmp", 48, 64, 0, 0, 255);
    auto project = dvd::new_project("Two", dvd::VideoStandard::ntsc, dvd::Aspect::standard);
    for (const char* name : {"One", "Two"}) {
        const u64 id = dvd::add_slideshow(project, name, {"red.bmp", "blue.bmp"});
        auto* title = project.find_title(id);
        title->slide_time = dvd::kTicksPerSecond / 2;
        title->crossfade = dvd::kTicksPerSecond / 5;
    }

    auto plan = plan_dvd_encode(project, dir.path(), dir.path() / "out", {});
    ASSERT_TRUE(plan.ok()) << plan.error().message;
    EXPECT_EQ(plan.value().format.video_kbps, kDvdMaxVideoKbps);
    ASSERT_EQ(plan.value().titles.size(), 2U);
    EXPECT_EQ(plan.value().duration, 2 * dvd::kTicksPerSecond);

    std::vector<DvdProjectProgress> steps;
    auto outputs = encode_dvd_plan(plan.value(), [&](const DvdProjectProgress& p) { steps.push_back(p); });
    ASSERT_TRUE(outputs.ok()) << outputs.error().message;
    ASSERT_EQ(outputs.value().size(), 2U);
    for (usize i = 0; i < 2; ++i) {
        const auto& out = outputs.value()[i];
        EXPECT_EQ(out.file, dir.path() / "out" / dvd_title_file_name(i));
        EXPECT_GT(std::filesystem::file_size(out.file), 0U);
        EXPECT_EQ(std::filesystem::file_size(out.file) % 2048, 0U);
        EXPECT_EQ(out.report.clip_starts.size(), 2U);
        EXPECT_EQ(out.report.frames, 30);  // 2 × 0.5 s of NTSC, rounded to frames.
    }
    ASSERT_FALSE(steps.empty());
    EXPECT_EQ(steps.back().title, 2U);
    EXPECT_EQ(steps.back().done, steps.back().total);
    for (usize i = 1; i < steps.size(); ++i) {
        EXPECT_GE(steps[i].done, steps[i - 1].done);
    }

    std::atomic<bool> cancel{true};
    auto stopped = encode_dvd_plan(plan.value(), {}, &cancel);
    ASSERT_FALSE(stopped.ok());
    EXPECT_EQ(stopped.error().code, ErrorCode::conflict);
}

}  // namespace
}  // namespace dc::dub
