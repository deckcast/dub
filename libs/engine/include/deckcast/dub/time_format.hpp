// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#pragma once

#include <deckcast/base/types.hpp>
#include <deckcast/cd/toc.hpp>

#include <cstdint>
#include <string>

namespace dc::dub {

// The code of Dub uses the sector time of core as if it were in its own namespace.
using cd::format_sector_time;

/// Formats a time in milliseconds since 1970 as the UTC date "YYYY-MM-DD", for example the date of a
/// recorded rip.
[[nodiscard]] std::string format_date_utc(s64 ms_since_1970);

}  // namespace dc::dub
