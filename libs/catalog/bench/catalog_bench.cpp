// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

// Benchmarks of the rip catalog: the write of a 20-track rip into the library and the rip tables
// (the tag reads and the inserts in one transaction), and the look-up of the rips of a disc in a
// catalog with many rips. SQLite in memory, so the numbers show the work of the code, not of a disk.

#include <benchmark/benchmark.h>

#include <deckcast/base/types.hpp>
#include <deckcast/db/connection.hpp>

#include <cstdint>
#include <filesystem>
#include <memory>
#include <system_error>
#include <vector>

#include "deckcast/dub/rip_catalog.hpp"
#include "emulated_disc.hpp"
#include "scratch_dir.hpp"

using dc::s32;
using dc::usize;

namespace {

namespace dub = dc::dub;
using dc::dub::test::ScratchDir;

/// Rips an emulated disc of 20 short tracks into FLAC files once, and gives the record of the rip.
dub::RipRecord rip_twenty_tracks(const std::filesystem::path& dir, dub::DiscInfo& info) {
    std::vector<s32> starts;
    for (s32 i = 0; i < 20; ++i) {
        starts.push_back(i * 75);
    }
    dc::cd::test::EmulatedDisc disc(starts, 20 * 75);
    info = dub::identify_disc(disc.toc, {}, std::nullopt).value();
    info.musicbrainz_id = "bench-disc";
    auto album = dub::empty_album(1, 20);
    album.artist = "Bench";
    album.title = "Twenty";
    dub::RipSettings settings;
    settings.output_dir = dir;
    settings.date = "2026-12-09 00:00:00 UTC";
    settings.rip.max_reads = 2;
    dc::cd::test::EmulatedReader reader(disc, true);
    auto report = dub::rip_album(reader, info, album, settings, std::nullopt);
    return report.ok() ? dub::make_rip_record(info, album, settings, report.value(), 1) : dub::RipRecord{};
}

/// Opens a catalog on SQLite in memory.
std::unique_ptr<dub::RipCatalog> memory_catalog() {
    auto connection = dc::db::Connection::open(dc::db::Config{});
    auto catalog = dub::RipCatalog::open(std::move(connection).value());
    return catalog.ok() ? std::move(catalog).value() : nullptr;
}

/// Adds a rip of 20 FLAC files again: 20 library look-ups (the files do not change, so the tags are not read
/// again), 21 rip rows and the change log, in one transaction.
void BM_AddRip20Tracks(benchmark::State& state) {
    ScratchDir dir("dub_bench_catalog_add");
    dub::DiscInfo info;
    const auto record = rip_twenty_tracks(dir.path(), info);
    auto catalog = memory_catalog();
    if (!catalog || record.tracks.size() != 20) {
        state.SkipWithError("The setup failed");
        return;
    }
    for (auto _ : state) {
        auto added = catalog->add_rip(record);
        benchmark::DoNotOptimize(added);
    }
    state.SetItemsProcessed(state.iterations() * 20);
}
BENCHMARK(BM_AddRip20Tracks)->Unit(benchmark::kMillisecond);

/// Finds the rips of one disc among the rips of 500 discs, with 20 tracks each.
void BM_RipsOfDiscIn500Rips(benchmark::State& state) {
    auto catalog = memory_catalog();
    if (!catalog) {
        state.SkipWithError("The setup failed");
        return;
    }
    dub::RipRecord record;
    record.tracks.resize(20);
    for (int i = 0; i < 20; ++i) {
        record.tracks[static_cast<usize>(i)].number = i + 1;
    }
    for (int disc = 0; disc < 500; ++disc) {
        record.ripped_at_ms = disc;
        record.musicbrainz_disc_id = "disc-" + std::to_string(disc);
        if (!catalog->add_rip(record).ok()) {
            state.SkipWithError("The setup failed");
            return;
        }
    }
    dub::DiscInfo wanted;
    wanted.musicbrainz_id = "disc-250";
    for (auto _ : state) {
        auto rips = catalog->rips_of_disc(wanted);
        benchmark::DoNotOptimize(rips);
    }
}
BENCHMARK(BM_RipsOfDiscIn500Rips);

}  // namespace
