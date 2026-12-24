// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "page.hpp"

#include "shell.hpp"

#include <cstdio>
#include <utility>

namespace dc::dub::app {

/// Fills the title, the widths and the digit style, and turns sorting off.
ui::Column table_column(std::string title, f32 width, f32 flex, bool numeric) {
    ui::Column c;
    c.title = std::move(title);
    c.width = width;
    c.flex = flex;
    c.numeric = numeric;
    c.sortable = false;
    return c;
}

/// Formats the fields with zeros in front.
std::string date_text(const fs::DateTime& date) {
    if (!date.valid()) {
        return {};
    }
    char text[32];
    std::snprintf(text, sizeof(text), "%04d-%02d-%02d %02d:%02d", date.year, date.month, date.day, date.hour,
                  date.minute);
    return text;
}

/// Gives the shell to the page of dc_app, which shows the jobs in it.
PageBase::PageBase(ui::Root& root, Shell& shell, Post post)
    : dc::app::Page(root, std::move(post), &shell), shell_(shell) {}

}  // namespace dc::dub::app
