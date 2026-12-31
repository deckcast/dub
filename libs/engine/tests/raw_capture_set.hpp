// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Generated raw captures for the tests of the engine, of the command-line program and of the window: a part of a PAL
/// LaserDisc with the picture number 12345 and no digital track, and a part of a VHS tape.

#include <deckcast/base/types.hpp>

#include <filesystem>
#include <vector>

#include "rf_test_util.hpp"

namespace dc::dub::test {

/// Writes the raw capture.
/// @param folder  The folder.
/// @return The path of the .s16 file.
inline std::filesystem::path write_raw_capture(const analog::test::ScratchFolder& folder) {
    analog::test::RfOptions options;
    options.system = analog::VideoSystem::pal;
    options.seconds = 0.12;
    options.codes[0] = {0, 0xF12345, 0xF12345};
    options.picture = [](f64, f64 x) { return x < 0.5 ? 0.2 : 0.7; };
    const auto file = folder / "raw.s16";
    analog::test::write_rf_file(file, analog::test::make_disc_capture(options));
    return file;
}

/// Writes the raw capture of an NTSC tape in VHS.
/// @param folder  The folder.
/// @return The path of the .s16 file.
inline std::filesystem::path write_raw_tape(const analog::test::ScratchFolder& folder) {
    analog::test::TapeOptions options;
    options.seconds = 0.12;
    options.picture = [](f64, f64 x) { return x < 0.5 ? 0.2 : 0.7; };
    const auto file = folder / "tape.s16";
    analog::test::write_rf_file(file, analog::test::make_tape_capture(options));
    return file;
}

/// Writes a capture that has only silence.
/// @param folder  The folder.
/// @return The path of the .s16 file.
inline std::filesystem::path write_empty_raw_capture(const analog::test::ScratchFolder& folder) {
    const auto file = folder / "empty.s16";
    analog::test::write_rf_file(file, std::vector<f32>(2'000'000));
    return file;
}

}  // namespace dc::dub::test
