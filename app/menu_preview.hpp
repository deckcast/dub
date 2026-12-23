// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The players of the menu canvas (DvdMenuView). MenuPreview is what the canvas needs: the state to show, the time, the
/// keys and the pointer. DvdPreview runs a dvd::Player, whose viewer moves a highlight with the arrow keys. VcdPreview
/// runs a VcdPlayer, whose viewer types the number of a button.

#include <deckcast/base/types.hpp>
#include <deckcast/dub/vcd_player.hpp>
#include <deckcast/dub/vcd_project.hpp>
#include <deckcast/dvd/navigation.hpp>
#include <deckcast/dvd/project.hpp>
#include <deckcast/ui/ui.hpp>

#include <filesystem>
#include <map>
#include <optional>
#include <string>

namespace dc::dub::app {

/// A player that the canvas shows. A new player has started.
class MenuPreview {
public:
    /// Destroys the player.
    virtual ~MenuPreview() = default;
    MenuPreview(const MenuPreview&) = delete;
    MenuPreview& operator=(const MenuPreview&) = delete;
    MenuPreview(MenuPreview&&) = delete;
    MenuPreview& operator=(MenuPreview&&) = delete;

    /// Gives the project that the canvas draws. It can be a copy with changed labels.
    [[nodiscard]] virtual dvd::Project& project() noexcept = 0;
    /// Gives the part that shows: a menu page, a title or nothing.
    [[nodiscard]] virtual const dvd::PlayerState& state() const noexcept = 0;
    /// Tells if the disc has colour sets that show the selected button.
    [[nodiscard]] virtual bool highlights() const noexcept = 0;
    /// Gives the sentence that tells the user the keys.
    [[nodiscard]] virtual std::string help() const = 0;
    /// Moves the time on. menu_length is the time that the shown menu page plays.
    virtual void advance(s64 ticks, s64 menu_length) = 0;
    /// Takes a key of the keyboard. It gives false for a key that the player does not use.
    virtual bool key(const ui::KeyEvent& event) = 0;
    /// The pointer moved to a button of the page.
    virtual void point_at(u64 button) = 0;
    /// The user clicked a button of the page.
    virtual void press(u64 button) = 0;

protected:
    /// Makes the interface.
    MenuPreview() = default;
};

/// The preview of a DVD: the arrow keys select a button, Enter or the space bar presses it, and Esc is the menu key.
class DvdPreview final : public MenuPreview {
public:
    /// Starts the player. The project must live longer than the preview and must not change.
    explicit DvdPreview(dvd::Project& project);

    /// Gives the project of the page.
    [[nodiscard]] dvd::Project& project() noexcept override { return *project_; }
    /// Gives the state of the player.
    [[nodiscard]] const dvd::PlayerState& state() const noexcept override { return player_.state(); }
    /// A DVD has highlights.
    [[nodiscard]] bool highlights() const noexcept override { return true; }
    /// Names the arrow keys, Enter and Esc.
    [[nodiscard]] std::string help() const override;
    /// Gives the time to the player. The length of a title is not known: the menu key ends it.
    void advance(s64 ticks, s64 menu_length) override;
    /// Moves the selection, presses the button or goes to the menu.
    bool key(const ui::KeyEvent& event) override;
    /// Selects the button.
    void point_at(u64 button) override;
    /// Selects the button and presses it.
    void press(u64 button) override;

private:
    dvd::Project* project_;
    dvd::Player player_;
};

/// The preview of a Video CD. The digits type a number, Right and Page Down are Next, Left and Page Up are Previous,
/// Esc and Backspace are Return, Enter takes the typed number or is the Default key, and End goes to the end of the
/// item. The menus have the numbers of the buttons in their labels, as on the disc.
class VcdPreview final : public MenuPreview {
public:
    /// The time after the last digit until a number acts that could get one more digit.
    static constexpr s64 number_time = 2 * dvd::kTicksPerSecond;

    /// Plans the disc of the project and starts the player. The base folder is the folder of relative paths; the player
    /// reads the length of a video there when its title starts.
    VcdPreview(const VcdProject& project, std::filesystem::path base);

    /// Gives the copy of the menus with the numbers.
    [[nodiscard]] dvd::Project& project() noexcept override { return numbered_; }
    /// Gives the menu page or the title of the item that plays.
    [[nodiscard]] const dvd::PlayerState& state() const noexcept override { return state_; }
    /// A Video CD has no highlights.
    [[nodiscard]] bool highlights() const noexcept override { return false; }
    /// Names the number keys and the other keys.
    [[nodiscard]] std::string help() const override;
    /// Gives the time to the player with the length of the item, and ends the wait for one more digit.
    void advance(s64 ticks, s64 menu_length) override;
    /// Takes a digit or a key of the remote control.
    bool key(const ui::KeyEvent& event) override;
    /// Does nothing: a Video CD does not follow a pointer.
    void point_at(u64 /*button*/) override {}
    /// Takes the number of the button, or the key that does the work of a button without a number.
    void press(u64 button) override;

private:
    /// Adds a digit to the typed number. The number acts at once when it cannot get one more digit.
    void digit(u32 value);
    /// Gives the typed number to the player.
    void take_number();
    /// Gives the largest number that does something now.
    [[nodiscard]] u32 largest_number() const noexcept;
    /// Gives the ticks from the start of the track to the item that plays.
    [[nodiscard]] s64 entry_time() const noexcept;
    /// Gives the length of a title in ticks, or nothing when it is not known. The first call reads the files.
    [[nodiscard]] std::optional<s64> title_length(usize title);
    /// Changes the state of the player into the state of the canvas.
    void sync();

    std::filesystem::path base_;
    dvd::Project numbered_;
    VcdDiscPlan plan_;
    VcdPlayer player_;
    dvd::PlayerState state_;
    std::map<usize, std::optional<s64>> lengths_;  ///< The lengths of the titles that were read.
    s64 menu_length_{0};                           ///< The time that the shown menu page plays.
    u32 typed_{0};                                 ///< The digits so far, or 0.
    s64 typed_for_{0};                             ///< The ticks since the last digit.
};

}  // namespace dc::dub::app
