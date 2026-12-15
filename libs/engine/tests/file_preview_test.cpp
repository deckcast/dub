// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include <gtest/gtest.h>

#include <deckcast/dub/file_preview.hpp>
#include <deckcast/formats/synth_sysex.hpp>
#include <deckcast/formats/sysex.hpp>

#include <algorithm>
#include <string>
#include <vector>

#include "emu_bank_writer.hpp"

namespace dc::dub {
namespace {

/// Gives the bytes of a string literal without its last NUL. NUL bytes inside the literal stay.
template <usize N>
std::vector<u8> bytes_of(const char (&text)[N]) {
    return {text, text + N - 1};
}

/// Gives a reader of bytes in memory that gives at most step bytes in each call.
PreviewReader memory_reader(const std::vector<u8>& data, usize step = 1000) {
    return [&data, step](u64 offset, std::span<u8> out) -> Result<usize> {
        if (offset >= data.size()) {
            return usize{0};
        }
        const usize n = std::min({out.size(), step, data.size() - static_cast<usize>(offset)});
        std::copy_n(data.begin() + static_cast<std::ptrdiff_t>(offset), n, out.begin());
        return n;
    };
}

/// Finds the kind from the magic numbers, then from the extension, then from the text test.
TEST(FilePreview, FindsTheKind) {
    EXPECT_EQ(preview_kind("a.bin", bytes_of("RIFF\x10\0\0\0WAVEfmt ")), PreviewKind::audio);
    EXPECT_EQ(preview_kind("a", bytes_of("FORM\0\0\0\0AIFF")), PreviewKind::audio);
    EXPECT_EQ(preview_kind("a", bytes_of("fLaC\0\0\0\x22")), PreviewKind::audio);
    EXPECT_EQ(preview_kind("a", bytes_of("ID3\x04\0")), PreviewKind::audio);
    EXPECT_EQ(preview_kind("a", std::vector<u8>{0xFF, 0xFB, 0x90, 0x64}), PreviewKind::audio);
    EXPECT_EQ(preview_kind("a", bytes_of("\0\0\0\x20"
                                         "ftypM4A ")),
              PreviewKind::audio);
    EXPECT_EQ(preview_kind("a", std::vector<u8>{0xFF, 0xD8, 0xFF, 0xE0}), PreviewKind::picture);
    EXPECT_EQ(preview_kind("a", bytes_of("\x89PNG\r\n\x1A\n")), PreviewKind::picture);
    EXPECT_EQ(preview_kind("SONG.MP3", std::vector<u8>{0, 0, 0, 1, 2}), PreviewKind::audio);
    EXPECT_EQ(preview_kind("notes.mp3", bytes_of("just text")), PreviewKind::text);
    EXPECT_EQ(preview_kind("readme", bytes_of("Hello\r\nWorld\t\xC3\xA9")), PreviewKind::text);
    EXPECT_EQ(preview_kind("cut", bytes_of("caf\xC3")), PreviewKind::text);  // The read cut the last character.
    EXPECT_EQ(preview_kind("bin", std::vector<u8>{'M', 'Z', 0x90, 0}), PreviewKind::bytes);
    EXPECT_EQ(preview_kind("bad", bytes_of("\xC0\x80 overlong")), PreviewKind::bytes);
    EXPECT_EQ(preview_kind("empty", {}), PreviewKind::bytes);
    EXPECT_STREQ(to_string(PreviewKind::picture), "Picture");
}

/// Reads all of a small audio file, the start of a text file, and the start of a picture that is too large.
TEST(FilePreview, ReadsWhatTheKindNeeds) {
    std::vector<u8> wav = bytes_of("RIFF\0\0\0\0WAVEfmt ");
    wav.resize(5000, 7);
    auto audio = read_preview("x.wav", wav.size(), memory_reader(wav, 333));
    ASSERT_TRUE(audio.ok());
    EXPECT_EQ(audio.value().kind, PreviewKind::audio);
    EXPECT_EQ(audio.value().bytes, wav);
    EXPECT_FALSE(audio.value().truncated);

    std::vector<u8> text(100000, 'a');
    auto t = read_preview("x.txt", text.size(), memory_reader(text));
    ASSERT_TRUE(t.ok());
    EXPECT_EQ(t.value().kind, PreviewKind::text);
    EXPECT_EQ(t.value().bytes.size(), usize{64} << 10U);
    EXPECT_TRUE(t.value().truncated);

    std::vector<u8> jpeg{0xFF, 0xD8, 0xFF, 0xE0};
    jpeg.resize(9000, 1);
    PreviewLimits small;
    small.picture_bytes = 8000;
    auto big = read_preview("x.jpg", jpeg.size(), memory_reader(jpeg), small);
    ASSERT_TRUE(big.ok());
    EXPECT_EQ(big.value().kind, PreviewKind::bytes);
    EXPECT_EQ(big.value().bytes.size(), usize{4096});

    // A file that ends before its size gives the bytes that it has; a read error stops the preview.
    auto short_file = read_preview("x.wav", 99999, memory_reader(wav));
    ASSERT_TRUE(short_file.ok());
    EXPECT_EQ(short_file.value().bytes.size(), wav.size());
    const PreviewReader broken = [](u64, std::span<u8>) -> Result<usize> { return fail(ErrorCode::io, "bad sector"); };
    EXPECT_EQ(read_preview("x", 10, broken).error().code, ErrorCode::io);
}

/// Makes the text of the text view.
TEST(FilePreview, MakesTheViews) {
    EXPECT_EQ(preview_text(bytes_of("\xEF\xBB\xBFline 1\r\nline 2\rline 3\n")), "line 1\nline 2\nline 3\n");
    EXPECT_EQ(preview_text(bytes_of("a\x01"
                                    "b\xFF"
                                    "c\xC3\xA9")),
              "a\xEF\xBF\xBD"
              "b\xEF\xBF\xBD"
              "c\xC3\xA9");
}

/// Makes a SysEx bank of Proteus presets 64 to 64 + count - 1, named "Sound 0", "Sound 1" and so on.
std::vector<u8> make_preset_bank(usize count) {
    std::vector<u8> bank;
    for (usize i = 0; i < count; ++i) {
        formats::EmuPreset p;
        p.product = 0x04;
        p.params.assign(128, 0);
        const std::string name = "Sound " + std::to_string(i);
        for (usize k = 0; k < 12; ++k) {
            p.params[k] = static_cast<u16>(k < name.size() ? name[k] : ' ');
        }
        const auto m = formats::write_emu_preset(p, static_cast<u32>(64 + i), 0);
        bank.insert(bank.end(), m.begin(), m.end());
    }
    return bank;
}

/// Reads a SysEx file of E-mu presets whole and lists its presets.
TEST(FilePreview, ListsThePresetsOfASysexFile) {
    auto bank = make_preset_bank(64);
    EXPECT_EQ(preview_kind("P1_V01.EMU", bank), PreviewKind::presets);
    EXPECT_STREQ(to_string(PreviewKind::presets), "Presets");
    const auto data = read_preview("P1_V01.EMU", bank.size(), memory_reader(bank));
    ASSERT_TRUE(data.ok()) << data.error().message;
    EXPECT_EQ(data.value().kind, PreviewKind::presets);
    EXPECT_FALSE(data.value().truncated);
    bank[100] ^= 1;
    const auto list = preview_presets(bank);
    ASSERT_TRUE(list.ok()) << list.error().message;
    EXPECT_EQ(list.value().product, "E-mu Proteus");
    EXPECT_EQ(list.value().unit, "presets");
    EXPECT_EQ(list.value().count, 64U);
    EXPECT_EQ(list.value().bad_checksums, 1U);
    EXPECT_EQ(list.value().text.substr(0, 42), "064  Sound 0  (bad checksum)\n065  Sound 1\n");
    EXPECT_FALSE(preview_presets(bytes_of("\xF0\x18\x04")).ok());
}

/// Lists the voices of a Yamaha DX7 bank, and plays the sample of a Sample Dump Standard dump.
TEST(FilePreview, ListsYamahaVoicesAndSampleDumps) {
    std::vector<u8> data(4096, 0x10);
    for (usize n = 0; n < 32; ++n) {
        const std::string name = "BRASS " + std::to_string(n);
        for (usize i = 0; i < 10; ++i) {
            data[n * 128 + 118 + i] = static_cast<u8>(i < name.size() ? name[i] : ' ');
        }
    }
    std::vector<u8> dx7{0xF0, 0x43, 0x00, 0x09, 0x20, 0x00};
    u32 sum = 0;
    for (const u8 b : data) {
        dx7.push_back(b);
        sum += b;
    }
    dx7.push_back(static_cast<u8>((0x80U - (sum & 0x7FU)) & 0x7FU));
    dx7.push_back(0xF7);
    EXPECT_EQ(preview_kind("ROM1A.SYX", dx7), PreviewKind::presets);
    auto voices = preview_presets(dx7);
    ASSERT_TRUE(voices.ok()) << voices.error().message;
    EXPECT_EQ(voices.value().product, "Yamaha DX7");
    EXPECT_EQ(voices.value().unit, "voices");
    EXPECT_EQ(voices.value().count, 32U);
    EXPECT_EQ(voices.value().bad_checksums, 0U);
    EXPECT_EQ(voices.value().text.substr(0, 26), "000  BRASS 0\n001  BRASS 1\n");

    formats::PcmAudio audio;
    audio.channels = 1;
    audio.sample_rate = 22050;
    audio.samples.assign(2205, 0.25F);
    const auto sds = formats::write_sds_sample(audio, 12, 3).value();
    EXPECT_EQ(preview_kind("kick.syx", sds), PreviewKind::presets);
    auto list = preview_presets(sds);
    ASSERT_TRUE(list.ok()) << list.error().message;
    EXPECT_EQ(list.value().product, "MIDI Sample Dump Standard");
    EXPECT_EQ(list.value().unit, "samples");
    EXPECT_EQ(list.value().text, "Sample 003  · 22.1 kHz · 12-bit · 0.10 s\n");
    EXPECT_EQ(list.value().first_sample_name, "Sample 3");
    EXPECT_GT(list.value().first_sample_wav.size(), 44U + 2205 * 2 - 1);
    // A Korg program dump with its name (model 19h, function 40h; groups of 8 MIDI bytes).
    const std::vector<u8> korg{0xF0, 0x42, 0x30, 0x19, 0x40, 0x00, 'P', 'i', 'a', 'n', 'o', ' ', '1', 0x00, ' ', 0xF7};
    auto programs = preview_presets(korg);
    ASSERT_TRUE(programs.ok()) << programs.error().message;
    EXPECT_EQ(programs.value().product, "Korg model 19h");
    EXPECT_EQ(programs.value().text, "Korg model 19h · function 40h · Piano 1\n");
    // Another maker, by the extension.
    const auto other = bytes_of("\xF0\x47\x00\x01\xF7");
    EXPECT_EQ(preview_kind("akai.syx", other), PreviewKind::presets);
    EXPECT_EQ(preview_presets(other).value().text, "Akai · message\n");
}

/// Lists the presets and samples of an E4 bank, with the facts of each sample, and makes a WAV file of the first one.
TEST(FilePreview, ListsTheItemsOfAnE4Bank) {
    formats::test::TestSample pad{
        "Pad", std::vector<s16>(22050, 1000), std::vector<s16>(22050, -1000), 44100, true, 100, 20000};
    formats::test::TestSample hit{"Hit", std::vector<s16>(1000, 500), {}, 22050, false, 0, 0};
    const auto bank = formats::test::build_emu_bank({"Strings"}, {pad, hit});
    EXPECT_EQ(preview_kind("Strings.E4B", bank), PreviewKind::bank);
    EXPECT_STREQ(to_string(PreviewKind::bank), "Bank");
    const auto data = read_preview("Strings.E4B", bank.size(), memory_reader(bank));
    ASSERT_TRUE(data.ok()) << data.error().message;
    EXPECT_EQ(data.value().kind, PreviewKind::bank);
    EXPECT_FALSE(data.value().truncated);
    const auto list = preview_bank(data.value().bytes);
    ASSERT_TRUE(list.ok()) << list.error().message;
    EXPECT_EQ(list.value().presets, 1U);
    EXPECT_EQ(list.value().samples, 2U);
    EXPECT_EQ(list.value().text,
              "Preset 000  Strings\n"
              "Sample 001  Pad  · 44.1 kHz · stereo · 0.50 s · loop\n"
              "Sample 002  Hit  · 22.1 kHz · mono · 0.05 s\n");
    EXPECT_EQ(list.value().first_sample_name, "Pad");
    ASSERT_GE(list.value().first_sample_wav.size(), 44U + 22050U * 4U);
    EXPECT_EQ(std::string(list.value().first_sample_wav.begin(), list.value().first_sample_wav.begin() + 4), "RIFF");
    // Only the start of the bank: the items show, but no sample facts and no WAV file.
    const auto start = preview_bank(std::span<const u8>(bank).first(200));
    ASSERT_TRUE(start.ok()) << start.error().message;
    EXPECT_EQ(start.value().samples, 2U);
    EXPECT_EQ(start.value().text, "Preset 000  Strings\nSample 001  Pad\nSample 002  Hit\n");
    EXPECT_TRUE(start.value().first_sample_wav.empty());
    EXPECT_FALSE(preview_bank(bytes_of("FORM\0\0\0\x10"
                                       "E4B0"))
                     .ok());
}

/// Lists the presets and sample links of an Emulator X bank, and plays the sample of an Emulator X sample file.
TEST(FilePreview, ListsEmulatorXFiles) {
    const auto bank = formats::test::build_emux_bank({"Stereo Piano"}, {{1, "Piano C4"}, {44, "Piano A5"}});
    EXPECT_EQ(preview_kind("Proteus 1.exb", bank), PreviewKind::bank);
    const auto list = preview_bank(bank);
    ASSERT_TRUE(list.ok()) << list.error().message;
    EXPECT_EQ(list.value().presets, 1U);
    EXPECT_EQ(list.value().samples, 2U);
    EXPECT_EQ(list.value().text,
              "Preset 000  Stereo Piano\n"
              "Sample 001  Piano C4  · in SamplePool\n"
              "Sample 044  Piano A5  · in SamplePool\n");
    EXPECT_TRUE(list.value().first_sample_wav.empty());

    formats::test::TestSample kick{"Kick", std::vector<s16>(1800, 700), {}, 18000, false, 0, 0};
    const auto sample = formats::test::build_emux_sample(3, kick);
    EXPECT_EQ(preview_kind("Proteus 1SL003.ebl", sample), PreviewKind::bank);
    const auto one = preview_bank(sample);
    ASSERT_TRUE(one.ok()) << one.error().message;
    EXPECT_EQ(one.value().text, "Sample 003  Kick  · 18.0 kHz · mono · 0.10 s\n");
    EXPECT_EQ(one.value().first_sample_name, "Kick");
    EXPECT_FALSE(one.value().first_sample_wav.empty());
}

}  // namespace
}  // namespace dc::dub
