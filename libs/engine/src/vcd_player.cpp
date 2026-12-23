// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/dub/vcd_player.hpp>

#include <algorithm>

namespace dc::dub {

using vcd::kTicksPerSecond;

/// Goes to list 0, or plays track 0.
void VcdPlayer::start() {
    stop();
    if (disc_->lists.empty()) {
        play_track(0);
    } else {
        go({0, {}});
    }
}

/// Looks at the number of the list.
const vcd::ControlList* VcdPlayer::list() const noexcept {
    return state_.list && *state_.list < disc_->lists.size() ? &disc_->lists[*state_.list] : nullptr;
}

/// Looks at the body of the list.
const vcd::SelectionList* VcdPlayer::selection() const noexcept {
    const auto* l = list();
    return l == nullptr ? nullptr : std::get_if<vcd::SelectionList>(&l->body);
}

/// Follows the link now, or keeps it when the list finishes its item first.
void VcdPlayer::press(const vcd::Link& link) {
    const auto* s = selection();
    if (s != nullptr && s->finish_item && state_.mode == VcdPlayerMode::playing) {
        if (link.list) {
            held_ = link;
        }
        return;
    }
    go(link);
}

/// Starts the list from its first item.
void VcdPlayer::go(const vcd::Link& link) {
    if (!link.list || *link.list >= disc_->lists.size()) {
        return;
    }
    held_.reset();
    plays_ = 0;
    state_ = {VcdPlayerMode::playing, link.list, 0, {}, 0};
    const auto& body = list()->body;
    if (std::holds_alternative<vcd::EndList>(body)) {
        stop();
    } else if (const auto* s = std::get_if<vcd::SelectionList>(&body)) {
        state_.item = s->item;
        if (s->item.kind == vcd::PlayRef::Kind::nothing) {
            state_.mode = VcdPlayerMode::waiting;
        }
    } else {
        play_item(0);
    }
}

/// Sets the item. A play list without a next list stops after its last item.
void VcdPlayer::play_item(usize index) {
    const auto& items = std::get<vcd::PlayList>(list()->body).items;
    if (index < items.size()) {
        state_ = {VcdPlayerMode::playing, state_.list, index, items[index], 0};
    } else if (list()->next.list) {
        go(list()->next);
    } else {
        stop();
    }
}

/// Sets the track.
void VcdPlayer::play_track(usize index) {
    if (index >= disc_->tracks.size()) {
        stop();
        return;
    }
    state_ = {VcdPlayerMode::playing, std::nullopt, index, {vcd::PlayRef::Kind::track, static_cast<u32>(index), 0}, 0};
}

/// The first choice has the first number of the list.
void VcdPlayer::number(u32 number) {
    if (const auto* s = selection()) {
        if (s->default_mode != vcd::SelectionList::DefaultMode::by_entry_no_number && number >= s->first_number &&
            number - s->first_number < s->choices.size()) {
            press(s->choices[number - s->first_number]);
        }
    } else if (state_.mode != VcdPlayerMode::stopped && !state_.list && number >= 1 && number <= disc_->tracks.size()) {
        play_track(number - 1);
    }
}

/// Follows the link, or plays the next track.
void VcdPlayer::next() {
    if (const auto* l = list()) {
        press(l->next);
    } else if (state_.mode != VcdPlayerMode::stopped && state_.index + 1 < disc_->tracks.size()) {
        play_track(state_.index + 1);
    }
}

/// Follows the link, or plays the previous track.
void VcdPlayer::previous() {
    if (const auto* l = list()) {
        press(l->previous);
    } else if (state_.mode != VcdPlayerMode::stopped) {
        play_track(state_.index > 0 ? state_.index - 1 : 0);
    }
}

/// Follows the link.
void VcdPlayer::back() {
    if (const auto* l = list()) {
        press(l->back);
    }
}

/// Follows the default link. A list that selects by the entry takes the choice of the entry that plays.
void VcdPlayer::by_default() {
    const auto* s = selection();
    if (s == nullptr) {
        return;
    }
    if (s->default_mode == vcd::SelectionList::DefaultMode::link) {
        press(s->by_default);
        return;
    }
    const auto& entries = disc_->tracks[s->item.item].entries;
    s64 time = state_.time;
    if (state_.item.kind == vcd::PlayRef::Kind::entry && state_.item.entry > 0) {
        time += entries[state_.item.entry - 1];
    }
    const auto entry = static_cast<usize>(std::upper_bound(entries.begin(), entries.end(), time) - entries.begin());
    if (entry < s->choices.size()) {
        press(s->choices[entry]);
    }
}

/// Takes the wait of the list.
s32 VcdPlayer::wait() const noexcept {
    const auto* l = list();
    if (l == nullptr) {
        return 0;
    }
    if (const auto* p = std::get_if<vcd::PlayList>(&l->body)) {
        return p->wait;
    }
    const auto* s = selection();
    return s == nullptr ? 0 : s->wait;
}

/// Plays the item of a selection list again, or starts the wait.
void VcdPlayer::end_of_item() {
    if (state_.mode != VcdPlayerMode::playing) {
        return;
    }
    if (held_) {
        const vcd::Link link = *held_;
        go(link);
        return;
    }
    state_.time = 0;
    if (const auto* s = selection()) {
        ++plays_;
        if (s->plays == 0 || plays_ < s->plays) {
            return;
        }
    }
    state_.mode = VcdPlayerMode::waiting;
    if (wait() == 0) {
        end_of_wait();
    }
}

/// Plays the next item, or takes the timeout of a selection list. Without a timeout link, a choice at random runs.
void VcdPlayer::end_of_wait() {
    const auto* l = list();
    if (l == nullptr) {
        play_track(state_.index + 1);
        return;
    }
    const auto* s = selection();
    if (s == nullptr) {
        play_item(state_.index + 1);
        return;
    }
    if (s->timeout.list) {
        go(s->timeout);
    } else if (!s->choices.empty()) {
        std::uniform_int_distribution<usize> any(0, s->choices.size() - 1);
        const vcd::Link link = s->choices[any(random_)];
        state_.time = 0;
        go(link);
    }
}

/// Ends the item at its length or at the play time of the list. The rest of the ticks is not used.
void VcdPlayer::advance(s64 ticks, std::optional<s64> length) {
    if (state_.mode == VcdPlayerMode::stopped) {
        return;
    }
    state_.time += ticks;
    if (state_.mode == VcdPlayerMode::waiting) {
        const s32 seconds = wait();
        if (seconds != vcd::kNoEnd && state_.time >= seconds * kTicksPerSecond) {
            end_of_wait();
        }
        return;
    }
    if (const auto* l = list()) {
        const auto* p = std::get_if<vcd::PlayList>(&l->body);
        if (p != nullptr && p->play_time > 0) {
            const s64 most = static_cast<s64>(p->play_time) * kTicksPerSecond / 15;
            length = length ? std::min(*length, most) : most;
        }
    }
    if (length && state_.time >= *length) {
        end_of_item();
    }
}

}  // namespace dc::dub
