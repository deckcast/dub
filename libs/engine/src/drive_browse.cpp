// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/dub/data_session.hpp>
#include <deckcast/dub/drive_browse.hpp>
#include <deckcast/dub/media_state.hpp>

#include <algorithm>
#include <string>
#include <utility>

namespace dc::dub {

namespace {

/// Keeps the drive of an OwnedDriveSource. As the first base class, it closes the drive after the source.
struct DriveHolder {
    std::unique_ptr<cd::Drive> drive;  ///< The drive that the source reads.
};

/// The sectors of the disc in a drive, with the drive.
class OwnedDriveSource final : private DriveHolder, public DriveBlockSource {
public:
    /// Takes the drive and makes a source of its first blocks sectors.
    OwnedDriveSource(std::unique_ptr<cd::Drive> owned, u64 blocks)
        : DriveHolder{std::move(owned)}, DriveBlockSource(*drive, blocks) {}
};

}  // namespace

/// Finds the data track in the TOC (full TOC first, then the session information) and opens it.
Result<std::unique_ptr<ImageBrowser>> open_drive_browser(std::unique_ptr<cd::Drive> drive,
                                                         const BrowseOptions& options) {
    if (!drive) {
        return fail(ErrorCode::invalid_argument, "No drive");
    }
    auto state = read_media_state(*drive);
    if (!state.ok()) {
        return state.error();
    }
    if (state.value().status == cd::DiscStatus::empty || state.value().used <= 0) {
        return fail(ErrorCode::not_found, "The disc is blank");
    }
    BrowseTrack track;
    track.end = static_cast<u64>(state.value().used);
    bool found = false;
    if (auto toc = drive->read_best_toc(); toc.ok() && toc.value().valid()) {
        const auto& t = toc.value();
        int sessions = 0;
        for (usize i = 0; i < t.tracks.size(); ++i) {
            sessions = std::max(sessions, t.tracks[i].session);
            if (t.tracks[i].audio || (options.session && t.tracks[i].session != *options.session)) {
                continue;
            }
            // The first data track of each session; a later session takes the place of an earlier one.
            if (!found || t.tracks[i].session != track.session) {
                track.session_starts.push_back(static_cast<u64>(std::max(t.tracks[i].lba, 0)));
                track.session = t.tracks[i].session;
                track.track = t.tracks[i].number;
                track.start = static_cast<u64>(std::max(t.tracks[i].lba, 0));
                track.end = static_cast<u64>(std::max(t.track_end(i), t.tracks[i].lba));
                found = true;
            }
        }
        track.sessions = std::max(sessions, 1);
        if (!found) {
            return fail(ErrorCode::not_found, options.session
                                                  ? "Session " + std::to_string(*options.session) + " has no data track"
                                                  : std::string("The disc has no data track"));
        }
    } else {
        auto info = drive->read_session_info();
        if (!info.ok()) {
            return info.error();
        }
        const int last = std::max(info.value().last_session, 1);
        if (options.session && *options.session != last) {
            return fail(ErrorCode::unsupported,
                        "The drive gives only the last session (" + std::to_string(last) + ") of the disc");
        }
        if (!info.value().data) {
            return fail(ErrorCode::not_found, "The last session of the disc has no data track");
        }
        track.session = last;
        track.sessions = last;
        track.track = info.value().first_track;
        track.start = static_cast<u64>(std::max(info.value().start, 0));
    }
    if (track.end <= track.start) {
        return fail(ErrorCode::not_found, "The data track of the disc is empty");
    }
    track.disc = true;
    // The volume of a later session also points to files of earlier sessions, so the source starts at sector 0.
    const u64 end = track.end;
    return open_source_browser(std::make_unique<OwnedDriveSource>(std::move(drive), end), track, options);
}

}  // namespace dc::dub
