// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/dub/cdi_project.hpp>

#include <gtest/gtest.h>

#include <filesystem>

namespace dc::dub {
namespace {

/// Makes a valid project with two scenes and a hotspot on each.
CdiProject two_scenes() {
    CdiProject p;
    p.title = "DEMO";
    p.publisher = "Test";
    p.first_scene = "intro";
    CdiScene a;
    a.id = "intro";
    a.name = "Intro";
    a.picture = "intro.png";
    a.audio = "intro.wav";
    a.audio_format = {formats::CdiAudioLevel::b, true, false};
    a.on_end = {CdiActionKind::next, ""};
    a.transition = CdiTransition::dissolve;
    a.transition_ms = 500;
    a.hotspots.push_back({"start", {10, 20, 100, 40}, {CdiActionKind::go_to, "menu"}});
    CdiScene b;
    b.id = "menu";
    b.picture = "menu.png";
    b.coding = CdiPictureCoding::rl7;
    b.overlay = "buttons.png";
    b.overlay_coding = CdiPictureCoding::clut7;
    b.hold_ms = 3000;
    b.on_end = {CdiActionKind::quit, ""};
    b.hotspots.push_back({"back", {0, 0, 384, 280}, {CdiActionKind::previous, ""}});
    p.scenes = {a, b};
    return p;
}

/// Checks that a valid project has no issues.
TEST(CdiProject, ValidProjectHasNoIssues) {
    EXPECT_TRUE(validate_cdi_project(two_scenes()).empty());
}

/// Checks that each kind of problem is found.
TEST(CdiProject, FindsProblems) {
    auto p = two_scenes();
    p.title.clear();
    p.first_scene = "nope";
    p.scenes[1].id = "intro";
    p.scenes[0].hotspots[0].area = {300, 0, 100, 10};
    p.scenes[1].overlay_coding = CdiPictureCoding::dyuv;
    p.scenes[1].on_end = {CdiActionKind::go_to, "missing"};
    p.scenes[0].picture.clear();
    const auto issues = validate_cdi_project(p);
    EXPECT_GE(issues.size(), 7U);
    EXPECT_FALSE(valid_cdi_scene_id("Upper"));
    EXPECT_FALSE(valid_cdi_scene_id(""));
    EXPECT_FALSE(valid_cdi_scene_id("a_very_long_scene_id"));
    EXPECT_TRUE(valid_cdi_scene_id("scene_01"));
}

/// Checks that the NTSC screen is 240 lines, so a hotspot at line 250 is outside it.
TEST(CdiProject, NtscScreenIsShorter) {
    auto p = two_scenes();
    p.screen = CdiScreen::ntsc;
    p.scenes[0].hotspots[0].area = {0, 250, 10, 10};
    EXPECT_EQ(validate_cdi_project(p).size(), 2U);  // The hotspot, and the full-screen hotspot of "menu".
}

/// Checks that JSON keeps every field.
TEST(CdiProject, JsonRoundTrip) {
    const auto p = two_scenes();
    const auto text = cdi_project_to_json(p);
    auto back = cdi_project_from_json(text);
    ASSERT_TRUE(back.ok()) << back.error().message;
    EXPECT_EQ(back.value(), p);
}

/// Checks that bad files are refused and that missing keys keep defaults.
TEST(CdiProject, JsonErrorsAndDefaults) {
    EXPECT_FALSE(cdi_project_from_json("not json").ok());
    EXPECT_FALSE(cdi_project_from_json(R"({"format":"other"})").ok());
    EXPECT_FALSE(cdi_project_from_json(R"({"format":"deckcast-dub-cdi","version":99})").ok());
    auto p = cdi_project_from_json(
        R"({"format":"deckcast-dub-cdi","title":"X","scenes":[{"id":"a","coding":"bad","hold_ms":"x"}]})");
    ASSERT_TRUE(p.ok());
    ASSERT_EQ(p.value().scenes.size(), 1U);
    EXPECT_EQ(p.value().scenes[0].coding, CdiPictureCoding::dyuv);
    EXPECT_EQ(p.value().scenes[0].hold_ms, 0U);
    EXPECT_EQ(p.value().screen, CdiScreen::pal);
}

/// Checks save and load through a file.
TEST(CdiProject, SaveAndLoad) {
    const auto file = std::filesystem::temp_directory_path() / "dub_cdi_project_test.json";
    ASSERT_TRUE(save_cdi_project(two_scenes(), file).ok());
    auto back = load_cdi_project(file);
    std::filesystem::remove(file);
    ASSERT_TRUE(back.ok());
    EXPECT_EQ(back.value(), two_scenes());
    EXPECT_FALSE(load_cdi_project(file).ok());
}

}  // namespace
}  // namespace dc::dub
