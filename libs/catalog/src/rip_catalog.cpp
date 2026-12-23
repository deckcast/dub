// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/dub/rip_catalog.hpp>

#include <deckcast/base/path.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/db/profile.hpp>
#include <deckcast/dub/gap_plan.hpp>
#include <deckcast/dub/hdcd_scan.hpp>

#include <algorithm>
#include <chrono>
#include <system_error>
#include <utility>

namespace dc::dub {

namespace {

/// The columns of a rip, in the order of the queries.
constexpr std::string_view kRipColumns =
    "id, ripped_at_ms, musicbrainz_disc_id, accuraterip_disc, release_id, artist, album, drive, read_offset, "
    "gap_mode, cue_sheet, log_file, ok";

/// The columns of a rip track, in the order of the queries.
constexpr std::string_view kTrackColumns =
    "rip_id, track_number, track_id, file_path, copy_crc, file_crc, accuraterip_v1, accuraterip_v2, "
    "accurate_confidence, accuraterip_total, suspicious_sectors, extra_reads, peak, encode_error, hdcd, hdcd_file, "
    "test_crc";

/// Gives a path as UTF-8 text with forward slashes, or an empty text for an empty path.
std::string path_text(const std::filesystem::path& path) {
    if (path.empty()) {
        return {};
    }
    const std::u8string utf8 = path.lexically_normal().generic_u8string();
    return {reinterpret_cast<const char*>(utf8.data()), utf8.size()};
}

/// Gives the path of UTF-8 text from the database.
std::filesystem::path text_path(const std::string& text) {
    return std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(text.data()), text.size()));
}

/// Gives an optional integer as a value, NULL for nothing.
db::Value optional_value(const std::optional<int>& v) {
    return v ? db::Value{s64{*v}} : db::Value{nullptr};
}

/// Gives the name of a database for people: the profile name, the SQLite file name or the back end and host.
std::string database_name(const db::Profile& profile) {
    if (!profile.name.empty()) {
        return profile.name;
    }
    const auto& c = profile.config;
    if (c.backend == db::Backend::sqlite) {
        return c.file.empty() ? std::string("memory") : path_to_utf8(c.file.filename());
    }
    return std::string(db::to_string(c.backend)) + (c.host.empty() ? "" : " on " + c.host) +
           (c.database.empty() ? "" : " (" + c.database + ")");
}

/// Gives the time now in milliseconds since 1970.
s64 now_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch())
        .count();
}

}  // namespace

/// Copies the disc, album and settings facts and the result of each track into a record.
RipRecord make_rip_record(const DiscInfo& disc, const AlbumMetadata& album, const RipSettings& settings,
                          const RipReport& report, s64 ripped_at_ms) {
    RipRecord r;
    r.ripped_at_ms = ripped_at_ms != 0 ? ripped_at_ms : now_ms();
    r.musicbrainz_disc_id = disc.musicbrainz_id;
    r.accuraterip_disc = disc.accuraterip.file_name();
    r.release_id = album.release_id;
    r.artist = album.artist;
    r.album = album.title;
    std::string drive = disc.drive.vendor;
    for (const auto* part : {&disc.drive.product, &disc.drive.revision}) {
        if (!part->empty()) {
            drive += (drive.empty() ? "" : " ") + *part;
        }
    }
    r.drive = std::move(drive);
    r.read_offset = settings.rip.read_offset;
    r.gap_mode = to_string(settings.gap_mode);
    r.cue_sheet = report.cue;
    r.log = report.log;
    r.ok = report.ok();
    r.tracks.reserve(report.tracks.size());
    for (const auto& t : report.tracks) {
        RipTrackRecord tr;
        tr.number = t.number;
        tr.file = t.output;
        tr.copy_crc = t.rip.crc32;
        tr.file_crc = t.file_crc32;
        tr.accuraterip_v1 = t.rip.accuraterip_v1;
        tr.accuraterip_v2 = t.rip.accuraterip_v2;
        if (t.accurate) {
            tr.accurate_confidence = std::max(t.accurate->confidence_v1, t.accurate->confidence_v2);
            tr.accuraterip_total = t.accurate->total;
        }
        tr.suspicious_sectors = static_cast<int>(t.rip.suspicious.size());
        tr.extra_reads = t.rip.extra_reads;
        tr.peak = t.rip.peak;
        tr.encode_error = t.encode_error;
        if (t.hdcd) {
            tr.hdcd = hdcd_summary(*t.hdcd);
        }
        tr.hdcd_file = t.hdcd_output;
        if (t.test) {
            tr.test_crc = t.test->test_crc;
        }
        r.tracks.push_back(std::move(tr));
    }
    return r;
}

/// Finds the profile of the shared database, opens it and opens the catalog on it.
Result<std::unique_ptr<RipCatalog>> RipCatalog::open_shared() {
    auto profile = db::find_profile();
    if (!profile.ok()) {
        return profile.error();
    }
    auto connection = db::open_profile(profile.value());
    if (!connection.ok()) {
        return connection.error();
    }
    auto catalog = open(std::move(connection).value());
    if (catalog.ok()) {
        catalog.value()->name_ = database_name(profile.value());
    }
    return catalog;
}

/// Opens the library on the connection (which migrates the library tables), then migrates the Dub
/// tables and opens the change log.
Result<std::unique_ptr<RipCatalog>> RipCatalog::open(std::unique_ptr<db::Connection> connection) {
    if (!connection) {
        return Error{ErrorCode::invalid_argument, "No database connection"};
    }
    const db::Backend backend = connection->backend();
    auto lib = library::Library::open(std::move(connection), kCatalogOrigin);
    if (!lib.ok()) {
        return lib.error();
    }
    auto& conn = lib.value()->connection();
    if (auto v = db::migrate(conn, kCatalogModule, catalog_schema(backend)); !v.ok()) {
        return v.error();
    }
    auto changes = db::ChangeLog::open(conn, kCatalogOrigin);
    if (!changes.ok()) {
        return changes.error();
    }
    return std::unique_ptr<RipCatalog>(
        new RipCatalog(std::move(lib).value(), std::move(changes).value(), db::to_string(backend)));
}

/// Keeps the parts.
RipCatalog::RipCatalog(std::unique_ptr<library::Library> library, db::ChangeLog changes, std::string name) noexcept
    : library_(std::move(library)), changes_(std::move(changes)), name_(std::move(name)) {}

/// Destroys the change log before the library, which owns the connection.
RipCatalog::~RipCatalog() = default;

/// Scans each output file into the library, inserts the rip and its tracks and records the change of
/// the rip, all in one transaction.
Result<AddedRip> RipCatalog::add_rip(const RipRecord& rip) {
    auto& conn = library_->connection();
    auto transaction = db::Transaction::begin(conn);
    if (!transaction.ok()) {
        return transaction.error();
    }
    AddedRip added;
    std::vector<std::optional<library::TrackId>> ids;
    ids.reserve(rip.tracks.size());
    for (const auto& t : rip.tracks) {
        std::error_code ec;
        if (t.file.empty() || !std::filesystem::is_regular_file(t.file, ec)) {
            added.notes.push_back("Track " + std::to_string(t.number) + ": the file does not exist");
            ids.emplace_back();
            continue;
        }
        auto scanned = library_->scan_file(t.file);
        if (!scanned.ok()) {
            added.notes.push_back("Track " + std::to_string(t.number) + ": " + scanned.error().message);
            ids.emplace_back();
            continue;
        }
        added.added += scanned.value().added ? 1 : 0;
        added.updated += scanned.value().added ? 0 : 1;
        ids.emplace_back(scanned.value().id);
    }

    auto inserted = conn.run(
        "INSERT INTO dub_rip (ripped_at_ms, musicbrainz_disc_id, accuraterip_disc, release_id, artist, album, "
        "drive, read_offset, gap_mode, cue_sheet, log_file, ok) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)",
        {rip.ripped_at_ms, rip.musicbrainz_disc_id, rip.accuraterip_disc, rip.release_id, rip.artist, rip.album,
         rip.drive, s64{rip.read_offset}, rip.gap_mode, path_text(rip.cue_sheet), path_text(rip.log),
         s64{rip.ok ? 1 : 0}});
    if (!inserted.ok()) {
        return inserted.error();
    }
    added.id = conn.last_insert_id();

    auto insert_track = conn.prepare("INSERT INTO dub_rip_track (" + std::string(kTrackColumns) +
                                     ") VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)");
    if (!insert_track.ok()) {
        return insert_track.error();
    }
    auto& st = *insert_track.value();
    for (usize i = 0; i < rip.tracks.size(); ++i) {
        const auto& t = rip.tracks[i];
        const db::Value values[] = {added.id,
                                    s64{t.number},
                                    ids[i] ? db::Value{*ids[i]} : db::Value{nullptr},
                                    path_text(t.file),
                                    s64{t.copy_crc},
                                    s64{t.file_crc},
                                    s64{t.accuraterip_v1},
                                    s64{t.accuraterip_v2},
                                    optional_value(t.accurate_confidence),
                                    optional_value(t.accuraterip_total),
                                    s64{t.suspicious_sectors},
                                    t.extra_reads,
                                    t.peak,
                                    t.encode_error,
                                    t.hdcd,
                                    path_text(t.hdcd_file),
                                    t.test_crc ? db::Value{s64{*t.test_crc}} : db::Value{nullptr}};
        if (auto ok = st.bind_all(values); !ok.ok()) {
            return ok.error();
        }
        if (auto ok = st.step(); !ok.ok()) {
            return ok.error();
        }
        if (auto ok = st.reset(); !ok.ok()) {
            return ok.error();
        }
    }
    if (auto ok = changes_.record(kCatalogModule, "rip", added.id, db::ChangeType::insert); !ok.ok()) {
        return ok.error();
    }
    if (auto ok = transaction.value().commit(); !ok.ok()) {
        return ok.error();
    }
    return added;
}

/// Reads the rips of one WHERE clause, then their tracks with one query for each rip.
Result<std::vector<RipRecord>> RipCatalog::select_rips(std::string_view where, const db::Value& value) {
    auto& conn = library_->connection();
    auto select = conn.prepare("SELECT " + std::string(kRipColumns) + " FROM dub_rip WHERE " + std::string(where) +
                               " ORDER BY ripped_at_ms DESC, id DESC");
    if (!select.ok()) {
        return select.error();
    }
    auto& rs = *select.value();
    if (auto ok = rs.bind(1, value); !ok.ok()) {
        return ok.error();
    }
    std::vector<RipRecord> rips;
    while (true) {
        auto more = rs.step();
        if (!more.ok()) {
            return more.error();
        }
        if (!more.value()) {
            break;
        }
        RipRecord r;
        r.id = rs.column_int(0);
        r.ripped_at_ms = rs.column_int(1);
        r.musicbrainz_disc_id = rs.column_text(2);
        r.accuraterip_disc = rs.column_text(3);
        r.release_id = rs.column_text(4);
        r.artist = rs.column_text(5);
        r.album = rs.column_text(6);
        r.drive = rs.column_text(7);
        r.read_offset = static_cast<int>(rs.column_int(8));
        r.gap_mode = rs.column_text(9);
        r.cue_sheet = text_path(rs.column_text(10));
        r.log = text_path(rs.column_text(11));
        r.ok = rs.column_int(12) != 0;
        rips.push_back(std::move(r));
    }

    auto select_tracks = conn.prepare("SELECT " + std::string(kTrackColumns) +
                                      " FROM dub_rip_track WHERE rip_id = ? ORDER BY track_number");
    if (!select_tracks.ok()) {
        return select_tracks.error();
    }
    auto& st = *select_tracks.value();
    for (auto& r : rips) {
        if (auto ok = st.bind(1, r.id); !ok.ok()) {
            return ok.error();
        }
        while (true) {
            auto more = st.step();
            if (!more.ok()) {
                return more.error();
            }
            if (!more.value()) {
                break;
            }
            RipTrackRecord t;
            t.number = static_cast<int>(st.column_int(1));
            if (!st.is_null(2)) {
                t.track_id = st.column_int(2);
            }
            t.file = text_path(st.column_text(3));
            t.copy_crc = static_cast<u32>(st.column_int(4));
            t.file_crc = static_cast<u32>(st.column_int(5));
            t.accuraterip_v1 = static_cast<u32>(st.column_int(6));
            t.accuraterip_v2 = static_cast<u32>(st.column_int(7));
            if (!st.is_null(8)) {
                t.accurate_confidence = static_cast<int>(st.column_int(8));
            }
            if (!st.is_null(9)) {
                t.accuraterip_total = static_cast<int>(st.column_int(9));
            }
            t.suspicious_sectors = static_cast<int>(st.column_int(10));
            t.extra_reads = st.column_int(11);
            t.peak = st.column_double(12);
            t.encode_error = st.column_text(13);
            t.hdcd = st.column_text(14);
            t.hdcd_file = text_path(st.column_text(15));
            if (!st.is_null(16)) {
                t.test_crc = static_cast<u32>(st.column_int(16));
            }
            r.tracks.push_back(std::move(t));
        }
        if (auto ok = st.reset(); !ok.ok()) {
            return ok.error();
        }
    }
    return rips;
}

/// Selects by the MusicBrainz disc ID, or by the AccurateRip identity when the disc has no MusicBrainz ID.
Result<std::vector<RipRecord>> RipCatalog::rips_of_disc(const DiscInfo& disc) {
    if (!disc.musicbrainz_id.empty()) {
        return select_rips("musicbrainz_disc_id = ?", disc.musicbrainz_id);
    }
    return select_rips("accuraterip_disc = ?", disc.accuraterip.file_name());
}

/// Selects one rip by its ID.
Result<std::optional<RipRecord>> RipCatalog::find_rip(RipId id) {
    auto rips = select_rips("id = ?", id);
    if (!rips.ok()) {
        return rips.error();
    }
    if (rips.value().empty()) {
        return std::optional<RipRecord>{};
    }
    return std::optional<RipRecord>{std::move(rips.value().front())};
}

/// Counts the rows of dub_rip.
Result<s64> RipCatalog::rip_count() {
    auto count = library_->connection().prepare("SELECT COUNT(*) FROM dub_rip");
    if (!count.ok()) {
        return count.error();
    }
    auto row = count.value()->step();
    if (!row.ok()) {
        return row.error();
    }
    return row.value() ? count.value()->column_int(0) : 0;
}

}  // namespace dc::dub
