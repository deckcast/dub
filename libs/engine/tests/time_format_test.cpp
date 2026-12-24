// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <gtest/gtest.h>

#include <cstdint>

#include <deckcast/base/types.hpp>
#include "deckcast/dub/time_format.hpp"
#include "deckcast/dub/version.hpp"

namespace dc::dub {
namespace {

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
