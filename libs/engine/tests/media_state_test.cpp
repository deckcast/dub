// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <gtest/gtest.h>

#include <deckcast/base/types.hpp>

#include <memory>

#include "deckcast/dub/media_state.hpp"
#include "emulated_burner.hpp"

namespace dc::dub {
namespace {

using cd::test::BurnerState;
using cd::test::make_drive;

/// Checks a blank CD-RW and a closed CD-R of the emulated writer.
TEST(MediaState, BlankAndClosed) {
    auto state = std::make_shared<BurnerState>();
    state->erasable = true;
    auto drive = make_drive(state);
    auto blank = read_media_state(drive);
    ASSERT_TRUE(blank.ok()) << blank.error().message;
    EXPECT_EQ(blank.value().status, cd::DiscStatus::empty);
    EXPECT_TRUE(blank.value().erasable);
    EXPECT_EQ(blank.value().free, 359849);
    EXPECT_EQ(blank.value().sessions, 0);
    EXPECT_EQ(describe_media(blank.value()), "Blank CD-RW: 79:57.74 free (737.0 MB of data)");

    state->blank = false;
    state->erasable = false;
    auto closed = read_media_state(drive);
    ASSERT_TRUE(closed.ok()) << closed.error().message;
    EXPECT_EQ(closed.value().status, cd::DiscStatus::complete);
    EXPECT_EQ(closed.value().free, 0);
    EXPECT_EQ(describe_media(closed.value()).rfind("Closed CD-R: ", 0), 0U) << describe_media(closed.value());
}

/// Checks the text of an appendable disc and of a closed CD-RW.
TEST(MediaState, Descriptions) {
    MediaState s;
    s.status = cd::DiscStatus::incomplete;
    s.sessions = 1;
    s.tracks = 12;
    s.used = 200000;
    s.free = 150000;
    EXPECT_EQ(describe_media(s), "Appendable CD-R: 1 session, 12 tracks, 33:20.00 free (307.2 MB of data)");
    s.status = cd::DiscStatus::complete;
    s.erasable = true;
    s.sessions = 2;
    s.tracks = 1;
    EXPECT_EQ(describe_media(s), "Closed CD-RW: 2 sessions, 1 track, 44:26.50 used. Erase it to write again");
    s.status = cd::DiscStatus::other;
    EXPECT_EQ(describe_media(s), "The disc cannot be written");
}

/// Erases a CD-RW (minimal and full), and refuses a CD-R.
TEST(MediaState, Erase) {
    auto state = std::make_shared<BurnerState>();
    state->blank = false;
    state->erasable = true;
    state->busy_polls = 2;
    auto drive = make_drive(state);
    ASSERT_TRUE(erase_media(drive, false).ok());
    EXPECT_EQ(state->blanked, 1);
    EXPECT_TRUE(state->blank);
    EXPECT_EQ(state->pending_busy, 0);
    ASSERT_TRUE(erase_media(drive, true).ok());
    EXPECT_EQ(state->blanked, 0);
    EXPECT_TRUE(state->error.empty()) << state->error;

    auto cdr = std::make_shared<BurnerState>();
    auto cdr_drive = make_drive(cdr);
    const auto refused = erase_media(cdr_drive, false);
    ASSERT_FALSE(refused.ok());
    EXPECT_EQ(refused.error().code, ErrorCode::unsupported);
    EXPECT_EQ(cdr->blanked, -1);
}

}  // namespace
}  // namespace dc::dub
