// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "deckcast/dub/media_state.hpp"

#include <deckcast/base/text_format.hpp>
#include <deckcast/cd/burn.hpp>

#include "deckcast/dub/time_format.hpp"

#include <algorithm>
#include <vector>

namespace dc::dub {

namespace {

/// The bytes of a Mode 1 data sector, for the data size of the free space.
constexpr u64 kDataSectorBytes = 2048;

/// Reads READ TRACK INFORMATION of the next track to write (the invisible track).
Result<cd::TrackInformation> next_track(cd::Drive& drive) {
    std::vector<u8> data(36);
    auto status = drive.run(cd::read_track_information_cdb(cd::invisible_track, static_cast<u16>(data.size())), data,
                            cd::DataDirection::from_device);
    if (!status.ok()) {
        return status.error();
    }
    if (!status.value().good()) {
        return fail(ErrorCode::unsupported, "The drive gave no track information");
    }
    return cd::parse_track_information(data);
}

}  // namespace

/// Reads the disc information, then the next track for an appendable disc, or the TOC for a closed one.
Result<MediaState> read_media_state(cd::Drive& drive) {
    if (auto ready = drive.ready(); !ready.ok()) {
        return ready.error();
    }
    auto info = drive.read_disc_information();
    if (!info.ok()) {
        return info.error();
    }
    const auto& d = info.value();
    MediaState state;
    state.status = d.status;
    state.erasable = d.erasable;
    switch (d.status) {
        case cd::DiscStatus::empty:
            state.capacity = std::max<s32>(d.last_lead_out, 0);
            state.free = state.capacity;
            break;
        case cd::DiscStatus::incomplete: {
            // The last session is open or empty; the sessions before it are closed.
            state.sessions = d.last_session == cd::DiscStatus::empty ? std::max(d.sessions - 1, 0) : d.sessions;
            state.tracks = d.last_session == cd::DiscStatus::empty
                               ? std::max(d.last_session_first_track - d.first_track, 0)
                               : std::max(d.last_session_last_track - d.first_track + 1, 0);
            auto track = next_track(drive);
            if (!track.ok()) {
                return track.error();
            }
            const auto& t = track.value();
            state.used = t.next_writable_valid ? t.next_writable : t.track_start;
            state.free = std::max<s32>(t.free_blocks, 0);
            state.capacity = state.used + state.free;
            break;
        }
        case cd::DiscStatus::complete: {
            state.sessions = d.sessions;
            state.tracks = std::max(d.last_session_last_track - d.first_track + 1, 0);
            if (auto toc = drive.read_toc(); toc.ok()) {
                state.used = toc.value().leadout;
                if (state.tracks == 0) {
                    state.tracks = static_cast<int>(toc.value().tracks.size());
                }
            }
            break;
        }
        case cd::DiscStatus::other: break;
    }
    return state;
}

/// Gives the kind, the sessions and tracks, and the used or free space.
std::string describe_media(const MediaState& state) {
    const std::string kind = state.erasable ? "CD-RW" : "CD-R";
    const auto free_text = [&] {
        return format_sector_time(state.free) + " free (" +
               format_size(static_cast<u64>(state.free) * kDataSectorBytes) + " of data)";
    };
    const auto layout_text = [&] {
        return std::to_string(state.sessions) + (state.sessions == 1 ? " session, " : " sessions, ") +
               std::to_string(state.tracks) + (state.tracks == 1 ? " track" : " tracks");
    };
    switch (state.status) {
        case cd::DiscStatus::empty: return "Blank " + kind + ": " + free_text();
        case cd::DiscStatus::incomplete: return "Appendable " + kind + ": " + layout_text() + ", " + free_text();
        case cd::DiscStatus::complete:
            return "Closed " + kind + ": " + layout_text() +
                   (state.used > 0 ? ", " + format_sector_time(state.used) + " used" : "") +
                   (state.erasable ? ". Erase it to write again" : "");
        case cd::DiscStatus::other: break;
    }
    return "The disc cannot be written";
}

/// Checks that the disc is rewritable, then erases it with BLANK and waits.
Result<void> erase_media(cd::Drive& drive, bool full) {
    auto state = read_media_state(drive);
    if (!state.ok()) {
        return state.error();
    }
    if (!state.value().erasable) {
        return fail(ErrorCode::unsupported, "The disc is not rewritable: only a CD-RW can be erased");
    }
    return cd::blank_disc(drive, full ? cd::BlankType::full : cd::BlankType::minimal);
}

/// Finds the first disc of the table that is large enough.
const MediaCapacity* smallest_media_for(s64 sectors) noexcept {
    for (const auto& media : kMediaCapacities) {
        if (sectors <= media.sectors) {
            return &media;
        }
    }
    return nullptr;
}

}  // namespace dc::dub
