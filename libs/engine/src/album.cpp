// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "deckcast/dub/album.hpp"

#include <deckcast/base/types.hpp>

#include <algorithm>

namespace dc::dub {

/// Finds the track by its number.
const TrackMetadata* AlbumMetadata::track(int number) const noexcept {
    const auto it = std::find_if(tracks.begin(), tracks.end(), [number](const auto& t) { return t.number == number; });
    return it == tracks.end() ? nullptr : &*it;
}

/// Makes one item for each track number, with no text.
AlbumMetadata empty_album(int first_track, int track_count) {
    AlbumMetadata album;
    for (int i = 0; i < track_count; ++i) {
        TrackMetadata track;
        track.number = first_track + i;
        album.tracks.push_back(track);
    }
    return album;
}

/// Copies the album and track text of the first block. A track performer that is the same as the
/// album performer stays empty, so that the tags do not repeat it.
AlbumMetadata album_from_cd_text(const cd::CdText& text, int first_track, int track_count) {
    AlbumMetadata album = empty_album(first_track, track_count);
    if (text.blocks.empty()) {
        return album;
    }
    const auto& block = text.blocks.front();
    album.artist = block.album.performer;
    album.title = block.album.title;
    album.barcode = block.album.code;
    album.genre = block.genre_text;
    for (auto& track : album.tracks) {
        const int index = track.number - block.first_track;
        if (index < 0 || static_cast<usize>(index) >= block.tracks.size()) {
            continue;
        }
        const auto& entry = block.tracks[static_cast<usize>(index)];
        track.title = entry.title;
        track.artist = entry.performer == album.artist ? std::string{} : entry.performer;
        track.composer = entry.composer;
        track.isrc = entry.code;
    }
    return album;
}

/// Copies the release fields and the tracks of the medium.
AlbumMetadata album_from_release(const net::ReleaseInfo& release, int medium, int first_track) {
    if (medium < 0) {
        medium = std::max(release.matched_medium, 0);
    }
    AlbumMetadata album;
    album.artist = release.artist;
    album.title = release.title;
    album.date = release.date;
    album.barcode = release.barcode;
    album.release_id = release.source == "musicbrainz" ? release.id : std::string{};
    album.disc_count = std::max(static_cast<int>(release.media.size()), 1);
    if (static_cast<usize>(medium) >= release.media.size()) {
        return album;
    }
    const auto& m = release.media[static_cast<usize>(medium)];
    album.disc_number = m.position;
    if (!m.disc_ids.empty()) {
        album.disc_id = m.disc_ids.front();
    }
    int number = first_track;
    for (const auto& t : m.tracks) {
        TrackMetadata track;
        track.number = number++;
        track.title = t.title;
        track.artist = t.artist == album.artist ? std::string{} : t.artist;
        track.recording_id = t.recording_id;
        if (!t.isrcs.empty()) {
            track.isrc = t.isrcs.front();
        }
        album.tracks.push_back(std::move(track));
    }
    return album;
}

/// Uses the first source that has data, then adds the facts of the disc.
AlbumMetadata choose_album(const DiscInfo& disc, const std::vector<net::ReleaseInfo>& releases, int release_index) {
    const int first = disc.first_audio_track();
    const int count = disc.audio_track_count();
    AlbumMetadata album;
    if (release_index >= 0 && static_cast<usize>(release_index) < releases.size()) {
        album = album_from_release(releases[static_cast<usize>(release_index)], -1, first);
    } else if (disc.cd_text) {
        album = album_from_cd_text(*disc.cd_text, first, count);
    } else {
        album = empty_album(first, count);
    }
    // A release can have fewer tracks than the disc, for example with a data track. Add the missing numbers.
    for (int n = first; n < first + count; ++n) {
        if (album.track(n) == nullptr) {
            TrackMetadata t;
            t.number = n;
            album.tracks.push_back(t);
        }
    }
    std::sort(album.tracks.begin(), album.tracks.end(),
              [](const auto& a, const auto& b) { return a.number < b.number; });
    if (album.disc_id.empty()) {
        album.disc_id = disc.musicbrainz_id;
    }
    if (album.barcode.empty()) {
        album.barcode = disc.mcn;
    }
    for (auto& t : album.tracks) {
        const int index = t.number - first;
        if (t.isrc.empty() && index >= 0 && static_cast<usize>(index) < disc.isrcs.size()) {
            t.isrc = disc.isrcs[static_cast<usize>(index)];
        }
    }
    return album;
}

/// Puts each CD-TEXT text of the first block over the text of the album.
AlbumMetadata cue_text_album(const DiscInfo& disc, const AlbumMetadata& album) {
    AlbumMetadata out = album;
    if (!disc.cd_text || disc.cd_text->blocks.empty()) {
        return out;
    }
    const auto& block = disc.cd_text->blocks.front();
    const auto set = [](std::string& field, const std::string& text) {
        if (!text.empty()) {
            field = text;
        }
    };
    set(out.title, block.album.title);
    set(out.artist, block.album.performer);
    for (usize i = 0; i < block.tracks.size(); ++i) {
        const auto& entry = block.tracks[i];
        const int number = block.first_track + static_cast<int>(i);
        auto it =
            std::find_if(out.tracks.begin(), out.tracks.end(), [number](const auto& t) { return t.number == number; });
        if (it == out.tracks.end()) {
            TrackMetadata t;
            t.number = number;
            out.tracks.push_back(t);
            it = out.tracks.end() - 1;
        }
        set(it->title, entry.title);
        if (!entry.performer.empty()) {
            it->artist = entry.performer == out.artist ? std::string{} : entry.performer;
        }
        set(it->composer, entry.songwriter);
    }
    std::sort(out.tracks.begin(), out.tracks.end(), [](const auto& a, const auto& b) { return a.number < b.number; });
    return out;
}

/// Adds each tag that has a value.
std::vector<std::pair<std::string, std::string>> track_tags(const AlbumMetadata& album, int number, int track_total) {
    std::vector<std::pair<std::string, std::string>> tags;
    auto add = [&tags](const char* key, const std::string& value) {
        if (!value.empty()) {
            tags.emplace_back(key, value);
        }
    };
    const TrackMetadata* track = album.track(number);
    const std::string artist = track != nullptr && !track->artist.empty() ? track->artist : album.artist;
    add("artist", artist);
    add("album_artist", album.artist);
    add("album", album.title);
    add("title", track != nullptr ? track->title : std::string{});
    add("track", std::to_string(number) + "/" + std::to_string(track_total));
    if (album.disc_count > 1) {
        add("disc", std::to_string(album.disc_number) + "/" + std::to_string(album.disc_count));
    }
    add("date", album.date);
    add("genre", album.genre);
    if (track != nullptr) {
        add("composer", track->composer);
        add("ISRC", track->isrc);
        add("MUSICBRAINZ_TRACKID", track->recording_id);
    }
    add("BARCODE", album.barcode);
    add("MUSICBRAINZ_ALBUMID", album.release_id);
    add("MUSICBRAINZ_DISCID", album.disc_id);
    return tags;
}

}  // namespace dc::dub
