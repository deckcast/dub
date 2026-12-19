// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#pragma once

/// @file
/// The menu items of the erase modes, which the Partitions page (erase a partition or the drive) and the Explore ›
/// Files page (secure erase of files and of free space) share.

#include <deckcast/dub/partition_plan.hpp>
#include <deckcast/ui/ui.hpp>

#include <array>
#include <functional>
#include <utility>
#include <vector>

namespace dc::dub::app {

/// Gives one menu item for each erase mode: the quick erase of the signatures first when quick is true, then the
/// three secure modes. A click calls pick with the mode.
[[nodiscard]] inline std::vector<ui::MenuItem> erase_mode_items(bool quick, bool enabled,
                                                                const std::function<void(EraseMode)>& pick) {
    static constexpr std::array<std::pair<EraseMode, const char*>, 4> kModes{{
        {EraseMode::signatures, "Quick: the signatures (first and last MiB)"},
        {EraseMode::zeros, "Secure: zeros, with a check"},
        {EraseMode::random, "Secure: random bytes"},
        {EraseMode::three_pass, "Secure: three passes, with a check"},
    }};
    std::vector<ui::MenuItem> items;
    for (const auto& [mode, text] : kModes) {
        if (mode == EraseMode::signatures && !quick) {
            continue;
        }
        const EraseMode m = mode;
        ui::MenuItem item(text, [pick, m] { pick(m); });
        item.enabled = enabled;
        items.push_back(std::move(item));
    }
    return items;
}

}  // namespace dc::dub::app
