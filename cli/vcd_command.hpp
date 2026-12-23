// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The vcd command of the command-line program: it makes and changes a Video CD or Super Video CD project (.dubvcd)
/// and makes the disc image (Dub milestone 9).

#include "options.hpp"

#include <atomic>

namespace dc::dub::cli {

/// Runs one action of the vcd command. cancel stops a make. Gives the exit code: 0 for success, 1 for a failure, and 2
/// for a check that finds an error.
int run_vcd(const Options& o, const std::atomic<bool>* cancel = nullptr);

}  // namespace dc::dub::cli
