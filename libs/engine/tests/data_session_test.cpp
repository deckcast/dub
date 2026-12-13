// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <gtest/gtest.h>

#include <deckcast/base/types.hpp>
#include <deckcast/cd/mmc.hpp>
#include <deckcast/fs/iso9660.hpp>

#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "deckcast/dub/data_session.hpp"
#include "emulated_burner.hpp"
#include "test_dir.hpp"

namespace dc::dub {
namespace {

using cd::test::BurnerState;
using cd::test::make_drive;

/// Writes a text file, with its folders.
void write_text(const std::filesystem::path& file, const std::string& text) {
    std::filesystem::create_directories(file.parent_path());
    std::ofstream(file, std::ios::binary) << text;
}

/// Gives the path and the text of each file of the volume of the last session on the disc.
std::map<std::string, std::string> disc_files(cd::Drive& drive, s32 session, s32 end) {
    DriveBlockSource source(drive, static_cast<u64>(end));
    fs::IsoOptions options;
    options.session_start = static_cast<u64>(session);
    auto volume = fs::open_iso9660(source, options);
    EXPECT_TRUE(volume.ok()) << volume.error().message;
    std::map<std::string, std::string> out;
    if (!volume.ok()) {
        return out;
    }
    auto& v = volume.value();
    EXPECT_TRUE(v.walk([&](const std::string& path, const fs::Entry& entry) {
                     if (!entry.folder) {
                         std::string text(static_cast<usize>(entry.size), '\0');
                         auto n = v.read(entry, 0, std::span<u8>(reinterpret_cast<u8*>(text.data()), text.size()));
                         EXPECT_TRUE(n.ok());
                         out[path] = text;
                     }
                     return true;
                 }).ok());
    return out;
}

/// Writes a first session, then adds a second session with a new file and a changed file, on a CD-R and a DVD+R.
/// The last session has all files: the old file from the first session, the changed file and the new file.
TEST(DataSession, AddsASession) {
    for (const u16 kind : {cd::profile::cd_r, cd::profile::dvd_plus_r}) {
        test::TestDir dir;
        write_text(dir.path() / "one" / "old.txt", "old file");
        write_text(dir.path() / "one" / "docs" / "notes.txt", "first notes");
        write_text(dir.path() / "two" / "new.txt", "new file");
        write_text(dir.path() / "two" / "docs" / "notes.txt", "second notes, longer");
        auto state = std::make_shared<BurnerState>();
        state->profile = kind;
        state->last_lead_out = 2295104;
        state->link_sectors = 7;
        auto drive = make_drive(state);

        // A blank disc cannot take a new session.
        DataBuildSettings first;
        first.sources = {dir.path() / "one"};
        first.output = dir.path() / "one.iso";
        first.label = "BACKUP";
        first.systems = FileSystems::iso9660_joliet;
        EXPECT_EQ(read_session_target(drive).error().code, ErrorCode::invalid_argument);
        ASSERT_TRUE(build_data_image(first).ok());
        DataBurnSettings keep;
        keep.keep_appendable = true;
        auto burned = burn_data_image(drive, first.output, keep);
        ASSERT_TRUE(burned.ok()) << burned.error().message;
        // The emulated writer gives the state of the disc that the test sets.
        state->appendable = burned.value().discs.at(0).appendable;

        auto target = read_session_target(drive);
        ASSERT_TRUE(target.ok()) << target.error().message;
        EXPECT_EQ(target.value().sessions, 1);
        EXPECT_EQ(target.value().last_session, 0);
        EXPECT_GT(target.value().next_writable, 0);
        EXPECT_EQ(target.value().label, "BACKUP");
        EXPECT_EQ(target.value().files, 2U);

        DataBuildSettings second;
        second.sources = {dir.path() / "two"};
        second.output = dir.path() / "two.iso";
        second.systems = FileSystems::iso9660_joliet;
        auto plan = plan_data_session(drive, second);
        ASSERT_TRUE(plan.ok()) << plan.error().message;
        EXPECT_EQ(plan.value().build.kept_files, 1U);
        EXPECT_EQ(plan.value().build.replaced, 1U);
        EXPECT_EQ(plan.value().build.label, "BACKUP");

        auto added = append_data_session(drive, second, keep);
        ASSERT_TRUE(added.ok()) << added.error().message;
        state->appendable = added.value().burn.discs.at(0).appendable;
        EXPECT_TRUE(state->error.empty()) << state->error;
        const s32 start = added.value().burn.discs.at(0).start;
        EXPECT_EQ(start, target.value().next_writable);
        EXPECT_EQ(added.value().build.session_start, static_cast<u64>(start));
        const auto files = disc_files(drive, start, start + static_cast<s32>(added.value().build.sectors));
        EXPECT_EQ(files, (std::map<std::string, std::string>{{"/docs/notes.txt", "second notes, longer"},
                                                             {"/new.txt", "new file"},
                                                             {"/old.txt", "old file"}}));

        // The emulated DVD writer puts the next session right after the last sector, so its session list has one
        // run of sectors; the CD writer leaves the lead-out, the lead-in and the pregap between them.
        if (kind == cd::profile::cd_r) {
            auto again = read_session_target(drive);
            ASSERT_TRUE(again.ok()) << again.error().message;
            EXPECT_EQ(again.value().sessions, 2);
            EXPECT_EQ(again.value().last_session, start);
            EXPECT_EQ(again.value().files, 3U);
        }
    }
}

/// Checks the refusals: UDF in a new session, a closed disc, and a session that does not fit.
TEST(DataSession, Refusals) {
    test::TestDir dir;
    write_text(dir.path() / "one" / "a.txt", "a");
    auto state = std::make_shared<BurnerState>();
    state->profile = cd::profile::dvd_plus_r;
    state->last_lead_out = 2295104;
    auto drive = make_drive(state);
    DataBuildSettings first;
    first.sources = {dir.path() / "one"};
    first.output = dir.path() / "one.iso";
    first.systems = FileSystems::iso9660;
    ASSERT_TRUE(build_data_image(first).ok());
    DataBurnSettings keep;
    keep.keep_appendable = true;
    ASSERT_TRUE(burn_data_image(drive, first.output, keep).ok());
    state->appendable = true;  // The emulated writer gives the state of the disc that the test sets.

    DataBuildSettings udf = first;
    udf.output = dir.path() / "udf.iso";
    udf.systems = FileSystems::iso9660_udf;
    EXPECT_EQ(plan_data_session(drive, udf).error().code, ErrorCode::unsupported);

    state->last_lead_out = static_cast<s32>(read_session_target(drive).value().next_writable) + 5;
    DataBuildSettings big = first;
    big.output = dir.path() / "big.iso";
    write_text(dir.path() / "one" / "big.bin", std::string(64 * 2048, 'x'));
    EXPECT_EQ(plan_data_session(drive, big).error().code, ErrorCode::invalid_argument);

    state->last_lead_out = 2295104;
    DataBuildSettings last = first;
    last.output = dir.path() / "last.iso";
    auto closed = append_data_session(drive, last, DataBurnSettings{});
    ASSERT_TRUE(closed.ok()) << closed.error().message;
    EXPECT_FALSE(closed.value().burn.discs.at(0).appendable);
    state->appendable = false;
    EXPECT_EQ(read_session_target(drive).error().code, ErrorCode::invalid_argument);
}

}  // namespace
}  // namespace dc::dub
