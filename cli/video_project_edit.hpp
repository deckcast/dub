// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The actions that change the menus and the titles of a project. The dvd and vcd commands share them.

#include "options.hpp"

#include <deckcast/dvd/check.hpp>
#include <deckcast/dvd/project.hpp>

#include <vector>

namespace dc::dub::cli {

/// The result of edit_video_project() when the project changed and must be saved.
inline constexpr int kProjectChanged = -1;

/// Prints the menus, titles, playlists and scripts of a project with their ids.
void print_parts(const dvd::Project& project);

/// Prints the issues of a check. Gives the exit code: 2 when there is an error, else 0.
int print_issues(const std::vector<dvd::Issue>& issues);

/// Runs one of the actions add-title, add-slideshow, add-chapter, scenes, add-button, menu, script and start-script on
/// a project. Gives kProjectChanged, or the exit code when there is nothing to save.
int edit_video_project(const Options& o, dvd::Project& project);

}  // namespace dc::dub::cli
