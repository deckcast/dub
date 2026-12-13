// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#pragma once

/// @file
/// The album data of a rip (artist, titles, year, genre, ISRCs) from CD-TEXT or MusicBrainz, and the
/// tags of the encoded files.

#include <deckcast/cd/cdtext.hpp>
#include <deckcast/dub/disc.hpp>
#include <deckcast/net/metadata.hpp>

#include <cstddef>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace dc::dub {

/// The front cover of an album: the bytes of a JPEG or PNG file.
struct CoverArt {
    std::string mime_type;        ///< "image/jpeg" or "image/png".
    std::vector<std::byte> data;  ///< The bytes of the image file.

    /// Gives the file extension of the image: ".jpg" or ".png".
    [[nodiscard]] const char* extension() const noexcept { return mime_type == "image/png" ? ".png" : ".jpg"; }
};

/// The data of one track of the album.
struct TrackMetadata {
    int number{0};             ///< The track number on the disc.
    std::string title;         ///< The title.
    std::string artist;        ///< The artist. Empty when it is the album artist.
    std::string composer;      ///< The composer, when known.
    std::string isrc;          ///< The ISRC, when known.
    std::string recording_id;  ///< The MusicBrainz recording ID, when known.
};

/// The data of the album on a disc.
struct AlbumMetadata {
    std::string artist;                 ///< The album artist.
    std::string title;                  ///< The album title.
    std::string date;                   ///< The release date: "YYYY", "YYYY-MM" or "YYYY-MM-DD".
    std::string genre;                  ///< The genre.
    std::string barcode;                ///< The UPC or EAN.
    std::string release_id;             ///< The MusicBrainz release ID, when the data came from MusicBrainz.
    std::string disc_id;                ///< The MusicBrainz disc ID.
    int disc_number{1};                 ///< The number of the disc in a set.
    int disc_count{1};                  ///< The number of discs in the set.
    std::vector<TrackMetadata> tracks;  ///< The tracks, in order.
    std::optional<CoverArt> cover;  ///< The front cover, when known. The rip puts it in each file and in the folder.

    /// Gives the track with a number, or nullptr.
    [[nodiscard]] const TrackMetadata* track(int number) const noexcept;
};

/// Makes the album data from the first CD-TEXT block. The track numbers come from first_track.
/// Fields that CD-TEXT does not have stay empty.
[[nodiscard]] AlbumMetadata album_from_cd_text(const cd::CdText& text, int first_track, int track_count);

/// Makes the album data from a MusicBrainz release and one of its media (an index into media). The
/// track numbers start at first_track. It uses matched_medium when medium is -1.
[[nodiscard]] AlbumMetadata album_from_release(const net::ReleaseInfo& release, int medium, int first_track);

/// Makes an album with empty titles for the track numbers, for a disc that no source knows.
[[nodiscard]] AlbumMetadata empty_album(int first_track, int track_count);

/// Picks the album data of a disc: the release at release_index (in the order of the MusicBrainz
/// match), else the CD-TEXT, else empty titles. The ISRCs and the disc ID of the disc fill the
/// fields that the source does not have.
[[nodiscard]] AlbumMetadata choose_album(const DiscInfo& disc, const std::vector<net::ReleaseInfo>& releases,
                                         int release_index);

/// Gives the album text for a CUE sheet. When the disc has CD-TEXT, the album title and performer and the title,
/// performer and songwriter of each track come from its first block, where it has a text; the other text comes
/// from album. The songwriter is in TrackMetadata::composer, which the CUE sheets write as SONGWRITER.
[[nodiscard]] AlbumMetadata cue_text_album(const DiscInfo& disc, const AlbumMetadata& album);

/// Gives the tags of the file of a track, with the FFmpeg key names that dc_media writes: artist,
/// album_artist, album, title, track ("3/12"), disc, date, genre, composer, and ISRC and the
/// MusicBrainz IDs when known. Empty values are left out. The track artist is the album artist when
/// the track has none.
[[nodiscard]] std::vector<std::pair<std::string, std::string>> track_tags(const AlbumMetadata& album, int number,
                                                                          int track_total);

}  // namespace dc::dub
