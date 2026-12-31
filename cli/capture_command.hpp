// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The capture command of the command-line program: it shows the facts of a LaserDisc or tape capture, exports its
/// video, its sound, its frames and its digital track, and decodes the raw capture of a LaserDisc.

#include <atomic>
#include <string>
#include <vector>

namespace dc::dub::cli {

/// Runs the capture command.
/// @param args    The arguments after "capture": info, chapters, export or decode, then the capture, the output
///                file and the options.
/// @param cancel  Stops an export when it is true. Can be null.
/// @return The exit code: 0 for success, 1 for a failure, and 2 for a result with warnings.
int run_capture(const std::vector<std::string>& args, const std::atomic<bool>* cancel = nullptr);

}  // namespace dc::dub::cli
