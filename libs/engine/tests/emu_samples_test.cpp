// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <gtest/gtest.h>

#include <deckcast/base/types.hpp>
#include <deckcast/dub/emu_samples.hpp>
#include <deckcast/formats/wav.hpp>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "emu_bank_writer.hpp"
#include "test_dir.hpp"

namespace dc::dub {
namespace {

/// Writes bytes to a file.
void write_bytes(const std::filesystem::path& file, const std::vector<u8>& bytes) {
    std::filesystem::create_directories(file.parent_path());
    std::ofstream out(file, std::ios::binary);
    out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
}

/// Makes a channel of n samples.
std::vector<s16> ramp(usize n, int step) {
    std::vector<s16> out(n);
    for (usize i = 0; i < n; ++i) {
        out[i] = static_cast<s16>((static_cast<int>(i) * step) % 30000);
    }
    return out;
}

/// Finds a chunk type in the bytes of a file.
bool has_chunk(const std::filesystem::path& file, const std::string& type) {
    const auto bytes = test::read_file(file);
    return std::search(bytes.begin(), bytes.end(), type.begin(), type.end()) != bytes.end();
}

/// Names the sample file of a link from the bank name and the number.
TEST(EmuSamples, NamesTheSampleFileOfALink) {
    EXPECT_EQ(emulator_x_sample_file("/sets/Proteus 1/Proteus 1.exb", 7),
              std::filesystem::path("/sets/Proteus 1/SamplePool/Proteus 1SL007.ebl"));
}

/// Saves the samples of an Emulator X bank from its SamplePool, with the loop, and names a missing sample file.
TEST(EmuSamples, SavesTheSamplesOfAnEmulatorXBank) {
    test::TestDir dir;
    const auto bank = dir.path() / "Kit" / "Kit.exb";
    write_bytes(bank, formats::test::build_emux_bank({"Kit 1"}, {{1, "Kick"}, {2, "Pad"}, {3, "Gone"}}));
    const formats::test::TestSample kick{"Kick", ramp(300, 7), {}, 22050, false, 0, 0};
    const formats::test::TestSample pad{"Pad", ramp(500, 3), ramp(500, 5), 44100, true, 100, 399};
    write_bytes(emulator_x_sample_file(bank, 1), formats::test::build_emux_sample(1, kick));
    write_bytes(emulator_x_sample_file(bank, 2), formats::test::build_emux_sample(2, pad));

    const auto out = dir.path() / "wav";
    auto report = save_emu_samples(bank, out);
    ASSERT_TRUE(report.ok()) << report.error().message;
    ASSERT_EQ(report.value().written.size(), 2U);
    EXPECT_EQ(report.value().written[0], out / "001 Kick.wav");
    EXPECT_EQ(report.value().written[1], out / "002 Pad.wav");
    ASSERT_EQ(report.value().missing.size(), 1U);
    EXPECT_NE(report.value().missing[0].find("KitSL003.ebl"), std::string::npos);

    auto kick_wav = formats::read_wav(out / "001 Kick.wav");
    ASSERT_TRUE(kick_wav.ok()) << kick_wav.error().message;
    EXPECT_EQ(kick_wav.value().channels, 1);
    EXPECT_EQ(kick_wav.value().sample_rate, 22050U);
    EXPECT_EQ(kick_wav.value().frames(), 300U);
    EXPECT_FALSE(has_chunk(out / "001 Kick.wav", "smpl"));
    auto pad_wav = formats::read_wav(out / "002 Pad.wav");
    ASSERT_TRUE(pad_wav.ok()) << pad_wav.error().message;
    EXPECT_EQ(pad_wav.value().channels, 2);
    EXPECT_EQ(pad_wav.value().frames(), 500U);
    EXPECT_TRUE(has_chunk(out / "002 Pad.wav", "smpl"));

    EXPECT_EQ(save_emu_samples(bank, out).error().code, ErrorCode::conflict);
    EXPECT_TRUE(save_emu_samples(bank, out, true).ok());
}

/// Saves the samples of an E4 bank and of one Emulator X sample file, and refuses another file.
TEST(EmuSamples, SavesE4BanksAndSampleFiles) {
    test::TestDir dir;
    const formats::test::TestSample flute{"Flute C4", ramp(200, 9), ramp(200, 11), 32000, true, 10, 199};
    write_bytes(dir.path() / "bank.e4b", formats::test::build_emu_bank({"Flute"}, {flute}));
    auto e4 = save_emu_samples(dir.path() / "bank.e4b", dir.path() / "e4");
    ASSERT_TRUE(e4.ok()) << e4.error().message;
    ASSERT_EQ(e4.value().written.size(), 1U);
    EXPECT_EQ(e4.value().written[0].filename(), "001 Flute C4.wav");

    write_bytes(dir.path() / "one.ebl", formats::test::build_emux_sample(5, flute));
    auto one = save_emu_samples(dir.path() / "one.ebl", dir.path() / "one");
    ASSERT_TRUE(one.ok()) << one.error().message;
    ASSERT_EQ(one.value().written.size(), 1U);
    EXPECT_EQ(one.value().written[0].filename(), "005 Flute C4.wav");

    write_bytes(dir.path() / "text.txt", std::vector<u8>(100, 'a'));
    EXPECT_EQ(save_emu_samples(dir.path() / "text.txt", dir.path() / "x").error().code, ErrorCode::parse);
}

/// Adds a smpl chunk with the loop and corrects the RIFF size.
TEST(EmuSamples, AddsALoopToAWavFile) {
    std::vector<u8> wav{'R', 'I', 'F', 'F', 4, 0, 0, 0, 'W', 'A', 'V', 'E'};
    add_wav_loop(wav, 44100, 10, 99);
    ASSERT_EQ(wav.size(), 12U + 8 + 60);
    EXPECT_EQ(wav[4], 4 + 8 + 60);
    EXPECT_EQ(std::string(wav.begin() + 12, wav.begin() + 16), "smpl");
    EXPECT_EQ(wav[12 + 8 + 12], 60);       // unity note
    EXPECT_EQ(wav[12 + 8 + 28], 1);        // one loop
    EXPECT_EQ(wav[12 + 8 + 36 + 8], 10);   // loop start
    EXPECT_EQ(wav[12 + 8 + 36 + 12], 99);  // loop end
}

}  // namespace
}  // namespace dc::dub
