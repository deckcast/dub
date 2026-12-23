// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The playback control of a Video CD as a player does it. The preview of the editor uses it. The keys of the remote
/// control are the numbers, Next, Previous, Return and Default. The player goes from list to list of the disc model
/// (vcd::Disc) and tells which item plays. It does not decode video.

#include <deckcast/base/types.hpp>
#include <deckcast/vcd/disc.hpp>

#include <optional>
#include <random>

namespace dc::dub {

/// What the player does.
enum class VcdPlayerMode : u8 {
    stopped,  ///< Nothing plays.
    playing,  ///< An item plays.
    waiting,  ///< The item is done and stays on the screen until a key or the end of the wait time.
};

/// The state of the player.
struct VcdPlayerState {
    VcdPlayerMode mode{VcdPlayerMode::stopped};  ///< What the player does.
    std::optional<u32> list;                     ///< The list, or nothing on a disc without lists.
    usize index{0};                              ///< The index of the item in a play list, or the track without lists.
    vcd::PlayRef item;                           ///< The item that plays or that stays on the screen.
    s64 time{0};                                 ///< The ticks since the start of the item, or of the wait.
    /// Compares all fields.
    friend bool operator==(const VcdPlayerState&, const VcdPlayerState&) = default;
};

/// A Video CD player without video. The disc must live longer than the player and must not change while it is used.
class VcdPlayer {
public:
    /// Keeps the disc. The player is stopped.
    explicit VcdPlayer(const vcd::Disc& disc) noexcept : disc_(&disc) {}

    /// Starts with the first list, or with the first track of a disc without lists.
    void start();
    /// Stops.
    void stop() noexcept { state_ = {}; }
    /// Gives the state.
    [[nodiscard]] const VcdPlayerState& state() const noexcept { return state_; }

    /// Takes a number: a choice of a selection list, or a track of a disc without lists. Another number does nothing.
    void number(u32 number);
    /// Takes the key Next.
    void next();
    /// Takes the key Previous.
    void previous();
    /// Takes the key Return.
    void back();
    /// Takes the key Default (Play or Enter on many players).
    void by_default();

    /// Moves the time on. length is the time that the item plays, or nothing when it is not known: the end of the item
    /// then comes with end_of_item(). A still has the length 0.
    void advance(s64 ticks, std::optional<s64> length);
    /// Tells the player that the item is done.
    void end_of_item();

private:
    /// Gives the list that plays, or nullptr.
    [[nodiscard]] const vcd::ControlList* list() const noexcept;
    /// Gives the selection list that plays, or nullptr.
    [[nodiscard]] const vcd::SelectionList* selection() const noexcept;
    /// Follows the link of a key. A selection list can hold the key until its item is done.
    void press(const vcd::Link& link);
    /// Goes to a list. A link without a list does nothing.
    void go(const vcd::Link& link);
    /// Plays an item of the play list, or goes to the next list after the last item.
    void play_item(usize index);
    /// Plays a track of a disc without lists, or stops after the last track.
    void play_track(usize index);
    /// Gives the time of the wait in seconds, or vcd::kNoEnd.
    [[nodiscard]] s32 wait() const noexcept;
    /// Goes on after the wait.
    void end_of_wait();

    const vcd::Disc* disc_;
    VcdPlayerState state_;
    u32 plays_{0};                   ///< How often the item of the selection list has played.
    std::optional<vcd::Link> held_;  ///< The link of a key that waits for the end of the item.
    std::minstd_rand random_{1};     ///< The choice of a timeout without a list (the same on each run).
};

}  // namespace dc::dub
