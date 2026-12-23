// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// Tests of the rip catalog: a real rip of an emulated disc into FLAC files, then the library tracks,
// the rip tables and the change log in a SQLite database.

#include <gtest/gtest.h>

#include <deckcast/base/types.hpp>
#include <deckcast/db/migrate.hpp>
#include <deckcast/db/profile.hpp>

#include <cstdlib>
#include <string>

#include "deckcast/dub/rip_catalog.hpp"
#include "emulated_disc.hpp"
#include "test_dir.hpp"

namespace dc::dub {
namespace {

using cd::test::EmulatedDisc;
using cd::test::EmulatedReader;

/// A disc of three tracks, ripped once into FLAC files with tags.
struct RippedDisc {
    EmulatedDisc disc{{0, 300, 700}, 1000};
    DiscInfo info;
    AlbumMetadata album;
    RipSettings settings;
    RipReport report;

    /// Identifies the disc, sets the album text and rips it into the folder.
    explicit RippedDisc(const std::filesystem::path& dir) {
        info = identify_disc(disc.toc, {}, std::nullopt).value();
        info.musicbrainz_id = "test-disc-id-";
        info.drive = {5, "PLEXTOR", "DVDR PX-716A", "1.11"};
        album = empty_album(1, 3);
        album.artist = "Ann";
        album.title = "Test Album";
        album.release_id = "11111111-2222-3333-4444-555555555555";
        album.tracks[0].title = "One";
        album.tracks[1].title = "Two";
        album.tracks[2].title = "Three";
        settings.output_dir = dir;
        settings.date = "2026-12-09 00:00:00 UTC";
        settings.rip.max_reads = 4;
        settings.rip.read_offset = 6;
        settings.encode_threads = 2;
        EmulatedReader reader(disc, true);
        auto ripped = rip_album(reader, info, album, settings, std::nullopt);
        EXPECT_TRUE(ripped.ok()) << (ripped.ok() ? "" : ripped.error().message);
        if (ripped.ok()) {
            report = std::move(ripped).value();
        }
    }
};

/// Opens a catalog on a private SQLite database in memory.
std::unique_ptr<RipCatalog> memory_catalog() {
    auto connection = db::Connection::open(db::Config{});
    EXPECT_TRUE(connection.ok());
    auto catalog = RipCatalog::open(std::move(connection).value());
    EXPECT_TRUE(catalog.ok()) << (catalog.ok() ? "" : catalog.error().message);
    return catalog.ok() ? std::move(catalog).value() : nullptr;
}

/// Counts the changes of a module and origin in the change log.
s64 change_count(RipCatalog& catalog, const std::string& module) {
    auto rows = catalog.library().connection().query(
        "SELECT COUNT(*) FROM dc_change WHERE module = ? AND origin = 'dub'", {module});
    EXPECT_TRUE(rows.ok());
    return rows.ok() ? std::get<s64>(rows.value().rows.at(0).at(0)) : -1;
}

/// Checks that the record copies the disc, the album, the settings and the result of each track.
TEST(RipCatalog, MakesTheRecordOfARip) {
    test::TestDir dir;
    RippedDisc d(dir.path());
    ASSERT_EQ(d.report.tracks.size(), 3U);
    const RipRecord r = make_rip_record(d.info, d.album, d.settings, d.report, 1234);
    EXPECT_EQ(r.ripped_at_ms, 1234);
    EXPECT_EQ(r.musicbrainz_disc_id, "test-disc-id-");
    EXPECT_EQ(r.accuraterip_disc, d.info.accuraterip.file_name());
    EXPECT_EQ(r.release_id, d.album.release_id);
    EXPECT_EQ(r.artist, "Ann");
    EXPECT_EQ(r.album, "Test Album");
    EXPECT_EQ(r.drive, "PLEXTOR DVDR PX-716A 1.11");
    EXPECT_EQ(r.read_offset, 6);
    EXPECT_EQ(r.gap_mode, to_string(GapMode::append_to_previous));
    EXPECT_EQ(r.log, d.report.log);
    EXPECT_TRUE(r.ok);
    ASSERT_EQ(r.tracks.size(), 3U);
    for (usize i = 0; i < 3; ++i) {
        EXPECT_EQ(r.tracks[i].number, static_cast<int>(i) + 1);
        EXPECT_EQ(r.tracks[i].file, d.report.tracks[i].output);
        EXPECT_EQ(r.tracks[i].copy_crc, d.report.tracks[i].rip.crc32);
        EXPECT_EQ(r.tracks[i].file_crc, d.report.tracks[i].file_crc32);
        EXPECT_EQ(r.tracks[i].accuraterip_v2, d.report.tracks[i].rip.accuraterip_v2);
        EXPECT_FALSE(r.tracks[i].accurate_confidence.has_value());
        EXPECT_FALSE(r.tracks[i].track_id.has_value());
        EXPECT_TRUE(r.tracks[i].hdcd.empty());
        EXPECT_TRUE(r.tracks[i].hdcd_file.empty());
    }
    EXPECT_GT(make_rip_record(d.info, d.album, d.settings, d.report, 0).ripped_at_ms, 1'700'000'000'000);

    // A track with HDCD gets the summary and the decoded file.
    auto report = d.report;
    dsp::HdcdReport hdcd;
    hdcd.detected = true;
    hdcd.packets = 812;
    hdcd.peak_extend = dsp::HdcdPeakExtend::permanent;
    hdcd.max_gain_db = -6.0F;
    report.tracks[1].hdcd = hdcd;
    report.tracks[1].hdcd_output = dir.path() / "HDCD 24-bit" / "02 Two.flac";
    const RipRecord h = make_rip_record(d.info, d.album, d.settings, report, 1);
    EXPECT_EQ(h.tracks[1].hdcd, "peak extension permanent, gain down to -6.0 dB, 812 codes");
    EXPECT_EQ(h.tracks[1].hdcd_file, report.tracks[1].hdcd_output);
    EXPECT_TRUE(h.tracks[0].hdcd.empty());
    EXPECT_FALSE(h.tracks[1].test_crc.has_value());
    report.tracks[1].test = TestRead{7, 8};
    EXPECT_EQ(make_rip_record(d.info, d.album, d.settings, report, 1000).tracks[1].test_crc, 7U);
}

/// Checks that a rip adds its files to the library with their tags, and that the rip reads back the same.
TEST(RipCatalog, AddsTheTracksAndRecordsTheRip) {
    test::TestDir dir;
    RippedDisc d(dir.path());
    auto catalog = memory_catalog();
    ASSERT_NE(catalog, nullptr);
    RipRecord record = make_rip_record(d.info, d.album, d.settings, d.report, 1000);
    record.tracks[1].hdcd = "peak extension permanent, gain down to -6.0 dB, 812 codes";
    record.tracks[1].hdcd_file = dir.path() / "HDCD 24-bit" / "02 Two.flac";
    record.tracks[1].test_crc = 0xFEDCBA98U;
    auto added = catalog->add_rip(record);
    ASSERT_TRUE(added.ok()) << added.error().message;
    EXPECT_EQ(added.value().added, 3);
    EXPECT_EQ(added.value().updated, 0);
    EXPECT_TRUE(added.value().notes.empty());
    EXPECT_EQ(catalog->library().track_count().value(), 3);

    auto found = catalog->find_rip(added.value().id);
    ASSERT_TRUE(found.ok() && found.value().has_value());
    const RipRecord& back = *found.value();
    ASSERT_EQ(back.tracks.size(), 3U);
    RipRecord expected = record;
    expected.id = added.value().id;
    for (usize i = 0; i < 3; ++i) {
        ASSERT_TRUE(back.tracks[i].track_id.has_value());
        expected.tracks[i].track_id = back.tracks[i].track_id;
        auto track = catalog->library().find_track(*back.tracks[i].track_id);
        ASSERT_TRUE(track.ok() && track.value().has_value());
        EXPECT_EQ(track.value()->title, d.album.tracks[i].title);
        EXPECT_EQ(track.value()->album, "Test Album");
        EXPECT_EQ(track.value()->track_number, static_cast<int>(i) + 1);
    }
    EXPECT_EQ(back, expected);

    // The other programs see three new library tracks and one rip.
    EXPECT_EQ(change_count(*catalog, "dub"), 1);
    EXPECT_GE(change_count(*catalog, "library"), 3);
}

/// Checks that a second rip of the disc reads the files again, and that the rips come newest first.
TEST(RipCatalog, FindsTheRipsOfADiscNewestFirst) {
    test::TestDir dir;
    RippedDisc d(dir.path());
    auto catalog = memory_catalog();
    ASSERT_NE(catalog, nullptr);
    ASSERT_TRUE(catalog->add_rip(make_rip_record(d.info, d.album, d.settings, d.report, 1000)).ok());
    auto again = catalog->add_rip(make_rip_record(d.info, d.album, d.settings, d.report, 2000));
    ASSERT_TRUE(again.ok());
    EXPECT_EQ(again.value().added, 0);
    EXPECT_EQ(again.value().updated, 3);
    EXPECT_EQ(catalog->library().track_count().value(), 3);
    EXPECT_EQ(catalog->rip_count().value(), 2);

    auto rips = catalog->rips_of_disc(d.info);
    ASSERT_TRUE(rips.ok());
    ASSERT_EQ(rips.value().size(), 2U);
    EXPECT_EQ(rips.value()[0].ripped_at_ms, 2000);
    EXPECT_EQ(rips.value()[1].ripped_at_ms, 1000);

    // Without a MusicBrainz ID, the AccurateRip identity finds all rips of the disc.
    DiscInfo other = d.info;
    other.musicbrainz_id.clear();
    EXPECT_EQ(catalog->rips_of_disc(other).value().size(), 2U);
    ASSERT_TRUE(catalog->add_rip(make_rip_record(other, d.album, d.settings, d.report, 3000)).ok());
    ASSERT_EQ(catalog->rips_of_disc(other).value().size(), 3U);
    // A disc with a different MusicBrainz ID has no rips.
    DiscInfo different = d.info;
    different.musicbrainz_id = "a-different-disc";
    EXPECT_TRUE(catalog->rips_of_disc(different).value().empty());
}

/// Checks that a missing file gets a note and no track, and that the rip is still recorded.
TEST(RipCatalog, NotesAMissingFile) {
    test::TestDir dir;
    RippedDisc d(dir.path());
    auto catalog = memory_catalog();
    ASSERT_NE(catalog, nullptr);
    RipRecord record = make_rip_record(d.info, d.album, d.settings, d.report, 1000);
    record.tracks[1].file = dir.path() / "missing.flac";
    record.tracks[1].encode_error = "The encoder stopped";
    auto added = catalog->add_rip(record);
    ASSERT_TRUE(added.ok());
    EXPECT_EQ(added.value().added, 2);
    ASSERT_EQ(added.value().notes.size(), 1U);
    EXPECT_EQ(added.value().notes[0], "Track 2: the file does not exist");
    const auto back = catalog->find_rip(added.value().id).value();
    ASSERT_TRUE(back.has_value());
    EXPECT_FALSE(back->tracks[1].track_id.has_value());
    EXPECT_EQ(back->tracks[1].encode_error, "The encoder stopped");
    EXPECT_FALSE(catalog->find_rip(added.value().id + 100).value().has_value());
}

/// Sets an environment variable for the test.
void set_variable(const char* name, const std::string& value) {
#if defined(_WIN32)
    _putenv_s(name, value.c_str());
#else
    setenv(name, value.c_str(), 1);  // NOLINT(concurrency-mt-unsafe): the tests run on one thread.
#endif
}

/// Removes an environment variable.
void clear_variable(const char* name) {
#if defined(_WIN32)
    _putenv_s(name, "");
#else
    unsetenv(name);  // NOLINT(concurrency-mt-unsafe): the tests run on one thread.
#endif
}

/// Checks that the shared database of the connection string is used, and that a second open keeps the
/// rips and the schema version.
TEST(RipCatalog, OpensTheSharedDatabase) {
    test::TestDir dir;
    const auto file = dir.path() / "shared.sqlite";
    set_variable(db::connection_variable, "backend=sqlite;file=" + file.string());
    {
        auto catalog = RipCatalog::open_shared();
        ASSERT_TRUE(catalog.ok()) << catalog.error().message;
        EXPECT_EQ(catalog.value()->name(), "shared.sqlite");
        RipRecord record;
        record.ripped_at_ms = 5;
        record.musicbrainz_disc_id = "abc";
        ASSERT_TRUE(catalog.value()->add_rip(record).ok());
    }
    {
        auto catalog = RipCatalog::open_shared();
        ASSERT_TRUE(catalog.ok()) << catalog.error().message;
        EXPECT_EQ(catalog.value()->rip_count().value(), 1);
        EXPECT_EQ(db::schema_version(catalog.value()->library().connection(), kCatalogModule).value(),
                  kCatalogSchemaVersion);
    }
    clear_variable(db::connection_variable);
    EXPECT_TRUE(std::filesystem::exists(file));
}

/// Checks that a database of version 1 gets the new columns, and that its rips read back with no HDCD and no
/// test read.
TEST(RipCatalog, UpgradesVersion1) {
    auto connection = db::Connection::open(db::Config{});
    ASSERT_TRUE(connection.ok());
    auto& conn = *connection.value();
    ASSERT_TRUE(db::migrate(conn, kCatalogModule, catalog_schema(db::Backend::sqlite).first(1)).ok());
    ASSERT_TRUE(conn.execute("INSERT INTO dub_rip (id, ripped_at_ms) VALUES (1, 7)").ok());
    ASSERT_TRUE(
        conn.execute("INSERT INTO dub_rip_track (rip_id, track_number, file_path) VALUES (1, 1, 'a.flac')").ok());
    auto catalog = RipCatalog::open(std::move(connection).value());
    ASSERT_TRUE(catalog.ok()) << catalog.error().message;
    EXPECT_EQ(db::schema_version(catalog.value()->library().connection(), kCatalogModule).value(),
              kCatalogSchemaVersion);
    auto found = catalog.value()->find_rip(1);
    ASSERT_TRUE(found.ok() && found.value().has_value());
    ASSERT_EQ(found.value()->tracks.size(), 1U);
    EXPECT_EQ(found.value()->tracks[0].file, std::filesystem::path("a.flac"));
    EXPECT_TRUE(found.value()->tracks[0].hdcd.empty());
    EXPECT_TRUE(found.value()->tracks[0].hdcd_file.empty());
    EXPECT_FALSE(found.value()->tracks[0].test_crc.has_value());
}

/// Checks that each back end has the steps up to the current version.
TEST(RipCatalog, HasASchemaForEachBackEnd) {
    for (const auto b : {db::Backend::sqlite, db::Backend::mysql, db::Backend::postgresql, db::Backend::sqlserver,
                         db::Backend::firebird}) {
        const auto steps = catalog_schema(b);
        ASSERT_FALSE(steps.empty());
        EXPECT_EQ(steps.back().version, kCatalogSchemaVersion);
        EXPECT_NE(steps.front().sql.find("CREATE TABLE"), std::string_view::npos);
        EXPECT_NE(steps.back().sql.find("test_crc"), std::string_view::npos);
    }
}

}  // namespace
}  // namespace dc::dub
