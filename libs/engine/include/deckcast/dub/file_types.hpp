// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#pragma once

/// @file
/// The files that Dub opens from the file manager. The list is app/file_types.json. dc_add_file_types of core makes the
/// function from it. See docs/file-types.md.

#include <deckcast/base/file_types.hpp>

namespace dc::dub {

/// Gives the file types of the window program: the projects of Dub and the disc images. The build makes the function
/// for each program, so it is not in the engine library.
[[nodiscard]] FileTypeSet file_types();

}  // namespace dc::dub
