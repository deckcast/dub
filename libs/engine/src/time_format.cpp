// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "deckcast/dub/time_format.hpp"

#include <deckcast/base/civil.hpp>
#include <deckcast/base/types.hpp>

#include <array>
#include <cstdio>

namespace dc::dub {

/// Splits the sectors into minutes, seconds and sectors, and prints them.
std::string format_sector_time(s64 sectors) {
    const bool negative = sectors < 0;
    // Use an unsigned value so that the smallest int64 does not overflow.
    const u64 magnitude = negative ? 0 - static_cast<u64>(sectors) : static_cast<u64>(sectors);
    const u64 frames = magnitude % kSectorsPerSecond;
    const u64 seconds_total = magnitude / kSectorsPerSecond;
    std::array<char, 48> buffer{};
    std::snprintf(buffer.data(), buffer.size(), "%s%llu:%02llu.%02llu", negative ? "-" : "",
                  static_cast<unsigned long long>(seconds_total / 60),
                  static_cast<unsigned long long>(seconds_total % 60), static_cast<unsigned long long>(frames));
    return buffer.data();
}

/// Rounds the time down to the day.
std::string format_date_utc(s64 ms_since_1970) {
    constexpr s64 kMsPerDay = 86'400'000;
    return civil::iso_date(civil::floor_div(ms_since_1970, kMsPerDay));
}

}  // namespace dc::dub
