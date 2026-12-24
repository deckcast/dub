// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <gtest/gtest.h>

#include <cstdint>
#include <limits>

#include <deckcast/base/types.hpp>
#include "deckcast/dub/time_format.hpp"
#include "deckcast/dub/version.hpp"

namespace dc::dub {
namespace {

/// Checks zero, one sector and the change from 74 sectors to one second.
TEST(FormatSectorTime, ZeroAndSmallValues) {
    EXPECT_EQ(format_sector_time(0), "0:00.00");
    EXPECT_EQ(format_sector_time(1), "0:00.01");
    EXPECT_EQ(format_sector_time(74), "0:00.74");
    EXPECT_EQ(format_sector_time(75), "0:01.00");
}

/// Checks that the minutes do not wrap at 60 or at 99.
TEST(FormatSectorTime, MinutesHaveNoLimit) {
    EXPECT_EQ(format_sector_time(60 * 75), "1:00.00");
    EXPECT_EQ(format_sector_time(3 * 60 * 75 + 42 * 75 + 8), "3:42.08");
    EXPECT_EQ(format_sector_time(80 * 60 * 75), "80:00.00");
    EXPECT_EQ(format_sector_time(150 * 60 * 75), "150:00.00");
}

/// Checks the minus sign of positions before LBA 0.
TEST(FormatSectorTime, NegativeValues) {
    EXPECT_EQ(format_sector_time(-150), "-0:02.00");
    EXPECT_EQ(format_sector_time(-1), "-0:00.01");
    // The smallest value does not overflow.
    EXPECT_FALSE(format_sector_time(std::numeric_limits<s64>::min()).empty());
}

/// Checks that the program name holds the version.
TEST(Version, ProgramNameHasTheVersion) {
    EXPECT_FALSE(version().empty());
    EXPECT_NE(program_name().find(version()), std::string_view::npos);
    EXPECT_EQ(program_name().substr(0, 13), "DeckCast Dub ");
}

/// Checks UTC dates at the start of 1970, a leap day, the end of a year and before 1970.
TEST(TimeFormat, DateUtc) {
    EXPECT_EQ(format_date_utc(0), "1970-01-01");
    EXPECT_EQ(format_date_utc(951'782'400'000), "2000-02-29");
    EXPECT_EQ(format_date_utc(1'798'761'599'999), "2026-12-31");
    EXPECT_EQ(format_date_utc(1'798'761'600'000), "2027-01-01");
    EXPECT_EQ(format_date_utc(-1), "1969-12-31");
}

}  // namespace
}  // namespace dc::dub
