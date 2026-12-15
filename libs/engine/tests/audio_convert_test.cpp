// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/dub/audio_convert.hpp>
#include <deckcast/formats/aiff.hpp>
#include <deckcast/formats/dsd.hpp>
#include <deckcast/formats/wav.hpp>
#include <deckcast/media/decoder.hpp>
#include <deckcast/tags/tags.hpp>

#include <gtest/gtest.h>

#include "test_dir.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <string>
#include <vector>

namespace dc::dub {
namespace {

using test::TestDir;

/// Gives stereo PCM of a 1 kHz sine at half scale on the left and a 500 Hz sine on the right.
formats::PcmAudio sine(u32 rate, f64 seconds, formats::SampleFormat format) {
    formats::PcmAudio a;
    a.sample_rate = rate;
    a.channels = 2;
    a.source_format = format;
    const auto frames = static_cast<usize>(seconds * rate);
    a.samples.resize(frames * 2);
    for (usize i = 0; i < frames; ++i) {
        const f64 t = static_cast<f64>(i) / rate;
        a.samples[i * 2] = static_cast<f32>(0.5 * std::sin(2 * std::numbers::pi * 1000 * t));
        a.samples[i * 2 + 1] = static_cast<f32>(0.25 * std::sin(2 * std::numbers::pi * 500 * t));
    }
    return a;
}

/// Gives the RMS of the difference of two signals over the frames from start to end, after a shift of the second.
f64 difference_rms(const formats::PcmAudio& a, const formats::PcmAudio& b, usize start, usize end) {
    f64 sum = 0;
    usize n = 0;
    for (usize i = start * 2; i < end * 2 && i < a.samples.size() && i < b.samples.size(); ++i) {
        const f64 d = static_cast<f64>(a.samples[i]) - static_cast<f64>(b.samples[i]);
        sum += d * d;
        ++n;
    }
    return n == 0 ? 1.0 : std::sqrt(sum / static_cast<f64>(n));
}

/// Checks the names, the extensions and the parsers.
TEST(AudioConvert, NamesAndKeys) {
    for (const auto o : kAudioOutputs) {
        ASSERT_TRUE(parse_audio_output(audio_output_key(o)).ok()) << audio_output_key(o);
        EXPECT_EQ(parse_audio_output(audio_output_key(o)).value(), o);
        EXPECT_EQ(audio_output_extension(o)[0], '.');
    }
    EXPECT_EQ(parse_audio_output("dff").value(), AudioOutput::dsdiff);
    EXPECT_FALSE(parse_audio_output("wma").ok());
    EXPECT_EQ(parse_audio_dither("shaped").value(), AudioDither::shaped);
    EXPECT_FALSE(parse_audio_dither("loud").ok());
    EXPECT_TRUE(is_lossless_pcm(AudioOutput::aiff));
    EXPECT_FALSE(is_lossless_pcm(AudioOutput::mp3));
    EXPECT_TRUE(is_dsd_output(AudioOutput::dsf));
    EXPECT_TRUE(can_write(AudioOutput::wav));
    EXPECT_TRUE(can_write(AudioOutput::flac));

    AudioConvertSettings s;
    s.format = AudioOutput::wav;
    EXPECT_EQ(audio_output_path("/music/a.flac", s), std::filesystem::path("/music/a.wav"));
    s.output_dir = "/out";
    EXPECT_EQ(audio_output_path("/music/a.flac", s), std::filesystem::path("/out/a.wav"));
}

/// Converts a 24-bit WAV file to 16-bit FLAC with dither, to AIFF, and to 32-bit float WAV, and reads each output.
TEST(AudioConvert, PcmFormats) {
    TestDir dir;
    const auto in = dir.path() / "tone.wav";
    const auto source = sine(48'000, 1.0, formats::SampleFormat::int24);
    ASSERT_TRUE(formats::write_wav(in, source, formats::SampleFormat::int24).ok());

    AudioConvertSettings s;
    s.inputs = {in};
    s.output_dir = dir.path() / "out";
    s.format = AudioOutput::flac;
    s.bits = 16;
    auto report = convert_audio(s);
    ASSERT_TRUE(report.ok()) << report.error().message;
    ASSERT_EQ(report.value().files.size(), 1U);
    const auto flac = report.value().files.front();
    ASSERT_TRUE(flac.ok) << flac.error;
    EXPECT_EQ(flac.bits, 16);
    EXPECT_EQ(flac.sample_rate, 48'000U);
    auto back = media::decode_file(flac.output);
    ASSERT_TRUE(back.ok()) << back.error().message;
    EXPECT_EQ(back.value().frames(), source.frames());
    EXPECT_LT(difference_rms(source, back.value(), 0, source.frames()), 1e-4);

    s.format = AudioOutput::aiff;
    s.bits = 0;
    report = convert_audio(s);
    ASSERT_TRUE(report.ok());
    ASSERT_TRUE(report.value().files.front().ok) << report.value().files.front().error;
    EXPECT_EQ(report.value().files.front().bits, 24);
    auto aiff = formats::read_aiff(report.value().files.front().output);
    ASSERT_TRUE(aiff.ok()) << aiff.error().message;
    EXPECT_EQ(aiff.value().source_format, formats::SampleFormat::int24);
    EXPECT_LT(difference_rms(source, aiff.value(), 0, source.frames()), 1e-6);

    s.format = AudioOutput::wav;
    s.bits = 32;
    s.sample_rate = 44'100;
    report = convert_audio(s);
    ASSERT_TRUE(report.ok());
    ASSERT_TRUE(report.value().files.front().ok) << report.value().files.front().error;
    auto wav = formats::read_wav(report.value().files.front().output);
    ASSERT_TRUE(wav.ok());
    EXPECT_EQ(wav.value().sample_rate, 44'100U);
    EXPECT_EQ(wav.value().source_format, formats::SampleFormat::float32);
    EXPECT_NEAR(static_cast<f64>(wav.value().frames()), 44'100.0, 64.0);

    // The file exists now: without overwrite it fails, and the report tells it.
    report = convert_audio(s);
    ASSERT_TRUE(report.ok());
    EXPECT_EQ(report.value().failed(), 1U);
    EXPECT_NE(report.value().files.front().error.find("exists"), std::string::npos);

    // AIFF does not take float samples.
    s.format = AudioOutput::aiff;
    s.overwrite = true;
    report = convert_audio(s);
    ASSERT_TRUE(report.ok());
    EXPECT_EQ(report.value().failed(), 1U);
}

/// Converts PCM to DSF and the DSF file back to PCM, and DSF to DSDIFF without a change of the samples.
TEST(AudioConvert, DsdBothWays) {
    TestDir dir;
    const auto in = dir.path() / "tone.wav";
    const auto source = sine(88'200, 0.5, formats::SampleFormat::int24);
    ASSERT_TRUE(formats::write_wav(in, source, formats::SampleFormat::int24).ok());

    AudioConvertSettings s;
    s.inputs = {in};
    s.format = AudioOutput::dsf;
    auto report = convert_audio(s);
    ASSERT_TRUE(report.ok()) << report.error().message;
    const auto dsf = report.value().files.front();
    ASSERT_TRUE(dsf.ok) << dsf.error;
    EXPECT_EQ(dsf.sample_rate, formats::kDsd64Rate);
    auto dsd = formats::read_dsd(dsf.output);
    ASSERT_TRUE(dsd.ok()) << dsd.error().message;
    EXPECT_EQ(dsd.value().channel_count(), 2U);
    EXPECT_EQ(dsd.value().samples, source.frames() * 32);

    // DSF to WAV at 88.2 kHz gives the sine back, at the gain of the converters of core.
    AudioConvertSettings back;
    back.inputs = {dsf.output};
    back.format = AudioOutput::wav;
    back.bits = 32;
    back.output_dir = dir.path() / "back";
    report = convert_audio(back);
    ASSERT_TRUE(report.ok());
    ASSERT_TRUE(report.value().files.front().ok) << report.value().files.front().error;
    auto pcm = formats::read_wav(report.value().files.front().output);
    ASSERT_TRUE(pcm.ok());
    EXPECT_EQ(pcm.value().sample_rate, 88'200U);
    f64 peak = 0;
    for (usize i = 8000; i < 30000 && i < pcm.value().frames(); ++i) {
        peak = std::max(peak, std::abs(static_cast<f64>(pcm.value().samples[i * 2])));
    }
    EXPECT_NEAR(peak, 0.5, 0.05);

    // DSF to DSDIFF at the same rate copies the samples.
    AudioConvertSettings copy;
    copy.inputs = {dsf.output};
    copy.format = AudioOutput::dsdiff;
    copy.output_dir = dir.path() / "dff";
    report = convert_audio(copy);
    ASSERT_TRUE(report.ok());
    ASSERT_TRUE(report.value().files.front().ok) << report.value().files.front().error;
    auto dff = formats::read_dsd(report.value().files.front().output);
    ASSERT_TRUE(dff.ok());
    EXPECT_EQ(dff.value().samples, dsd.value().samples);
    EXPECT_EQ(dff.value().channels, dsd.value().channels);
}

/// Checks that the tags and the front cover go from a FLAC file to an ALAC file.
TEST(AudioConvert, KeepsTheTags) {
    TestDir dir;
    const auto wav = dir.path() / "src.wav";
    ASSERT_TRUE(
        formats::write_wav(wav, sine(44'100, 0.2, formats::SampleFormat::int16), formats::SampleFormat::int16).ok());
    AudioConvertSettings s;
    s.inputs = {wav};
    s.format = AudioOutput::flac;
    auto first = convert_audio(s);
    ASSERT_TRUE(first.ok() && first.value().files.front().ok);
    const auto flac = first.value().files.front().output;
    tags::TrackTags t;
    t.title = "Signal Orange";
    t.artist = "The DeckCast Band";
    t.track_number = 3;
    tags::Picture cover;
    cover.mime_type = "image/png";
    cover.data = {std::byte{0x89}, std::byte{'P'}, std::byte{'N'}, std::byte{'G'}};
    t.pictures.push_back(cover);
    ASSERT_TRUE(tags::write_tags(flac, t).ok());

    s.inputs = {flac};
    s.format = AudioOutput::alac;
    auto report = convert_audio(s);
    ASSERT_TRUE(report.ok());
    const auto& alac = report.value().files.front();
    ASSERT_TRUE(alac.ok) << alac.error;
    EXPECT_EQ(alac.bits, 16);
    EXPECT_TRUE(alac.tags_copied);
    auto read = tags::read_tags(alac.output);
    ASSERT_TRUE(read.ok());
    EXPECT_EQ(read.value().title, "Signal Orange");
    EXPECT_EQ(read.value().artist, "The DeckCast Band");
    EXPECT_EQ(read.value().track_number, 3);
    ASSERT_EQ(read.value().pictures.size(), 1U);
}

/// Checks the refusals: no inputs, a bad DSD rate, a missing file, and cancel.
TEST(AudioConvert, Refusals) {
    TestDir dir;
    AudioConvertSettings s;
    EXPECT_FALSE(convert_audio(s).ok());
    s.inputs = {dir.path() / "missing.flac"};
    s.format = AudioOutput::dsf;
    s.dsd_rate = 1'000'000;
    EXPECT_EQ(convert_audio(s).error().code, ErrorCode::invalid_argument);
    s.format = AudioOutput::flac;
    auto report = convert_audio(s);
    ASSERT_TRUE(report.ok());
    EXPECT_EQ(report.value().failed(), 1U);
    EXPECT_FALSE(std::filesystem::exists(dir.path() / "missing.flac"));

    const auto in = dir.path() / "tone.wav";
    ASSERT_TRUE(
        formats::write_wav(in, sine(44'100, 0.5, formats::SampleFormat::int16), formats::SampleFormat::int16).ok());
    s.inputs = {in};
    const std::atomic<bool> cancel{true};
    auto stopped = convert_audio(s, {}, &cancel);
    ASSERT_FALSE(stopped.ok());
    EXPECT_EQ(stopped.error().code, ErrorCode::conflict);
    EXPECT_FALSE(std::filesystem::exists(dir.path() / "tone.flac"));
}

}  // namespace
}  // namespace dc::dub
