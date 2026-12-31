// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <gtest/gtest.h>

#include <deckcast/base/types.hpp>
#include <deckcast/cd/dpm.hpp>
#include <deckcast/fs/disc_image.hpp>
#include "core_discs.hpp"
#include "deckcast/dub/disc_read.hpp"
#include "game_disc_images.hpp"
#include "game_drive.hpp"
#include "test_dir.hpp"

#include <atomic>
#include <map>
#include <string>

namespace dc::dub {
namespace {

using test::RawDisc;
using test::TestDir;

/// Gives the byte i of data sector lba of the test disc.
u8 data_byte(s32 lba, usize i) {
    return static_cast<u8>((static_cast<usize>(lba) * 11U + i * 5U + (i >> 9U)) & 0xFFU);
}

/// A disc of 2048-byte sectors. Some sectors fail a number of times, some fail always.
class DataDisc final : public cd::DiscReader {
public:
    /// Makes a disc of a number of sectors.
    explicit DataDisc(s32 sectors) : sectors_(sectors) {}

    /// Makes reads of a sector fail a number of times; -1 fails always.
    void fail(s32 lba, int times) { failing_[lba] = times; }

    /// Gives the reads of the disc.
    [[nodiscard]] int reads() const noexcept { return reads_; }

    /// Fails a read that has a failing sector in it; else gives the bytes of the sectors.
    Result<void> read_data(s32 lba, u32 count, std::span<u8> out) override {
        ++reads_;
        if (lba < 0 || lba + static_cast<s32>(count) > sectors_) {
            return Error{ErrorCode::io, "past the end"};
        }
        for (u32 s = 0; s < count; ++s) {
            auto it = failing_.find(lba + static_cast<s32>(s));
            if (it != failing_.end() && it->second != 0) {
                if (count == 1 && it->second > 0) {
                    --it->second;
                }
                return Error{ErrorCode::io, "medium error"};
            }
        }
        for (u32 s = 0; s < count; ++s) {
            for (usize i = 0; i < cd::data_sector_bytes; ++i) {
                out[s * cd::data_sector_bytes + i] = data_byte(lba + static_cast<s32>(s), i);
            }
        }
        return {};
    }

private:
    s32 sectors_;
    std::map<s32, int> failing_;
    int reads_{0};
};

/// Reads a disc with a sector that a retry gives and a sector that no read gives.
TEST(DiscRead, ReadsDataWithRetries) {
    TestDir dir;
    DataDisc disc(100);
    disc.fail(40, 2);   // The block read fails; the third read of the sector alone gives it.
    disc.fail(77, -1);  // No read gives it.
    DataReadSettings settings;
    settings.iso = dir.path() / "disc.iso";
    settings.block_sectors = 16;
    settings.max_reads = 4;
    std::vector<f64> steps;
    auto report = read_data_image(disc, 100, settings, [&](f64 f) { steps.push_back(f); });
    ASSERT_TRUE(report.ok()) << report.error().message;
    const auto& r = report.value();
    EXPECT_FALSE(r.complete());
    ASSERT_EQ(r.unreadable.size(), 1U);
    EXPECT_EQ(r.unreadable[0], 77);
    // Block 32 to 47: 16 sector reads, sector 40 three times. Block 64 to 79: 16 reads, sector 77 four times.
    EXPECT_EQ(r.retries, 15 + 3 + 15 + 4);
    const auto bytes = test::read_file(r.iso);
    ASSERT_EQ(bytes.size(), 100U * cd::data_sector_bytes);
    for (s32 s = 0; s < 100; ++s) {
        for (usize i = 0; i < cd::data_sector_bytes; i += 97) {
            const u8 expected = s == 77 ? u8{0} : data_byte(s, i);
            ASSERT_EQ(bytes[static_cast<usize>(s) * cd::data_sector_bytes + i], expected) << "sector " << s;
        }
    }
    ASSERT_FALSE(steps.empty());
    EXPECT_DOUBLE_EQ(steps.back(), 1.0);
    EXPECT_FALSE(std::filesystem::exists(dir.path() / "disc.iso.part"));
    const auto log = test::read_file(r.log);
    const std::string text(log.begin(), log.end());
    EXPECT_NE(text.find("Sectors: 100\n"), std::string::npos) << text;
    EXPECT_NE(text.find("Unreadable sectors (zeros in the image): 1\n  LBA 77 (00:01.02)\n"), std::string::npos)
        << text;
}

/// Refuses an existing file and no sectors, and removes the file when the read is cancelled.
TEST(DiscRead, RefusalsAndCancel) {
    TestDir dir;
    DataDisc disc(64);
    DataReadSettings settings;
    settings.iso = dir.path() / "disc.iso";
    EXPECT_EQ(read_data_image(disc, 0, settings).error().code, ErrorCode::invalid_argument);
    ASSERT_TRUE(read_data_image(disc, 64, settings).ok());
    EXPECT_EQ(read_data_image(disc, 64, settings).error().code, ErrorCode::conflict);
    settings.overwrite = true;
    settings.iso = dir.path() / "stop.iso";
    std::atomic<bool> cancel{true};
    EXPECT_EQ(read_data_image(disc, 64, settings, {}, &cancel).error().code, ErrorCode::conflict);
    EXPECT_FALSE(std::filesystem::exists(settings.iso));
    EXPECT_FALSE(std::filesystem::exists(dir.path() / "stop.iso.part"));
}

/// Sets the read retry count in a Read/Write Error Recovery page and refuses another page.
TEST(DiscRead, ReadRetryPage) {
    std::vector<u8> page{0x81, 0x0A, 0x24, 0x10, 0, 0, 0, 0, 0x10, 0, 0, 0};
    ASSERT_TRUE(apply_read_retries(page, 3).ok());
    EXPECT_EQ(page[0], 0x01);  // The PS bit is 0.
    EXPECT_EQ(page[2], 0x24);
    EXPECT_EQ(page[3], 3);
    std::vector<u8> other{0x05, 0x32, 0, 0};
    EXPECT_EQ(apply_read_retries(other, 3).error().code, ErrorCode::parse);
    std::vector<u8> short_page{0x01, 0x0A};
    EXPECT_EQ(apply_read_retries(short_page, 3).error().code, ErrorCode::parse);
}

/// Gives the text of a log with and without bad sectors.
TEST(DiscRead, LogText) {
    const std::vector<ReadLogFact> facts{{"Image", "a.iso"}, {"Sectors", "10"}};
    EXPECT_EQ(read_log_text("Log", facts, {}, {}), "Log\n\nImage:   a.iso\nSectors: 10\n\nAll sectors were read.\n");
    const auto text = read_log_text("Log", facts, {5}, {150, 151});
    EXPECT_NE(text.find("Unreadable sectors (zeros in the image): 1\n  LBA 5 (00:00.05)\n"), std::string::npos);
    EXPECT_NE(text.find("Suspicious sectors (reads that did not agree): 2\n  LBA 150 (00:02.00)\n  LBA 151"),
              std::string::npos);
}

/// Makes the disc facts of one Mode 1 data track.
DiscInfo data_cd(s32 sectors) {
    DiscInfo disc;
    cd::TocTrack t;
    t.number = 1;
    t.audio = false;
    disc.toc.tracks.push_back(t);
    disc.toc.leadout = sectors;
    return disc;
}

/// Gives a Mode 1 sync pattern and header.
std::vector<u8> mode1_header() {
    std::vector<u8> h(16, 0xFF);
    h[0] = 0;
    h[11] = 0;
    h[12] = 0;
    h[13] = 2;
    h[14] = 0;
    h[15] = 1;
    return h;
}

/// Reads a data CD to BIN/CUE with checksums, and to CloneCD and ISO through the conversion.
TEST(DiscRead, ReadsACdToEachContainer) {
    TestDir dir;
    constexpr s32 kSectors = 120;
    RawDisc raw(kSectors);
    for (s32 s = 0; s < kSectors; ++s) {
        raw.set_header(s, mode1_header());
    }
    CdReadSettings bin;
    bin.output = dir.path() / "disc.cue";
    bin.checksums = ChecksumKinds{}.with(ChecksumKind::md5);
    std::vector<std::string> parts;
    auto direct = read_cd_image(raw, data_cd(kSectors), {}, bin, [&](std::string_view part, f64) {
        if (parts.empty() || parts.back() != part) {
            parts.emplace_back(part);
        }
    });
    ASSERT_TRUE(direct.ok()) << direct.error().message;
    ASSERT_GE(direct.value().files.size(), 2U);
    EXPECT_EQ(direct.value().files[0], dir.path() / "disc.cue");
    EXPECT_EQ(direct.value().files[1], dir.path() / "disc.bin");
    ASSERT_EQ(direct.value().checksum_files.size(), 1U);
    EXPECT_EQ(direct.value().log, dir.path() / "disc.log");
    EXPECT_EQ(parts, (std::vector<std::string>{"Reading", "Checksums"}));

    CdReadSettings ccd;
    ccd.output = dir.path() / "copy.ccd";
    ccd.format = ImageOutput::clonecd;
    auto converted = read_cd_image(raw, data_cd(kSectors), {}, ccd);
    ASSERT_TRUE(converted.ok()) << converted.error().message;
    EXPECT_EQ(converted.value().files.front(), dir.path() / "copy.ccd");
    EXPECT_TRUE(std::filesystem::exists(dir.path() / "copy.img"));
    EXPECT_FALSE(std::filesystem::exists(dir.path() / ".dub-read-copy"));
    const auto log = test::read_file(converted.value().log);
    EXPECT_NE(std::string(log.begin(), log.end()).find("Format:"), std::string::npos);

    CdReadSettings iso;
    iso.output = dir.path() / "copy.iso";
    iso.format = ImageOutput::iso;
    auto user = read_cd_image(raw, data_cd(kSectors), {}, iso);
    ASSERT_TRUE(user.ok()) << user.error().message;
    const auto bytes = test::read_file(dir.path() / "copy.iso");
    ASSERT_EQ(bytes.size(), static_cast<usize>(kSectors) * cd::data_sector_bytes);
    const auto sector = raw.sector(5);
    EXPECT_TRUE(std::equal(bytes.begin() + 5 * 2048, bytes.begin() + 6 * 2048, sector.begin() + 16));
}

/// Measures the sector angles: an MDS file keeps them in its DPM block, a CloneCD image gets a DPM file next to it,
/// and the log tells how well the passes agree.
TEST(DiscRead, KeepsTheSectorAngles) {
    TestDir dir;
    constexpr s32 kSectors = 3000;
    RawDisc raw(kSectors);
    raw.spin(0.025, 0.0016);
    for (s32 s = 0; s < kSectors; ++s) {
        raw.set_header(s, mode1_header());
    }
    CdReadSettings mds;
    mds.output = dir.path() / "disc.mds";
    mds.format = ImageOutput::alcohol;
    mds.rip.measure_dpm = true;
    mds.rip.dpm_samples = 50;
    mds.rip.min_equal_reads = 1;
    auto alcohol = read_cd_image(raw, data_cd(kSectors), {}, mds);
    ASSERT_TRUE(alcohol.ok()) << alcohol.error().message;
    EXPECT_EQ(alcohol.value().rip.dpm, dir.path() / "disc.mds");
    EXPECT_FALSE(std::filesystem::exists(dir.path() / "disc.dpm"));
    auto image = fs::open_disc_image(dir.path() / "disc.mds");
    ASSERT_TRUE(image.ok()) << image.error().message;
    ASSERT_EQ(image.value()->dpm().resolution, 60U);
    EXPECT_NEAR(*image.value()->dpm().turns(2400), raw.turns(2400), 4.0 / formats::kDpmStepsPerTurn);
    const auto log = test::read_file(alcohol.value().log);
    EXPECT_NE(std::string(log.begin(), log.end()).find("Sector angles (DPM): measured"), std::string::npos);

    CdReadSettings ccd = mds;
    ccd.output = dir.path() / "copy.ccd";
    ccd.format = ImageOutput::clonecd;
    auto clone = read_cd_image(raw, data_cd(kSectors), {}, ccd);
    ASSERT_TRUE(clone.ok()) << clone.error().message;
    EXPECT_EQ(clone.value().rip.dpm, dir.path() / "copy.dpm");
    EXPECT_EQ(clone.value().files.back(), dir.path() / "copy.dpm");
    EXPECT_FALSE(fs::open_disc_image(dir.path() / "copy.ccd").value()->dpm().empty());
}

/// Refuses an ISO file of an audio CD before it reads the disc.
TEST(DiscRead, RefusesAnIsoOfAnAudioCd) {
    TestDir dir;
    RawDisc raw(100);
    DiscInfo disc;
    cd::TocTrack t;
    t.number = 1;
    t.audio = true;
    disc.toc.tracks.push_back(t);
    disc.toc.leadout = 100;
    CdReadSettings iso;
    iso.output = dir.path() / "audio.iso";
    iso.format = ImageOutput::iso;
    auto r = read_cd_image(raw, disc, {}, iso);
    ASSERT_FALSE(r.ok());
    EXPECT_EQ(r.error().code, ErrorCode::unsupported);
    EXPECT_EQ(raw.reads(), 0);
}

/// Reads a whole Xbox disc in a drive with the Kreon firmware: the protected sectors are zeros, and the log names them.
/// The drive is locked after the read.
TEST(DiscRead, ReadsAnXboxDisc) {
    TestDir dir;
    test::GameDriveState state;
    state.image = fs::test::make_xdvdfs_disc({{"default.xbe", std::vector<u8>(5000, 7)}});
    state.image.resize(state.image.size() + usize{4} * 2048);
    state.blank = 4;
    {
        auto drive = test::make_game_drive(state);
        auto disc = open_data_disc(*drive);
        ASSERT_TRUE(disc.ok()) << disc.error().message;
        ASSERT_TRUE(disc.value().has_value());
        EXPECT_EQ(disc.value()->name, "Xbox disc");
        EXPECT_EQ(disc.value()->sectors, state.sectors());
        EXPECT_EQ(disc.value()->blank, 4);
        EXPECT_TRUE(disc.value()->note.empty());
        DataReadSettings settings;
        settings.iso = dir.path() / "game.iso";
        settings.facts = disc.value()->facts();
        auto report = read_data_image(*disc.value()->reader, disc.value()->sectors, settings);
        ASSERT_TRUE(report.ok()) << report.error().message;
        EXPECT_TRUE(report.value().complete());
        EXPECT_EQ(report.value().retries, 0);
        EXPECT_EQ(test::read_file(report.value().iso), state.image);
        const auto log = test::read_file(report.value().log);
        const std::string text(log.begin(), log.end());
        EXPECT_NE(text.find("Xbox disc"), std::string::npos) << text;
        EXPECT_NE(text.find("Protected sectors (zeros)"), std::string::npos) << text;
    }
    EXPECT_EQ(state.lock, 0);
}

/// Opens an ordinary DVD with the name of its profile, and gives no data disc for a CD.
TEST(DiscRead, OpensAnOrdinaryDisc) {
    test::GameDriveState state;
    state.image.resize(usize{100} * 2048);
    state.kreon = false;
    auto drive = test::make_game_drive(state);
    auto disc = open_data_disc(*drive);
    ASSERT_TRUE(disc.ok()) << disc.error().message;
    ASSERT_TRUE(disc.value().has_value());
    EXPECT_EQ(disc.value()->name, cd::profile_name(cd::profile::dvd_rom));
    EXPECT_EQ(disc.value()->sectors, 100);
    EXPECT_EQ(disc.value()->facts().size(), 1U);
    state.profile = cd::profile::cd_rom;
    disc = open_data_disc(*drive);
    ASSERT_TRUE(disc.ok());
    EXPECT_FALSE(disc.value().has_value());
}

}  // namespace
}  // namespace dc::dub
