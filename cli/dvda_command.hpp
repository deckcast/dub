// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The dvda command of the command-line program: it makes a DVD-Audio disc (an AUDIO_TS folder of LPCM groups and a
/// disc image) from audio files (Dub milestone 8, step 7).

#include <string>
#include <vector>

namespace dc::dub::cli {

/// Runs the dvda command. args are the arguments after "dvda": the output folder, the files of the first group, and
/// "--group" before the files of each next group, with the options. It gives the exit code: 0 for success, 1 for a
/// failure.
int run_dvda(const std::vector<std::string>& args);

}  // namespace dc::dub::cli
