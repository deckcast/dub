// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The dsd command of the command-line program: it makes and changes SACD album projects (.dubsacd) and writes the
/// DSDIFF Edited Master of an area (Dub milestone 8, step 5).

#include <string>
#include <vector>

namespace dc::dub::cli {

/// Runs the dsd command. args are the arguments after "dsd": the action, the project file, then the other arguments
/// and the options of the action. It gives the exit code: 0 for success, 1 for a failure, and 2 when check finds
/// errors.
int run_dsd(const std::vector<std::string>& args);

}  // namespace dc::dub::cli
