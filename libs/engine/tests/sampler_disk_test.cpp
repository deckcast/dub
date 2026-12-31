// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <gtest/gtest.h>

#include <deckcast/base/types.hpp>
#include <deckcast/dub/disk_maker.hpp>
#include <deckcast/dub/fs_jobs.hpp>
#include <deckcast/formats/ensoniq_instrument.hpp>
#include <deckcast/formats/wav.hpp>
#include <deckcast/fs/block_source.hpp>
#include <deckcast/fs/ensoniq.hpp>

#include <cmath>
#include <filesystem>
#include <memory>
#include <numbers>
#include <span>
#include <string>
#include <vector>

#include "test_dir.hpp"

namespace dc::dub {
namespace {

using test::write_file;

/// The tone of the test sounds in Hz.
constexpr f64 kTone = 440.0;

/// Makes a WAV file with a tone. A stereo file has the tone at two times the level on the left, and silence on the
/// right, so the mix has the same level as a mono file.
/// @param info Gives the rate, the loop and the root key.
std::vector<u8> tone_wav(f64 seconds, u16 channels, const formats::SampleInfo& info) {
    formats::PcmAudio audio;
    audio.sample_rate = info.sample_rate;
    audio.channels = channels;
    const auto frames = static_cast<usize>(seconds * info.sample_rate);
    for (usize i = 0; i < frames; ++i) {
        const f64 phase = 2.0 * std::numbers::pi * kTone * static_cast<f64>(i) / info.sample_rate;
        const auto value = static_cast<f32>(0.4 * std::sin(phase));
        audio.samples.push_back(channels == 2 ? 2.0F * value : value);
        if (channels == 2) {
            audio.samples.push_back(0.0F);
        }
    }
    auto wav = sample_wav_bytes(audio, info);
    EXPECT_TRUE(wav.ok());
    return wav.value();
}

/// Gives the facts of a sound with a loop.
formats::SampleInfo looped(u32 rate, u64 start, u64 end, u8 key) {
    formats::SampleInfo info;
    info.sample_rate = rate;
    info.loop = true;
    info.loop_start = start;
    info.loop_end = end;
    info.root_key = key;
    return info;
}

/// A sound that a test read back from an image.
struct ReadSound {
    std::string name;           ///< The name of the WAV file.
    formats::PcmAudio audio;    ///< The audio.
    formats::SampleInfo facts;  ///< The root key and the loop.
};

/// Reads the WAV files in a folder of an image file with the image browser, as a user sees them.
std::vector<ReadSound> read_sounds(const std::filesystem::path& image, const std::string& folder = "") {
    std::vector<ReadSound> out;
    auto browser = open_image_browser(image);
    EXPECT_TRUE(browser.ok()) << browser.error().message;
    if (!browser.ok()) {
        return out;
    }
    const auto entries = browser.value()->list(folder.empty() ? "/" : folder).value();
    for (const auto& e : entries) {
        if (e.folder) {
            auto inner = read_sounds(image, folder + "/" + e.name);
            out.insert(out.end(), inner.begin(), inner.end());
        } else if (e.name.ends_with(".wav")) {
            std::vector<u8> wav(static_cast<usize>(e.size));
            EXPECT_TRUE(browser.value()->read(folder + "/" + e.name, 0, wav).ok());
            ReadSound sound{e.name, formats::decode_wav(std::as_bytes(std::span(wav))).value(), {}};
            static_cast<void>(read_wav_sampler_chunk(wav, sound.facts));
            out.push_back(std::move(sound));
        }
    }
    return out;
}

/// Gives the level of the test tone in audio, from a correlation with a sine and a cosine.
/// @param frames The count of samples to use from the start.
f64 tone_level(const formats::PcmAudio& audio, usize frames) {
    f64 s = 0;
    f64 c = 0;
    for (usize i = 0; i < frames; ++i) {
        const f64 phase = 2.0 * std::numbers::pi * kTone * static_cast<f64>(i) / audio.sample_rate;
        s += audio.samples[i] * std::sin(phase);
        c += audio.samples[i] * std::cos(phase);
    }
    return 2.0 * std::sqrt(s * s + c * c) / static_cast<f64>(frames);
}

/// Makes a disk from sources, writes it to a file and gives the notes.
std::vector<std::string> make_disk(const std::string& system, const std::string& format,
                                   const std::vector<std::filesystem::path>& sources,
                                   const std::filesystem::path& image) {
    const auto* maker = find_disk_maker(system);
    std::vector<std::string> notes;
    auto files = maker->gather(sources);
    EXPECT_TRUE(files.ok()) << files.error().message;
    if (files.ok()) {
        DiskMakeRequest request;
        request.format = format;
        request.files = std::move(files).value();
        auto made = make_disk_image_file(*maker, request, image, true, &notes);
        EXPECT_TRUE(made.ok()) << format << ": " << made.error().message;
    }
    return notes;
}

/// Each format of each sampler takes a mono and a stereo WAV file. The image gives back the tone with its level, and
/// the loop at the same time. The root key stays, but a CMI has one tuning and a kit has one key for each sound.
TEST(SamplerDisk, KeepsTheSoundInEachFormat) {
    test::TestDir dir;
    write_file(dir.path() / "Mono.wav", tone_wav(0.5, 1, looped(48000, 9600, 19199, 57)));
    write_file(dir.path() / "Stereo.wav", tone_wav(0.5, 2, looped(22050, 4410, 8819, 57)));
    for (const auto* maker : disk_makers().subspan(5)) {
        for (const auto& format : maker->formats()) {
            const std::string name(format.name);
            const auto image = dir.path() / (name + ".img");
            const auto notes = make_disk(std::string(maker->system()), name,
                                         {dir.path() / "Mono.wav", dir.path() / "Stereo.wav"}, image);
            EXPECT_TRUE(notes.empty()) << name << ": " << notes.front();
            const auto sounds = read_sounds(image);
            ASSERT_EQ(sounds.size(), 2U) << name;
            for (usize i = 0; i < 2; ++i) {
                const auto& s = sounds[i];
                const auto rate = static_cast<f64>(s.audio.sample_rate);
                // The clock divider of an Ensoniq gives 48005 Hz for 48000 Hz.
                EXPECT_LE(s.audio.sample_rate, 48005U) << name;
                EXPECT_NE(s.name.find(i == 0 ? "MONO" : "STEREO"), std::string::npos) << name << s.name;
                EXPECT_NEAR(tone_level(s.audio, static_cast<usize>(rate * 0.49)), 0.4, 0.02) << name;
                ASSERT_TRUE(s.facts.loop) << name;
                // A CMI loop has whole segments of 128 samples. Other loops move by the rounding of the rate and the
                // points.
                const f64 limit = maker->system() == "fairlight" ? 64.0 / rate : 2.5 / rate;
                EXPECT_NEAR(static_cast<f64>(s.facts.loop_start) / rate, 0.2, limit) << name;
                EXPECT_NEAR(static_cast<f64>(s.facts.loop_end + 1) / rate, 0.4, limit) << name;
                const int key = maker->system() == "fairlight" ? 45
                                : name.ends_with("-kit")       ? 36 + static_cast<int>(i)
                                                               : 57;
                EXPECT_EQ(int{s.facts.root_key}, key) << name;
            }
        }
    }
}

/// Puts the sounds of an Akai disk, a Fairlight disk and a folder on one Ensoniq disk. The folder also holds a text
/// file, which is left out.
TEST(SamplerDisk, CombinesTheSoundsOfDisks) {
    test::TestDir dir;
    const auto info = looped(30000, 100, 2999, 60);
    write_file(dir.path() / "Bass.wav", tone_wav(0.2, 1, info));
    write_file(dir.path() / "Bell.wav", tone_wav(0.2, 1, info));
    std::filesystem::create_directories(dir.path() / "more" / "deep");
    write_file(dir.path() / "more" / "deep" / "Voice.wav", tone_wav(0.2, 1, info));
    write_file(dir.path() / "more" / "notes.txt", {'h', 'i'});
    make_disk("akai", "s1000-hd", {dir.path() / "Bass.wav"}, dir.path() / "akai.img");
    make_disk("fairlight", "cmi-ds", {dir.path() / "Bell.wav"}, dir.path() / "cmi.img");
    make_disk("ensoniq", "eps", {dir.path() / "akai.img", dir.path() / "cmi.img", dir.path() / "more"},
              dir.path() / "eps.img");
    const auto sounds = read_sounds(dir.path() / "eps.img");
    ASSERT_EQ(sounds.size(), 3U);
    const std::vector<std::string> names{"BASS", "BELL", "VOICE"};
    const std::vector<int> keys{60, 45, 60};
    for (usize i = 0; i < 3; ++i) {
        EXPECT_NE(sounds[i].name.find(names[i]), std::string::npos) << sounds[i].name;
        EXPECT_NEAR(tone_level(sounds[i].audio, 2000), 0.4, 0.03) << names[i];
        EXPECT_EQ(int{sounds[i].facts.root_key}, keys[i]);
    }
}

/// Names lose the characters that the sampler does not have, and sounds with the same name get a number.
TEST(SamplerDisk, GivesEachSoundItsOwnName) {
    test::TestDir dir;
    formats::SampleInfo info;
    info.sample_rate = 14080;
    DiskMakeRequest request;
    const auto wav = tone_wav(0.1, 1, info);
    for (const char* name : {"01 Big_Strings Low.wav", "Big Strings High.wav", "808.wav", "808 .wav"}) {
        request.files.push_back({name, false, wav});
    }
    const auto image = dir.path() / "cmi.img";
    ASSERT_TRUE(make_disk_image_file(*find_disk_maker("fairlight"), request, image, false).ok());
    std::vector<std::string> names;
    for (const auto& s : read_sounds(image)) {
        names.push_back(s.name);
    }
    EXPECT_EQ(names, (std::vector<std::string>{"BIGSTRI2.VC.wav", "BIGSTRIN.VC.wav", "SOUND.VC.wav", "SOUND2.VC.wav"}));
}

/// A sound that is too long for a CMI voice is cut, and the notes say so. Its loop is outside the voice then.
TEST(SamplerDisk, TellsWhatItCuts) {
    test::TestDir dir;
    write_file(dir.path() / "Pad.wav", tone_wav(3.0, 1, looped(44100, 88200, 130000, 60)));
    const auto notes = make_disk("fairlight", "cmi-ss", {dir.path() / "Pad.wav"}, dir.path() / "cmi.img");
    ASSERT_EQ(notes.size(), 2U);
    EXPECT_NE(notes[0].find("cut from 3.00 s to 1.16 s"), std::string::npos) << notes[0];
    EXPECT_NE(notes[1].find("lost its loop"), std::string::npos) << notes[1];
    EXPECT_FALSE(read_sounds(dir.path() / "cmi.img").at(0).facts.loop);
}

/// Refuses files without sounds and sounds that do not fit, with the name of the file.
TEST(SamplerDisk, Refuses) {
    test::TestDir dir;
    const auto& akai = *find_disk_maker("akai");
    write_file(dir.path() / "notes.txt", {'h', 'i'});
    std::filesystem::create_directories(dir.path() / "empty");
    EXPECT_EQ(akai.gather(std::vector{dir.path() / "notes.txt"}).error().code, ErrorCode::unsupported);
    EXPECT_EQ(akai.gather(std::vector{dir.path() / "empty"}).error().code, ErrorCode::not_found);
    EXPECT_FALSE(akai.gather(std::vector{dir.path() / "missing.wav"}).ok());
    DiskMakeRequest request;
    request.files = {{"broken.wav", false, {1, 2, 3}}};
    auto broken = akai.make(request);
    ASSERT_FALSE(broken.ok());
    EXPECT_NE(broken.error().message.find("broken.wav"), std::string::npos) << broken.error().message;
    formats::SampleInfo info;
    info.sample_rate = 44100;
    request.files = {{"long.wav", false, tone_wav(20.0, 1, info)}};
    EXPECT_EQ(akai.make(request).error().code, ErrorCode::invalid_argument);
}

/// An empty request makes a disk without files on each format, for a sampler to save to.
TEST(SamplerDisk, MakesEmptyDisks) {
    for (const auto* maker : disk_makers().subspan(5)) {
        for (const auto& format : maker->formats()) {
            DiskMakeRequest request;
            request.format = std::string(format.name);
            auto made = maker->make(request);
            EXPECT_TRUE(made.ok()) << format.name << ": " << made.error().message;
        }
    }
}

}  // namespace
}  // namespace dc::dub
