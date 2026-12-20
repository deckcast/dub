// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/dub/disc_surface.hpp>

#include <gtest/gtest.h>

#include <cmath>
#include <vector>

namespace dc::dub {
namespace {

/// Makes the map of a disc of a media and a capacity, with some sectors of one class.
LinearMap disc(const std::string& media, u64 capacity, u64 sectors) {
    LinearMap map("Sectors", 0, 2048);
    map.append(SectorClass::mode1, sectors);
    map.set_disc(media, capacity);
    return map;
}

/// Gives each media its inner radius and track pitch, and puts the last sector of a full disc at 58 mm.
TEST(DiscSurface, FitsTheSpiralOfEachMedia) {
    const auto cd = disc_spiral(disc("CD, 74 min", 333000, 1000));
    EXPECT_DOUBLE_EQ(cd.inner_mm, 25.0);
    EXPECT_DOUBLE_EQ(cd.pitch_mm, 0.0016);
    EXPECT_EQ(cd.origin, -150);
    EXPECT_NEAR(cd.radius(0), 25.0, 0.05);
    EXPECT_NEAR(cd.radius(333000 - 150), 58.0, 1e-9);
    EXPECT_DOUBLE_EQ(disc_spiral(disc("CD, 80 min", 360000, 1000)).pitch_mm, 0.0015);
    EXPECT_DOUBLE_EQ(disc_spiral(disc("CD, 99 min", 445500, 1000)).pitch_mm, 0.0014);

    const auto dvd = disc_spiral(disc("DVD, single layer", 2295104, 1000));
    EXPECT_DOUBLE_EQ(dvd.inner_mm, 24.0);
    EXPECT_DOUBLE_EQ(dvd.pitch_mm, 0.00074);
    EXPECT_DOUBLE_EQ(dvd.radius(0), 24.0);
    EXPECT_NEAR(dvd.radius(2295104), 58.0, 1e-9);
    // Half the sectors fill half the area of the data area, so they end past the middle of the radius.
    EXPECT_NEAR(dvd.radius(2295104 / 2), std::sqrt((24.0 * 24.0 + 58.0 * 58.0) / 2.0), 1e-6);
    EXPECT_DOUBLE_EQ(disc_spiral(disc("BD, single layer", 12219392, 1000)).pitch_mm, 0.00032);
}

/// Moves one track pitch out for each turn of the disc, and finds the block again from its radius and its turn.
TEST(DiscSurface, FindsTheBlockAtARadiusAndATurn) {
    const auto spiral = disc_spiral(disc("DVD, single layer", 2295104, 1000));
    for (const u64 block : {u64{0}, u64{1000}, u64{500000}, u64{2295103}}) {
        const f64 turn = spiral.turn(block);
        EXPECT_GE(turn, 0.0);
        EXPECT_LT(turn, 1.0);
        EXPECT_NEAR(spiral.block_at(spiral.radius(block), turn), static_cast<f64>(block), 0.5) << block;
        // A point a little off the track finds the same turn of the track.
        EXPECT_NEAR(spiral.block_at(spiral.radius(block) + spiral.pitch_mm * 0.3, turn), static_cast<f64>(block), 0.5);
    }
    EXPECT_LT(spiral.block_at(20.0, 0.5), 0.0);  // Inside the inner edge.
}

/// Puts each block into the cell of its radius and its turn, and keeps the bad block of a cell over the good ones.
TEST(DiscSurface, PutsTheBlocksIntoAPolarGrid) {
    auto map = disc("DVD, single layer", 2295104, 2295104 / 4);
    const auto spiral = disc_spiral(map);
    std::vector<SectorClass> classes(map.blocks());
    const u32 bad = 300000;
    classes[bad] = SectorClass::edc_error;
    const auto raster = raster_disc(spiral, classes, 100, 360);
    ASSERT_EQ(raster.blocks.size(), 100U * 360U);
    const auto ring = static_cast<u32>((spiral.radius(bad) - spiral.inner_mm) / ((58.0 - 24.0) / 100));
    const auto angle = static_cast<u32>(spiral.turn(bad) * 360);
    EXPECT_EQ(raster.at(ring, angle), bad);
    // A quarter of the sectors fill the inner rings; the outer rings stay empty.
    EXPECT_NE(raster.at(0, 0), DiscRaster::none);
    EXPECT_EQ(raster.at(99, 0), DiscRaster::none);
}

/// Gives DPM data of a CD whose pitch is 1.5 µm in place of 1.6 µm: 1/256 turns at each 100 sectors from LBA 0.
formats::DpmData measured_cd(u32 sectors) {
    formats::DpmData dpm{0, 100, {}};
    const auto turns = [](f64 lba) {
        const f64 a = (58.0 * 58.0 - 25.0 * 25.0) / 333000.0;
        return (std::sqrt(625.0 + (lba + 150.0) * a) - std::sqrt(625.0 + 150.0 * a)) / 0.0015;
    };
    for (u32 lba = 100; lba < sectors; lba += 100) {
        dpm.entries.push_back(static_cast<u32>(std::lround(turns(lba) * formats::kDpmStepsPerTurn)));
    }
    return dpm;
}

/// Takes the turn of each block from the measured angles, finds the block again from its radius and its measured
/// turn, and puts a bad block into the grid cell of its measured angle.
TEST(DiscSurface, UsesMeasuredAngles) {
    auto map = disc("CD, 74 min", 333000, 100000);
    const auto dpm = measured_cd(100000);
    map.set_dpm(dpm);
    ASSERT_TRUE(map.has_dpm());
    const auto estimated = disc_spiral(map, false);
    EXPECT_FALSE(estimated.measured());
    const auto spiral = disc_spiral(map);
    ASSERT_TRUE(spiral.measured());
    for (const u64 block : {u64{50}, u64{12345}, u64{77777}}) {
        const f64 t = *dpm.turns(static_cast<s32>(block));
        EXPECT_NEAR(spiral.turn(block), t - std::floor(t), 1e-9);
        EXPECT_NEAR(spiral.block_at(spiral.radius(block), spiral.turn(block)), static_cast<f64>(block), 1.0) << block;
    }
    // The estimated angle of an outer block is far from the measured one: the pitch is not the pitch of the model.
    EXPECT_GT(std::abs(spiral.turn(77777) - estimated.turn(77777)), 0.01);

    std::vector<SectorClass> classes(map.blocks());
    const u32 bad = 77777;
    classes[bad] = SectorClass::edc_error;
    const auto raster = raster_disc(spiral, classes, 120, 360);
    const auto ring = static_cast<u32>((spiral.radius(bad) - spiral.inner_mm) / ((58.0 - 25.0) / 120));
    const auto angle = static_cast<u32>(spiral.turn(bad) * 360);
    EXPECT_EQ(raster.at(ring, angle), bad);
}

}  // namespace
}  // namespace dc::dub
