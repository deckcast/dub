// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "dvda_command.hpp"
#include "options.hpp"

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <vector>

namespace dc::dub::cli {
namespace {

/// Writes a short 16-bit WAV file of silence.
void write_silence(const std::filesystem::path& file, dc::u32 rate, dc::u32 channels, dc::u32 frames) {
    std::ofstream out(file, std::ios::binary);
    /// Writes a little-endian number of n bytes.
    const auto put = [&out](dc::u64 v, int n) {
        for (int i = 0; i < n; ++i) {
            out.put(static_cast<char>((v >> (8 * i)) & 0xff));
        }
    };
    const dc::u64 data = dc::u64{frames} * channels * 2;
    out.write("RIFF", 4);
    put(36 + data, 4);
    out.write("WAVEfmt ", 8);
    put(16, 4);
    put(1, 2);
    put(channels, 2);
    put(rate, 4);
    put(dc::u64{rate} * channels * 2, 4);
    put(channels * 2, 2);
    put(16, 2);
    out.write("data", 4);
    put(data, 4);
    out << std::string(static_cast<size_t>(data), '\0');
}

/// The parser keeps all arguments after "dvda" for the command.
TEST(DvdaCommand, ParsesTheCommand) {
    auto o = parse_options({"dvda", "out", "a.wav", "--group", "b.wav"});
    ASSERT_TRUE(o.ok());
    EXPECT_EQ(o.value().command, Command::dvda);
    EXPECT_EQ(o.value().dvda_args, (std::vector<std::string>{"out", "a.wav", "--group", "b.wav"}));
}

/// Makes a disc with two groups and an image, and refuses bad arguments.
TEST(DvdaCommand, MakesADisc) {
    const auto dir = std::filesystem::temp_directory_path() / "dub_dvda_command_test";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    write_silence(dir / "a.wav", 96'000, 2, 9600);
    write_silence(dir / "b.wav", 44'100, 1, 4410);
    const std::string out = (dir / "disc").string();
    const std::string a = (dir / "a.wav").string();
    const std::string b = (dir / "b.wav").string();
    const std::string iso = (dir / "disc.iso").string();
    EXPECT_EQ(run_dvda({out, a, "--group", b, "--bits", "16", "--iso", iso}), 0);
    EXPECT_TRUE(std::filesystem::exists(dir / "disc" / "AUDIO_TS" / "ATS_02_1.AOB"));
    EXPECT_TRUE(std::filesystem::exists(dir / "disc.iso"));
    EXPECT_EQ(run_dvda({out, a}), 1);  // AUDIO_TS exists.
    EXPECT_EQ(run_dvda({out, a, "--overwrite", "--bits", "20"}), 1);
    EXPECT_EQ(run_dvda({out, "--group", a}), 1);
    EXPECT_EQ(run_dvda({out, a, "--rate"}), 1);
    EXPECT_EQ(run_dvda({out, a, "--speed", "2"}), 1);
    EXPECT_EQ(run_dvda({}), 1);
    std::filesystem::remove_all(dir);
}

/// Makes a 5.1 disc from a stereo file with --layout and a half-rate 16-bit group 2, and refuses a bad layout and a
/// group 2 that breaks the rules.
TEST(DvdaCommand, MakesASurroundDisc) {
    const auto dir = std::filesystem::temp_directory_path() / "dub_dvda_command_surround_test";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    write_silence(dir / "a.wav", 96'000, 2, 9600);
    const std::string out = (dir / "disc").string();
    const std::string a = (dir / "a.wav").string();
    EXPECT_EQ(run_dvda({out, a, "--layout", "5.1", "--rate2", "48000", "--bits2", "16"}), 0);
    std::vector<char> bytes;
    {
        // Closed before the next runs: Windows cannot replace or delete an open file.
        std::ifstream ifo(dir / "disc" / "AUDIO_TS" / "ATS_01_0.IFO", std::ios::binary);
        bytes.assign(std::istreambuf_iterator<char>(ifo), {});
    }
    ASSERT_GT(bytes.size(), 260U);
    EXPECT_EQ(static_cast<unsigned char>(bytes[256 + 2]), 0x20);  // 24 bits, then 16 bits.
    EXPECT_EQ(static_cast<unsigned char>(bytes[256 + 3]), 0x10);  // 96 kHz, then 48 kHz.
    EXPECT_EQ(static_cast<unsigned char>(bytes[256 + 4]), 17);
    EXPECT_EQ(run_dvda({out, a, "--overwrite", "--layout", "7.1"}), 1);
    EXPECT_EQ(run_dvda({out, a, "--overwrite", "--layout", "5.1"}), 1);  // 13.8 Mbit/s.
    EXPECT_EQ(run_dvda({out, a, "--overwrite", "--layout", "5.1", "--rate2", "44100"}), 1);
    EXPECT_EQ(run_dvda({out, a, "--overwrite", "--layout", "12", "--rate", "48000"}), 0);
    EXPECT_EQ(run_dvda({out, a, "--overwrite", "--layout", "5.0", "--rate", "48000", "--order", "groups"}), 0);
    EXPECT_EQ(run_dvda({out, a, "--overwrite", "--layout", "5.0", "--order", "other"}), 1);
    std::filesystem::remove_all(dir);
}

}  // namespace
}  // namespace dc::dub::cli
