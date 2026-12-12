// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#pragma once

/// @file
/// The state of a writable disc in a drive: blank, appendable or closed, rewritable or not, the
/// sessions, the used and the free space. And the erasure of a rewritable disc (CD-RW).

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/cd/drive.hpp>
#include <deckcast/cd/mmc.hpp>

#include <string>

namespace dc::dub {

/// The state of the disc in a drive.
struct MediaState {
    cd::DiscStatus status{cd::DiscStatus::other};  ///< Empty (blank), incomplete (appendable) or complete (closed).
    bool erasable{false};                          ///< True for a rewritable disc (CD-RW).
    int sessions{0};                               ///< The sessions on the disc. A blank disc has 0.
    int tracks{0};                                 ///< The tracks on the disc.
    s32 capacity{0};                               ///< The sectors of the whole program area, or 0 when not known.
    s32 used{0};                                   ///< The sectors in use, from LBA 0.
    s32 free{0};                                   ///< The sectors that a write can still use.
};

/// Reads the state of the disc: READ DISC INFORMATION, and for an appendable disc READ TRACK
/// INFORMATION of the next track. It fails with the error of the drive, for example when there is no
/// disc, and with unsupported when the drive cannot write (no disc information).
[[nodiscard]] Result<MediaState> read_media_state(cd::Drive& drive);

/// Describes a state in one line, for example "Blank CD-RW: 79:59.74 free (737.0 MB of data)" or
/// "Closed CD-R: 1 session, 12 tracks, 52:10.33 used".
[[nodiscard]] std::string describe_media(const MediaState& state);

/// Erases a CD-RW: minimal (the table of contents, about a minute) or full (the whole disc, as long as a
/// write). It waits until the drive is ready. It fails with unsupported when the disc is not
/// rewritable, and with the error of the drive.
[[nodiscard]] Result<void> erase_media(cd::Drive& drive, bool full);

}  // namespace dc::dub
