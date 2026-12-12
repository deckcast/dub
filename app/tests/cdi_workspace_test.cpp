// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <deckcast/base/types.hpp>
#include <deckcast/formats/wav.hpp>
#include <deckcast/ui/image.hpp>

#include <gtest/gtest.h>

#include <cmath>
#include <deque>
#include <filesystem>
#include <functional>
#include <mutex>
#include <numbers>
#include <system_error>

#include "cdi_workspace.hpp"

namespace dc::dub::app {
namespace {

/// A queue of posted functions that the test runs on its own thread, as the event loop does.
class Posts {
public:
    /// Gives the post function of the queue.
    CdiWorkspace::Poster poster() {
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

/// Makes a folder with two pictures (red and blue PNG files) and a one-second tone.
std::filesystem::path make_media() {
    const auto dir = std::filesystem::temp_directory_path() / "dub_test_cdi_workspace";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    std::filesystem::create_directories(dir);
    for (const auto& [name, color] :
         {std::pair{"red.png", ui::Color{220, 30, 30, 255}}, std::pair{"blue.png", ui::Color{30, 30, 220, 255}}}) {
        ui::Image img;
        img.width = 64;
        img.height = 48;
        img.pixels.assign(64 * 48, color);
        EXPECT_TRUE(ui::write_png(img, dir / name).ok());
    }
    formats::PcmAudio tone;
    tone.sample_rate = 44100;
    tone.channels = 1;
    tone.samples.resize(44100);
    for (usize i = 0; i < tone.samples.size(); ++i) {
        tone.samples[i] = 0.3F * static_cast<f32>(std::sin(2 * std::numbers::pi * 440 * static_cast<f64>(i) / 44100));
    }
    EXPECT_TRUE(formats::write_wav(dir / "tone.wav", tone, formats::SampleFormat::int16).ok());
    return dir;
}

/// Makes a project of two scenes: red with the tone and a hotspot to blue, then blue.
CdiProject two_scenes() {
    CdiProject p;
    p.title = "WS_TEST";
    p.first_scene = "red";
    CdiScene red;
    red.id = "red";
    red.picture = "red.png";
    red.audio = "tone.wav";
    red.hotspots.push_back({"go", {0, 0, 100, 100}, {CdiActionKind::go_to, "blue"}});
    CdiScene blue;
    blue.id = "blue";
    blue.picture = "blue.png";
    blue.coding = CdiPictureCoding::clut7;
    blue.hold_ms = 500;
    p.scenes = {red, blue};
    return p;
}

/// Checks the scene commands: new, add, move and remove.
TEST(CdiWorkspace, EditsTheSceneList) {
    ui::Root root(ui::Theme::make(ui::Product::dub, ui::Mode::light));
    ui::Stack page;
    Posts posts;
    CdiWorkspace ws(root, page, posts.poster());
    ASSERT_EQ(ws.project().scenes.size(), 1U);
    EXPECT_EQ(ws.scene_model().rows().size(), 1U);
    ws.add_scene();
    ASSERT_EQ(ws.project().scenes.size(), 2U);
    EXPECT_EQ(ws.project().scenes[1].id, "scene2");
    EXPECT_EQ(ws.selected_scene(), 1U);
    ws.move_scene(-1);
    EXPECT_EQ(ws.project().scenes[0].id, "scene2");
    EXPECT_EQ(ws.selected_scene(), 0U);
    ws.add_hotspot();
    EXPECT_EQ(ws.project().scenes[0].hotspots.size(), 1U);
    ws.remove_scene();
    ASSERT_EQ(ws.project().scenes.size(), 1U);
    EXPECT_EQ(ws.project().scenes[0].id, "scene1");
    ws.remove_scene();  // The last scene stays.
    EXPECT_EQ(ws.project().scenes.size(), 1U);
}

/// Saves and opens a project, compiles it, plays it in the preview, clicks a hotspot, and makes
/// the BIN and CUE files.
TEST(CdiWorkspace, CompilesPreviewsAndMakesADisc) {
    const auto dir = make_media();
    ui::Root root(ui::Theme::make(ui::Product::dub, ui::Mode::light));
    ui::Stack page;
    Posts posts;
    CdiWorkspace ws(root, page, posts.poster());

    // Without pictures, the preview does not start and the message names the problem.
    ws.start_preview();
    ws.wait_for_worker();
    posts.drain();
    EXPECT_NE(ws.message().find("Fix these problems"), std::string::npos) << ws.message();
    EXPECT_EQ(ws.preview_view().preview(), nullptr);

    ws.set_project(two_scenes(), {});
    ASSERT_TRUE(ws.save_project(dir / "title.dcdi").ok());
    ws.new_project();
    ASSERT_TRUE(ws.open_project(dir / "title.dcdi").ok());
    EXPECT_EQ(ws.project(), two_scenes());

    ws.start_preview();
    ws.wait_for_worker();
    posts.drain();
    auto* preview = ws.preview_view().preview();
    ASSERT_NE(preview, nullptr) << ws.message();
    EXPECT_EQ(preview->scene(), 0U);
    ASSERT_NE(ws.preview_view().image(), nullptr);
    EXPECT_EQ(ws.preview_view().image()->width, 384);
    const auto red = ws.preview_view().image()->at(192, 140);
    EXPECT_GT(red.r, 150);
    EXPECT_LT(red.b, 100);

    EXPECT_TRUE(ws.preview_view().click_picture(50, 50));
    EXPECT_EQ(preview->scene(), 1U);

    ws.make_disc(dir / "title.bin");
    ws.wait_for_worker();
    posts.drain();
    EXPECT_TRUE(std::filesystem::exists(dir / "title.bin")) << ws.message();
    EXPECT_TRUE(std::filesystem::exists(dir / "title.cue"));
    EXPECT_NE(ws.message().find("Wrote title.bin"), std::string::npos) << ws.message();
}

}  // namespace
}  // namespace dc::dub::app
