// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// A small LaserDisc capture for the tests of the engine, of the command-line program and of the window: a PAL CAV disc
/// with the picture numbers 101 to 112, the chapters 1 and 2, an analogue sound and no digital track.

#include <deckcast/base/types.hpp>

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

#include "analog_test_util.hpp"

namespace dc::dub::test {

/// The frames of the capture.
inline constexpr u32 kCaptureFrames = 12;
/// The first frame of chapter 2.
inline constexpr u32 kSecondChapter = 5;

/// Writes the capture.
/// @param folder  The folder.
/// @return The path of the .tbc file.
inline std::filesystem::path write_capture(const analog::test::ScratchFolder& folder) {
    analog::test::TbcSetOptions options;
    options.shape = analog::test::kPal;
    options.fields = 2 * kCaptureFrames;
    const std::string mark = "NUMBER,CHAPTER";
    options.field_extra = R"(,"audioSamples":882,"vbi":{"vbiData":[0,)" + mark + "]}";
    // The left half is red and the right half is blue.
    const auto file = analog::test::write_tbc_set(folder, "disc", options, [](u32, f64 x) {
        return x < 646 ? analog::test::from_rgb(0.8, 0.1, 0.1) : analog::test::from_rgb(0.1, 0.1, 0.8);
    });
    const auto metadata = folder / "disc.tbc.json";
    std::ifstream in(metadata);
    std::string text((std::istreambuf_iterator<char>(in)), {});
    in.close();
    for (u32 field = 0; field < options.fields; ++field) {
        const u32 frame = field / 2;
        char number[16];
        std::snprintf(number, sizeof number, "F%05u", 101 + frame);
        char chapter[16];
        std::snprintf(chapter, sizeof chapter, "80%uDDD", frame < kSecondChapter ? 1U : 2U);
        text.replace(
            text.find(mark), mark.size(),
            std::to_string(std::stoul(number, nullptr, 16)) + "," + std::to_string(std::stoul(chapter, nullptr, 16)));
    }
    std::ofstream(metadata) << text;
    analog::test::write_bytes(folder / "disc.pcm", std::vector<u8>(usize{1764} * kCaptureFrames * 4, 1));
    return file;
}

}  // namespace dc::dub::test
