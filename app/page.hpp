// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#pragma once

/// @file
/// The shared parts of the pages of the window: PageBase, which adds the shell to the page class of dc_app, and the
/// functions that make the table columns and the date texts. A page that works in the background also derives from
/// dc::BackgroundWorker.

#include <deckcast/app/page.hpp>
#include <deckcast/base/background_worker.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/fs/volume.hpp>
#include <deckcast/ui/ui.hpp>

#include <string>

namespace dc::dub::app {

class Shell;

/// Runs a function on the UI thread. A worker thread sends its results back with it.
using Post = dc::app::Post;

/// Gives a table column that a click on the header does not sort.
[[nodiscard]] ui::Column table_column(std::string title, f32 width, f32 flex, bool numeric = false);

/// Gives a date as "YYYY-MM-DD HH:MM", or an empty text for a date that is not set.
[[nodiscard]] std::string date_text(const fs::DateTime& date);

/// The base class of each page of the window: a page of dc_app that also knows the shell. The shell gives the column of
/// the page and shows its jobs. The root and the shell must live longer than the page.
class PageBase : public dc::app::Page {
protected:
    /// Keeps the root, the shell and the post function.
    PageBase(ui::Root& root, Shell& shell, Post post);

    Shell& shell_;  ///< The shell that holds the page.
};

}  // namespace dc::dub::app
