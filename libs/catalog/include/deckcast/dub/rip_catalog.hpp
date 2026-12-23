// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#pragma once

/// @file
/// The rip catalog: Dub's part of the shared DeckCast database. After a rip, the catalog adds the
/// files to the music library and records the rip (the disc, the drive, the CRCs and the AccurateRip
/// result of each track) in the tables of the module "dub". All changes go into the change log with
/// the origin "dub", so Floor, Air, Label and Vox see the new tracks.
///
/// A RipCatalog is for one thread at a time, as its connection is. Do not use it on the UI thread:
/// a server database can be slow.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/db/changes.hpp>
#include <deckcast/db/connection.hpp>
#include <deckcast/db/migrate.hpp>
#include <deckcast/dub/album.hpp>
#include <deckcast/dub/disc.hpp>
#include <deckcast/dub/rip_session.hpp>
#include <deckcast/library/library.hpp>

#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace dc::dub {

/// The origin of the changes of Dub in the change log.
inline constexpr std::string_view kCatalogOrigin = "dub";

/// The schema module of the Dub tables in the shared database.
inline constexpr std::string_view kCatalogModule = "dub";

/// The schema version of the Dub tables that this code writes.
inline constexpr int kCatalogSchemaVersion = 3;

/// The ID of a rip in the catalog. IDs start at 1.
using RipId = s64;

/// One track of a recorded rip.
struct RipTrackRecord {
    int number{0};                             ///< The track number on the disc.
    std::optional<library::TrackId> track_id;  ///< The track in the library, or nothing when it was not added.
    std::filesystem::path file;                ///< The output file.
    u32 copy_crc{0};                           ///< The CRC-32 of the TOC range of the track.
    u32 file_crc{0};                           ///< The CRC-32 of the audio in the file.
    u32 accuraterip_v1{0};                     ///< The AccurateRip v1 checksum.
    u32 accuraterip_v2{0};                     ///< The AccurateRip v2 checksum.
    std::optional<int> accurate_confidence;    ///< The confidence of the match, or nothing when not checked.
    std::optional<int> accuraterip_total;      ///< The total confidence of all entries, or nothing.
    int suspicious_sectors{0};                 ///< The sectors where no reads agreed.
    s64 extra_reads{0};                        ///< The reads after the first reads of each sector.
    f64 peak{0.0};                             ///< The largest sample magnitude, 0 to 1.
    std::string encode_error;                  ///< Why the encode failed, or empty.
    std::string hdcd;  ///< What the HDCD decoder found (see hdcd_summary()), or empty when the file has no HDCD.
    std::filesystem::path hdcd_file;  ///< The decoded 24-bit file, or empty.
    /// The CRC-32 of the test read (see TestRead), or nothing when the rip had no test read. It covers the same
    /// range as copy_crc, which is the CRC after a CTDB repair.
    std::optional<u32> test_crc;

    /// Compares all the fields.
    friend bool operator==(const RipTrackRecord&, const RipTrackRecord&) = default;
};

/// One recorded rip of a disc.
struct RipRecord {
    RipId id{0};                         ///< The ID. 0 until the catalog stores the rip.
    s64 ripped_at_ms{0};                 ///< When the rip ended, in milliseconds since 1970 (UTC).
    std::string musicbrainz_disc_id;     ///< The MusicBrainz disc ID.
    std::string accuraterip_disc;        ///< The AccurateRip disc identity, as its database file name.
    std::string release_id;              ///< The MusicBrainz release ID, or empty.
    std::string artist;                  ///< The album artist.
    std::string album;                   ///< The album title.
    std::string drive;                   ///< The vendor, product and firmware revision of the drive.
    int read_offset{0};                  ///< The read offset in samples.
    std::string gap_mode;                ///< The gap mode, as to_string(GapMode) gives it.
    std::filesystem::path cue_sheet;     ///< The CUE sheet, or empty.
    std::filesystem::path log;           ///< The rip log, or empty.
    bool ok{false};                      ///< True when all tracks were secure, encoded and (when checked) accurate.
    std::vector<RipTrackRecord> tracks;  ///< The tracks, in order.

    /// Compares all the fields.
    friend bool operator==(const RipRecord&, const RipRecord&) = default;
};

/// Makes the record of a rip from its inputs and its report. The library track IDs stay empty.
[[nodiscard]] RipRecord make_rip_record(const DiscInfo& disc, const AlbumMetadata& album, const RipSettings& settings,
                                        const RipReport& report, s64 ripped_at_ms);

/// Gives the schema steps of the Dub tables for a back end.
[[nodiscard]] std::span<const db::Migration> catalog_schema(db::Backend backend) noexcept;

/// The result of RipCatalog::add_rip().
struct AddedRip {
    RipId id{0};                     ///< The ID of the new rip.
    int added{0};                    ///< The files that are new in the library.
    int updated{0};                  ///< The files that were in the library already, read again.
    std::vector<std::string> notes;  ///< The files that the library could not read, with the reason.
};

/// Dub's part of the shared database.
class RipCatalog {
public:
    /// Opens the shared database of the user: the profile that db::find_profile() finds, or the
    /// default SQLite file. Makes or updates the library tables and the Dub tables.
    [[nodiscard]] static Result<std::unique_ptr<RipCatalog>> open_shared();

    /// Uses a connection that is already open. Makes or updates the library tables and the Dub tables.
    [[nodiscard]] static Result<std::unique_ptr<RipCatalog>> open(std::unique_ptr<db::Connection> connection);

    /// Closes the database.
    ~RipCatalog();

    RipCatalog(const RipCatalog&) = delete;
    RipCatalog& operator=(const RipCatalog&) = delete;

    /// Gives the music library of the database.
    [[nodiscard]] library::Library& library() noexcept { return *library_; }

    /// Gives the name of the database for people, for example "deckcast.sqlite" or "Studio A".
    [[nodiscard]] const std::string& name() const noexcept { return name_; }

    /// Changes the name for people, for example to the file name of a database file.
    void set_name(std::string name) { name_ = std::move(name); }

    /// Adds the output files of the rip to the library and records the rip, in one transaction.
    /// A file that the library cannot read gets no track ID and a note; the rip is still recorded.
    /// Files that do not exist (for example after a failed encode) are skipped with a note.
    [[nodiscard]] Result<AddedRip> add_rip(const RipRecord& rip);

    /// Gives the rips of a disc, newest first, found by the MusicBrainz disc ID or, when that is
    /// empty, by the AccurateRip disc identity.
    [[nodiscard]] Result<std::vector<RipRecord>> rips_of_disc(const DiscInfo& disc);

    /// Gives a rip with its tracks, or nothing when the ID is not in the catalog.
    [[nodiscard]] Result<std::optional<RipRecord>> find_rip(RipId id);

    /// Gives the number of rips.
    [[nodiscard]] Result<s64> rip_count();

private:
    /// Keeps the library and the change log.
    RipCatalog(std::unique_ptr<library::Library> library, db::ChangeLog changes, std::string name) noexcept;

    /// Gives the rips that a WHERE clause with one parameter selects, newest first, with their tracks.
    [[nodiscard]] Result<std::vector<RipRecord>> select_rips(std::string_view where, const db::Value& value);

    std::unique_ptr<library::Library> library_;
    db::ChangeLog changes_;
    std::string name_;
};

}  // namespace dc::dub
