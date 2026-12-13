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

#include <array>
#include <string>
#include <string_view>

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

/// The capacity of one kind of blank disc, in 2048-byte sectors.
struct MediaCapacity {
    std::string_view name;   ///< The name for lists, for example "DVD+R DL (8.5 GB)".
    cd::MediaFamily family;  ///< CD, DVD or BD.
    s64 sectors{0};          ///< The data sectors that the disc holds (Mode 1 on a CD).
    s32 layer0{0};           ///< The largest layer 0 of a dual-layer DVD, or 0 for one layer.
};

/// The capacities of the common blank discs, from the smallest. The CD values are the program area
/// of the disc less the lead-out and the gaps of a data track. The values of DVD-R DL and DVD-9 are
/// the common values of these media; a drive gives the real values of the disc in it.
inline constexpr std::array<MediaCapacity, 15> kMediaCapacities{{
    {"CD-R 74 min (650 MB)", cd::MediaFamily::cd, 332'845, 0},
    {"CD-R 80 min (700 MB)", cd::MediaFamily::cd, 359'845, 0},
    {"CD-R 90 min (790 MB)", cd::MediaFamily::cd, 404'845, 0},
    {"CD-R 99 min (870 MB)", cd::MediaFamily::cd, 449'845, 0},
    {"DVD-RAM (4.7 GB)", cd::MediaFamily::dvd, 2'236'704, 0},
    {"DVD-5 (4.7 GB)", cd::MediaFamily::dvd, 2'294'912, 0},
    {"DVD+R (4.7 GB)", cd::MediaFamily::dvd, 2'295'104, 0},
    {"DVD-R (4.7 GB)", cd::MediaFamily::dvd, 2'298'496, 0},
    {"DVD-9 (8.5 GB)", cd::MediaFamily::dvd, 4'169'920, 2'084'960},
    {"DVD-R DL (8.5 GB)", cd::MediaFamily::dvd, 4'171'712, 2'085'856},
    {"DVD+R DL (8.5 GB)", cd::MediaFamily::dvd, 4'173'824, 2'086'912},
    {"BD-R (25 GB)", cd::MediaFamily::bd, 12'219'392, 0},
    {"BD-R DL (50 GB)", cd::MediaFamily::bd, 24'438'784, 0},
    {"BD-R XL TL (100 GB)", cd::MediaFamily::bd, 48'878'592, 0},
    {"BD-R XL QL (128 GB)", cd::MediaFamily::bd, 62'500'864, 0},
}};

/// Gives the smallest disc of kMediaCapacities that holds sectors sectors, or nullptr when no disc holds them.
[[nodiscard]] const MediaCapacity* smallest_media_for(s64 sectors) noexcept;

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
