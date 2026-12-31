// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/cd/game_disc.hpp>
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

/// A game disc in a drive, with the reader that the disc needs. The members close in the opposite order: the reader
/// uses the drive until its end.
class GameDiscSource final : public fs::BlockSource {
public:
    /// Takes the drive and the open disc.
    GameDiscSource(std::unique_ptr<cd::Drive> drive, cd::GameDisc disc)
        : drive_(std::move(drive)), disc_(std::move(disc)), sectors_(*disc_.reader, static_cast<u64>(disc_.sectors)) {}

    /// Gives 2048.
    [[nodiscard]] u32 block_size() const noexcept override { return sectors_.block_size(); }
    /// Gives the sectors of the disc.
    [[nodiscard]] u64 block_count() const noexcept override { return sectors_.block_count(); }
    /// Reads sectors of the disc.
    Result<void> read(u64 first, u32 count, std::span<u8> out) override { return sectors_.read(first, count, out); }

private:
    std::unique_ptr<cd::Drive> drive_;
    cd::GameDisc disc_;
    DiscBlockSource sectors_;
};

}  // namespace

/// Finds the data track in the TOC (full TOC first, then the session information) and opens it.
Result<std::unique_ptr<ImageBrowser>> open_drive_browser(std::unique_ptr<cd::Drive> drive,
                                                         const BrowseOptions& options) {
    if (!drive) {
        return fail(ErrorCode::invalid_argument, "No drive");
    }
    // A drive that needs special commands for a game disc can give wrong facts for it, so this test is first.
    if (auto game = cd::open_game_disc(*drive); game.ok() && game.value()) {
        BrowseTrack whole;
        whole.end = static_cast<u64>(game.value()->sectors);
        whole.session_starts = {0};
        whole.disc = true;
        return open_source_browser(std::make_unique<GameDiscSource>(std::move(drive), std::move(*game.value())), whole,
                                   options);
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
