// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "menu_preview.hpp"

#include <deckcast/dub/dvd_encode.hpp>

#include <algorithm>
#include <utility>
#include <variant>

namespace dc::dub::app {

/// Runs the first play.
DvdPreview::DvdPreview(dvd::Project& project) : project_(&project), player_(project) {
    player_.start();
}

/// Tells the keys of a DVD player.
std::string DvdPreview::help() const {
    return "The arrow keys move between the buttons, Enter presses a button, and Esc is the menu key.";
}

/// Only a menu has a length.
void DvdPreview::advance(s64 ticks, s64 menu_length) {
    player_.advance(ticks, state().mode == dvd::PlayerMode::menu ? menu_length : 0);
}

/// Finds the function of the player for the key.
bool DvdPreview::key(const ui::KeyEvent& event) {
    switch (event.key) {
        case ui::Key::left: player_.press(dvd::Direction::left); return true;
        case ui::Key::right: player_.press(dvd::Direction::right); return true;
        case ui::Key::up: player_.press(dvd::Direction::up); return true;
        case ui::Key::down: player_.press(dvd::Direction::down); return true;
        case ui::Key::enter:
        case ui::Key::space: player_.activate(); return true;
        case ui::Key::escape: player_.menu_key(); return true;
        default: return false;
    }
}

/// Moves the highlight.
void DvdPreview::point_at(u64 button) {
    player_.select(button);
}

/// Moves the highlight and activates the button.
void DvdPreview::press(u64 button) {
    player_.select(button);
    player_.activate();
}

/// Makes the plan before the player, because the player keeps its disc.
VcdPreview::VcdPreview(const VcdProject& project, std::filesystem::path base)
    : base_(std::move(base)),
      numbered_(numbered_vcd_menus(project.content)),
      plan_(plan_vcd_disc(project)),
      player_(plan_.disc) {
    player_.start();
    sync();
}

/// Tells the keys of the remote control.
std::string VcdPreview::help() const {
    return "Type the number of a button. Right is Next, Left is Previous, Esc is Return, Enter is Default, and End "
           "goes to the end of the title.";
}

/// A still has no length, a menu page that moves has the length of the canvas, and a title has the rest after its
/// entry.
void VcdPreview::advance(s64 ticks, s64 menu_length) {
    if (typed_ != 0) {
        typed_for_ += ticks;
        if (typed_for_ >= number_time) {
            take_number();
            return;
        }
    }
    const auto item = player_.state().item;
    std::optional<s64> length;
    if (item.kind == vcd::PlayRef::Kind::segment) {
        const auto& at = plan_.pages[item.item];
        const auto* menu = numbered_.find_menu(at.menu);
        menu_length_ = menu != nullptr && vcd_page_moves(*menu, at.page) ? menu_length : 0;
        length = menu_length_;
    } else if (item.kind != vcd::PlayRef::Kind::nothing) {
        length = title_length(item.item);
        if (length) {
            *length -= entry_time();
        }
    }
    player_.advance(ticks, length);
    sync();
}

/// Finds the function of the player for the key. A key other than a digit or Enter forgets the typed number.
bool VcdPreview::key(const ui::KeyEvent& event) {
    const char c = event.character != 0 ? event.character : event.text.size() == 1 ? event.text.front() : '\0';
    if (c >= '0' && c <= '9') {
        digit(static_cast<u32>(c - '0'));
        return true;
    }
    if (event.key == ui::Key::enter && typed_ != 0) {
        take_number();
        return true;
    }
    switch (event.key) {
        case ui::Key::right:
        case ui::Key::page_down: player_.next(); break;
        case ui::Key::left:
        case ui::Key::page_up: player_.previous(); break;
        case ui::Key::escape:
        case ui::Key::backspace: player_.back(); break;
        case ui::Key::enter: player_.by_default(); break;
        case ui::Key::end: player_.end_of_item(); break;
        default: return false;
    }
    typed_ = 0;
    sync();
    return true;
}

/// Counts the buttons with a number up to the clicked button.
void VcdPreview::press(u64 button) {
    const auto* menu = numbered_.find_menu(state_.menu);
    if (state_.mode != dvd::PlayerMode::menu || menu == nullptr || state_.page >= menu->pages.size()) {
        return;
    }
    typed_ = 0;
    u32 number = 0;
    for (const auto& item : menu->pages[state_.page].items) {
        const auto* b = item.button();
        if (b == nullptr) {
            continue;
        }
        const bool numbered = vcd_button_has_number(*b);
        number += numbered ? 1U : 0U;
        if (item.id != button) {
            continue;
        }
        if (numbered) {
            player_.number(number);
        } else if (b->link.kind == dvd::LinkKind::next_page) {
            player_.next();
        } else if (b->link.kind == dvd::LinkKind::previous_page) {
            player_.previous();
        } else if (b->link.kind == dvd::LinkKind::parent_menu) {
            player_.back();
        }
        break;
    }
    sync();
}

/// Waits for one more digit only when a number with it can exist.
void VcdPreview::digit(u32 value) {
    typed_ = typed_ * 10 + value;
    typed_for_ = 0;
    if (typed_ * 10 > largest_number()) {
        take_number();
    }
}

/// Forgets the digits after the player has the number.
void VcdPreview::take_number() {
    player_.number(std::exchange(typed_, 0));
    sync();
}

/// Looks at the selection list, or counts the tracks of a disc without lists.
u32 VcdPreview::largest_number() const noexcept {
    const auto& list = player_.state().list;
    if (!list) {
        return static_cast<u32>(plan_.disc.tracks.size());
    }
    const auto* s = std::get_if<vcd::SelectionList>(&plan_.disc.lists[*list].body);
    return s == nullptr ? 0 : static_cast<u32>(s->first_number + s->choices.size()) - 1;
}

/// Entry 0 is the start of the track.
s64 VcdPreview::entry_time() const noexcept {
    const auto& item = player_.state().item;
    return item.kind == vcd::PlayRef::Kind::entry && item.entry > 0
               ? plan_.disc.tracks[item.item].entries[item.entry - 1]
               : 0;
}

/// Keeps the result, also when the files cannot be read.
std::optional<s64> VcdPreview::title_length(usize title) {
    const auto known = lengths_.find(title);
    if (known != lengths_.end()) {
        return known->second;
    }
    const auto length = dvd_title_length(dvd_title_source(numbered_.titles[title], base_));
    const auto kept = length.ok() && length.value() > 0 ? std::optional<s64>(length.value()) : std::nullopt;
    lengths_.emplace(title, kept);
    return kept;
}

/// Segment item i is menu page i of the plan, and track i is title i. An item that is done stays at its last frame.
void VcdPreview::sync() {
    const auto& s = player_.state();
    const bool waits = s.mode == VcdPlayerMode::waiting;
    state_ = {};
    if (s.mode == VcdPlayerMode::stopped || s.item.kind == vcd::PlayRef::Kind::nothing) {
        return;
    }
    if (s.item.kind == vcd::PlayRef::Kind::segment) {
        const auto& at = plan_.pages[s.item.item];
        state_.mode = dvd::PlayerMode::menu;
        state_.menu = at.menu;
        state_.page = at.page;
        state_.time = waits ? std::max<s64>(menu_length_ - 1, 0) : s.time;
        return;
    }
    state_.mode = dvd::PlayerMode::title;
    state_.title = numbered_.titles[s.item.item].id;
    state_.time = waits ? title_length(s.item.item).value_or(0) : entry_time() + s.time;
}

}  // namespace dc::dub::app
