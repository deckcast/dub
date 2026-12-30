// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "deckcast/dub/time_format.hpp"

#include <deckcast/base/civil.hpp>
#include <deckcast/base/types.hpp>

namespace dc::dub {

/// Rounds the time down to the day.
std::string format_date_utc(s64 ms_since_1970) {
    constexpr s64 kMsPerDay = 86'400'000;
    return civil::iso_date(civil::floor_div(ms_since_1970, kMsPerDay));
}

}  // namespace dc::dub
