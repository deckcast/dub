// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/base/types.hpp>
#include <deckcast/formats/aiff.hpp>
#include <deckcast/formats/wav.hpp>

#include <gtest/gtest.h>

#include <cmath>
#include <deque>
#include <filesystem>
#include <fstream>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

#include "app_settings.hpp"
#include "convert_audio_page.hpp"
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

/// Writes a short 16-bit stereo WAV file of a sine.
void write_tone(const std::filesystem::path& file, u32 rate) {
    formats::PcmAudio a;
    a.sample_rate = rate;
    a.channels = 2;
    a.samples.resize(static_cast<usize>(rate / 5) * 2);
    for (usize i = 0; i < a.samples.size(); ++i) {
        a.samples[i] = static_cast<f32>(0.3 * std::sin(static_cast<f64>(i) * 0.05));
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

    /// Converts and waits for the result.
    void convert(ConvertAudioPage& page) {
        page.start_convert();
        page.wait_for_worker();
        posts.drain();
    }
};

/// Checks that a folder adds its audio files in name order, that the page converts them to AIFF in another folder,
/// and that a second conversion without "Replace files" reports the files that exist.
TEST(ConvertAudioPage, AddsAndConvertsFiles) {
    Fixture f;
    ConvertAudioPage page(f.root, f.shell, f.posts.poster(), f.settings);
    EXPECT_FALSE(page.can_convert());
    const auto in = f.dir.path() / "in";
    write_tone(in / "b.wav", 44'100);
    write_tone(in / "sub" / "a.wav", 48'000);
    std::ofstream(in / "notes.txt") << "not audio";
    page.add_files({in});
    ASSERT_EQ(page.files().size(), 2U);
    EXPECT_EQ(page.files()[0].filename(), "b.wav");
    EXPECT_EQ(page.files()[1].filename(), "a.wav");
    page.add_files({in / "b.wav"});
    EXPECT_EQ(page.files().size(), 2U);
    EXPECT_EQ(page.file_model().row_count(), 2U);

    page.choose_output(AudioOutput::aiff);
    page.choose_bits(24);
    page.choose_rate(48'000);
    page.set_output_folder(f.dir.path() / "out");
    EXPECT_EQ(f.settings.convert_audio_format, 3);
    EXPECT_EQ(f.settings.convert_audio_bits, 24);
    EXPECT_EQ(f.settings.convert_audio_rate, 48'000U);
    const auto s = page.current_settings();
    EXPECT_EQ(s.format, AudioOutput::aiff);
    EXPECT_EQ(s.output_dir, f.dir.path() / "out");
    ASSERT_TRUE(page.can_convert());
    f.convert(page);
    EXPECT_EQ(page.state(), ConvertAudioPage::State::idle);
    ASSERT_TRUE(page.last_report().has_value()) << page.notice_text();
    EXPECT_EQ(page.last_report()->failed(), 0U) << page.notice_text();
    const auto aiff = formats::read_aiff(f.dir.path() / "out" / "b.aiff");
    ASSERT_TRUE(aiff.ok()) << aiff.error().message;
    EXPECT_EQ(aiff.value().sample_rate, 48'000U);
    EXPECT_EQ(aiff.value().source_format, formats::SampleFormat::int24);
    EXPECT_EQ(page.file_model().cell(0, 3), "Done: b.aiff");
    EXPECT_NE(page.notice_text().find("2 files converted"), std::string::npos) << page.notice_text();

    f.convert(page);
    ASSERT_TRUE(page.last_report().has_value());
    EXPECT_EQ(page.last_report()->failed(), 2U);
    EXPECT_NE(page.notice_text().find("did not convert"), std::string::npos) << page.notice_text();
    page.set_overwrite(true);
    f.convert(page);
    EXPECT_EQ(page.last_report()->failed(), 0U);

    page.clear_files();
    EXPECT_TRUE(page.files().empty());
    EXPECT_FALSE(page.can_convert());
}

/// Checks that 32-bit float goes to WAV only, and the names of the audio files that a folder adds.
TEST(ConvertAudioPage, FloatOnlyToWav) {
    Fixture f;
    ConvertAudioPage page(f.root, f.shell, f.posts.poster(), f.settings);
    write_tone(f.dir.path() / "t.wav", 44'100);
    page.add_files({f.dir.path() / "t.wav"});
    page.choose_output(AudioOutput::flac);
    page.choose_bits(32);
    page.start_convert();
    EXPECT_EQ(page.state(), ConvertAudioPage::State::idle);
    EXPECT_NE(page.notice_text().find("32-bit float"), std::string::npos) << page.notice_text();

    EXPECT_TRUE(is_audio_file_name("x.FLAC"));
    EXPECT_TRUE(is_audio_file_name("x.dff"));
    EXPECT_FALSE(is_audio_file_name("x.cue"));
}

}  // namespace
}  // namespace dc::dub::app
