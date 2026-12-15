// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/base/types.hpp>
#include <deckcast/formats/wav.hpp>
#include <deckcast/mastering/timecode.hpp>

#include <gtest/gtest.h>

#include <chrono>
#include <cmath>
#include <deque>
#include <filesystem>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "app_settings.hpp"
#include "cd_audio_page.hpp"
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

/// A painter that counts the calls, to paint the page without a window.
class CountingPainter final : public ui::Painter {
public:
    usize calls{0};  ///< The drawing calls.
    usize texts{0};  ///< The draw_text calls.

    /// Counts the call.
    void fill_rect(const ui::Rect& /*r*/, ui::Color /*color*/, f32 /*radius*/) override { ++calls; }
    /// Counts the call.
    void stroke_rect(const ui::Rect& /*r*/, const ui::Stroke& /*stroke*/, f32 /*radius*/) override { ++calls; }
    /// Counts the call.
    void fill_circle(ui::Point /*center*/, f32 /*radius*/, ui::Color /*color*/) override { ++calls; }
    /// Counts the call.
    void stroke_circle(ui::Point /*center*/, f32 /*radius*/, const ui::Stroke& /*stroke*/) override { ++calls; }
    /// Counts the call.
    void stroke_arc(ui::Point /*c*/, f32 /*r*/, f32 /*start*/, f32 /*sweep*/, const ui::Stroke& /*s*/) override {
        ++calls;
    }
    /// Counts the call.
    void stroke_line(ui::Point /*a*/, ui::Point /*b*/, const ui::Stroke& /*stroke*/) override { ++calls; }
    /// Counts the call.
    void fill_path(const ui::Path& /*path*/, ui::Color /*color*/) override { ++calls; }
    /// Counts the call.
    void stroke_path(const ui::Path& /*path*/, const ui::Stroke& /*stroke*/) override { ++calls; }
    /// Counts the call and the text.
    void draw_text(const ui::TextRun& /*run*/, ui::Point /*origin*/, ui::Color /*color*/) override {
        ++calls;
        ++texts;
    }
    /// Counts the call.
    void draw_image(const std::shared_ptr<const ui::Image>& /*image*/, const ui::Rect& /*dest*/,
                    const ui::ImageStyle& /*style*/) override {
        ++calls;
    }
    /// Does nothing.
    void push_clip(const ui::Rect& /*r*/) override {}
    /// Does nothing.
    void pop_clip() override {}
    /// Gives the drawing calls.
    [[nodiscard]] usize draw_count() const noexcept override { return calls; }
};

/// Writes a 16-bit 44.1 kHz stereo WAV file of a sine with a length in seconds.
void write_tone(const std::filesystem::path& file, f64 seconds, f64 hz) {
    formats::PcmAudio a;
    a.sample_rate = 44'100;
    a.channels = 2;
    const auto frames = static_cast<usize>(seconds * 44'100.0);
    a.samples.resize(frames * 2);
    for (usize i = 0; i < frames; ++i) {
        const auto v = static_cast<f32>(0.3 * std::sin(2.0 * 3.141592653589793 * hz * static_cast<f64>(i) / 44'100.0));
        a.samples[i * 2] = v;
        a.samples[i * 2 + 1] = v;
    }
    std::filesystem::create_directories(file.parent_path());
    ASSERT_TRUE(formats::write_wav(file, a, formats::SampleFormat::int16).ok());
}

/// The window parts that the page needs.
struct Fixture {
    test::TestDir dir;
    ui::Root root{ui::Theme::make(ui::Product::dub, ui::Mode::light)};
    Shell shell{root, {}, true};
    PostQueue posts;
    AppSettings settings;

    /// Waits for the worker and runs the posted results.
    void finish(CdAudioPage& page) {
        page.wait_for_worker();
        posts.drain();
    }

    /// Shows the page and lays out the window.
    void show() {
        shell.show(Page::create_audio_cd);
        root.layout({1400, 1100});
    }

    /// Sends a press, a drag and a release of the left button.
    void drag(ui::Point from, ui::Point to) {
        ui::PointerEvent e;
        e.type = ui::PointerType::down;
        e.button = ui::PointerButton::left;
        e.position = from;
        root.dispatch(e);
        e.type = ui::PointerType::move;
        e.button = ui::PointerButton::none;
        e.position = to;
        root.dispatch(e);
        e.type = ui::PointerType::up;
        e.button = ui::PointerButton::left;
        root.dispatch(e);
    }
};

/// Adds two files, drags an event, undoes and redoes by name, splits, sets fades and track data, changes the time
/// format and the disc length, saves the project and opens it again, and paints the page.
TEST(CdAudioPage, EditsTheDiscTimeline) {
    Fixture f;
    write_tone(f.dir.path() / "one.wav", 6.0, 440.0);
    write_tone(f.dir.path() / "two.wav", 5.0, 660.0);
    CdAudioPage page(f.root, f.shell, f.posts.poster(), f.settings);
    EXPECT_NE(page.status_text().find("Project Time Remaining: 01:14:00"), std::string::npos);

    page.add_files({f.dir.path() / "one.wav", f.dir.path() / "two.wav"});
    EXPECT_EQ(page.state(), CdAudioPage::State::busy);
    f.finish(page);
    ASSERT_EQ(page.state(), CdAudioPage::State::idle) << page.notice_text();
    auto& t = page.project().timeline();
    ASSERT_EQ(t.events().size(), 2U);
    ASSERT_EQ(page.track_model().row_count(), 2U);
    EXPECT_EQ(page.track_model().cell(0, 4), "one");
    EXPECT_EQ(page.track_model().cell(1, 1), "00:08:00");  // After 6 s of audio and the 2 s pause.
    EXPECT_EQ(page.undo_text(), "Undo Add Audio Files");

    // Drag the second event 200 pixels to the right on its layer.
    f.show();
    page.view().set_snap(false);
    page.view().set_zoom(1.0);
    page.view().set_scroll(0.0);
    const auto second = t.events()[1];
    const ui::Rect r = page.view().event_rect(second);
    const ui::Point from{r.x + r.width / 2.0f, r.y + r.height / 2.0f};
    f.drag(from, {from.x + 200.0f, from.y});
    ASSERT_NE(t.find_event(second.id), nullptr);
    EXPECT_EQ(t.find_event(second.id)->start, second.start + 200);
    EXPECT_EQ(page.undo_text(), "Undo Move Event");
    page.undo();
    EXPECT_EQ(t.find_event(second.id)->start, second.start);
    EXPECT_EQ(page.undo_text(), "Undo Add Audio Files");
    page.redo();
    EXPECT_EQ(t.find_event(second.id)->start, second.start + 200);

    // Split the first event at 3 s, and fade in the second half.
    page.view().set_cursor(3 * 75);
    page.view().select(CdSelection::none, 0);
    page.split_at_cursor();
    EXPECT_EQ(t.events().size(), 3U);
    EXPECT_EQ(page.undo_text(), "Undo Split Event");
    ASSERT_EQ(page.view().selection(), CdSelection::event);
    CdEventSettings s;
    s.gain_db = -3.0;
    s.fade_in = {mastering::FadeShape::smooth, 75};
    page.apply_event(s);
    const auto* part = t.find_event(page.view().selected_id());
    ASSERT_NE(part, nullptr);
    EXPECT_EQ(part->fade_in.length, 75);
    EXPECT_EQ(part->fade_in.shape, mastering::FadeShape::smooth);
    EXPECT_DOUBLE_EQ(part->gain_db, -3.0);
    EXPECT_EQ(page.undo_text(), "Undo Event Settings");
    page.add_effect("eq3", 2.0F, 0.0F, -1.0F);
    EXPECT_EQ(t.find_event(page.view().selected_id())->effects.size(), 1U);
    page.add_effect("no-such-effect");
    EXPECT_EQ(t.find_event(page.view().selected_id())->effects.size(), 1U);
    EXPECT_NE(page.notice_text().find("no-such-effect"), std::string::npos);

    // The track data of track 2, and an index marker in it.
    page.select_track_row(1);
    ASSERT_EQ(page.view().selection(), CdSelection::track);
    mastering::TrackData data;
    data.title = "Second";
    data.isrc = "USRC17607839";
    page.apply_track(data, 3 * 75);
    EXPECT_EQ(page.track_model().cell(1, 4), "Second");
    EXPECT_EQ(page.track_model().cell(1, 6), "USRC17607839");
    EXPECT_EQ(page.track_model().cell(1, 3), "00:03:00");
    page.view().set_cursor(t.tracks()[1].position + 75);
    page.add_index_marker();
    EXPECT_EQ(page.track_model().cell(1, 7), "2");

    // The disc length and the time format.
    auto disc = t.disc();
    disc.cd_minutes = 80;
    disc.title = "Tones";
    page.apply_disc(disc);
    EXPECT_NE(page.status_text().find("Project Time Remaining: 01:19:"), std::string::npos);
    page.set_time_format(mastering::TimeFormat::samples);
    EXPECT_EQ(page.track_model().cell(0, 1), "0");

    // Paint the page.
    CountingPainter painter;
    f.root.paint(painter);
    EXPECT_GT(painter.texts, 10U);

    // Save, start a new project and open the file again.
    const auto file = f.dir.path() / "tones.dubcd";
    page.save_project(f.dir.path() / "tones");
    EXPECT_TRUE(std::filesystem::exists(file)) << page.notice_text();
    EXPECT_NE(page.status_text().find("tones.dubcd"), std::string::npos);
    // File › Save writes to the same file after a change.
    page.view().set_cursor(75);
    page.add_index_marker();
    EXPECT_NE(page.status_text().find("(changed)"), std::string::npos) << page.notice_text();
    page.save();
    EXPECT_EQ(page.status_text().find("(changed)"), std::string::npos);
    page.new_project();
    EXPECT_TRUE(page.project().timeline().events().empty());
    page.open_project(file);
    f.finish(page);
    ASSERT_EQ(page.project().timeline().events().size(), 3U) << page.notice_text();
    EXPECT_EQ(page.track_model().cell(1, 4), "Second");
    EXPECT_EQ(page.project().timeline().disc().title, "Tones");
}

/// Plays with the null audio API and the shuttle, checks the clips, exports DDP, and prepares a burn.
TEST(CdAudioPage, PlaysChecksAndExports) {
    Fixture f;
    write_tone(f.dir.path() / "in" / "tone.wav", 5.0, 440.0);
    f.settings.output_dir = f.dir.path() / "out";
    CdAudioPage page(f.root, f.shell, f.posts.poster(), f.settings);
    page.set_audio_backend(audio::Backend::null);
    page.add_files({f.dir.path() / "in" / "tone.wav"});
    f.finish(page);
    ASSERT_EQ(page.project().timeline().events().size(), 1U) << page.notice_text();

    page.play();
    ASSERT_TRUE(page.playing()) << page.notice_text();
    const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (page.play_position() < 2000.0 && std::chrono::steady_clock::now() < until) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    EXPECT_GE(page.play_position(), 2000.0);
    page.set_rate(-1.0);
    page.pause();
    EXPECT_FALSE(page.playing());
    const f64 paused = page.play_position();
    EXPECT_GT(paused, 0.0);
    page.stop();
    EXPECT_LT(page.play_position(), 0.0);

    page.check_clips();
    f.finish(page);
    ASSERT_TRUE(page.last_clip_check().has_value()) << page.notice_text();
    EXPECT_EQ(page.last_clip_check()->clips, 0);
    EXPECT_NE(page.notice_text().find("No clipping found"), std::string::npos);

    page.export_ddp(f.dir.path() / "ddp");
    f.finish(page);
    ASSERT_TRUE(page.last_export().has_value()) << page.notice_text();
    EXPECT_FALSE(page.last_export()->files.empty());
    for (const auto& file : page.last_export()->files) {
        EXPECT_TRUE(std::filesystem::exists(file)) << file;
    }

    std::filesystem::path burned;
    page.set_burn_action([&](const std::filesystem::path& cue) { burned = cue; });
    page.burn();
    f.finish(page);
    EXPECT_EQ(burned, f.settings.output_dir / "Audio CD" / "disc.cue") << page.notice_text();
    EXPECT_TRUE(std::filesystem::exists(burned));
}

}  // namespace
}  // namespace dc::dub::app
