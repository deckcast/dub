// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The physical place of each sector of an optical disc, for the "Disc surface" view of the sector map.
///
/// A CD, a DVD and a BD have one spiral track from the inner edge of the data area to the outer edge. The disc turns
/// at a constant linear speed, so each sector takes the same length of the track and the same area of the disc. For
/// a sector s (counted from the inner edge), with the area a of one sector and the track pitch p:
///
///     r(s) = sqrt(r0² + s × a / π)       turn(s) = frac((r(s) − r0) / p)
///
/// The disc of the image gives r0 and p (CD 25 mm and 1.6 µm, DVD 24 mm and 0.74 µm, BD 24 mm and 0.32 µm). The area
/// of one sector comes from the capacity of the standard disc that holds the image: the last sector of a full disc
/// is at 58 mm. So the radius of a sector is near its real place (a real disc can differ by some tenths of a
/// millimetre), and damage at a radius, such as a ring scratch or a stain, shows at its real radius. The angle is an
/// estimate: an image does not keep the exact pitch and speed of the disc, and a small error in them turns the angle
/// of the outer sectors by many turns.
///
/// An image with measured angles (DPM, see deckcast/formats/dpm.hpp) gives the real angle of each sector from the start
/// sector of the measure: the spiral then takes its turn from the DPM data, and keeps the radius of the model.
///
/// raster_disc() puts each sector into a polar grid of rings and angles, and keeps the sector of the highest rank of
/// each cell of the grid, so that one bad sector stays visible.

#include <deckcast/base/types.hpp>
#include <deckcast/dub/sector_map.hpp>
#include <deckcast/formats/dpm.hpp>

#include <memory>
#include <span>
#include <vector>

namespace dc::dub {

/// The spiral of an optical disc: where each block of a LinearMap is.
struct DiscSpiral {
    f64 inner_mm{25.0};                           ///< The radius of the first sector of the data area.
    f64 outer_mm{58.0};                           ///< The radius of the last sector of a full disc.
    f64 pitch_mm{0.0016};                         ///< The distance between two turns of the track.
    f64 sector_area{0};                           ///< The area of one sector, in mm².
    s64 origin{0};                                ///< The block at the inner edge (the first sector of the data area).
    std::shared_ptr<const formats::DpmData> dpm;  ///< The measured angles, or nullptr for the angles of the model.
    s64 first_address{0};                         ///< The address of block 0, for the DPM data.

    /// Tells if the turns come from measured angles.
    [[nodiscard]] bool measured() const noexcept { return dpm != nullptr; }

    /// Gives the radius of a block, in mm. A block before the origin is at the inner edge.
    [[nodiscard]] f64 radius(u64 block) const noexcept;
    /// Gives the turn of a block, from 0 to 1 (clockwise from the start of the track, or from the start sector of the
    /// measured angles). A block outside the measured angles gets the turn of the model.
    [[nodiscard]] f64 turn(u64 block) const noexcept;
    /// Gives the block on the track at a radius and a turn, or a negative value inside the inner edge.
    [[nodiscard]] f64 block_at(f64 radius_mm, f64 turn) const noexcept;

private:
    /// Gives the block on the track of the model at a radius and a turn.
    [[nodiscard]] f64 model_block_at(f64 radius_mm, f64 turn) const noexcept;
};

/// Gives the spiral of the disc of a map (LinearMap::disc_media() and disc_capacity()): the radius and the track pitch
/// of a CD, a DVD or a BD, and the sector area that puts the last sector of the capacity at 58 mm. A CD map starts at
/// LBA −150, the first sector of the program area. With measured, a map with DPM data gives the measured angles.
[[nodiscard]] DiscSpiral disc_spiral(const LinearMap& map, bool measured = true) noexcept;

/// The sectors of a disc in a polar grid.
struct DiscRaster {
    /// The value of a cell of the grid with no sector.
    static constexpr u32 none = ~u32{0};

    u32 rings{0};             ///< The rings, from the inner edge of the data area to the outer edge.
    u32 angles{0};            ///< The cells of each ring, from the start of the track, clockwise.
    std::vector<u32> blocks;  ///< For each ring, then each angle: the block of the highest rank there, or none.

    /// Gives the block at a ring and an angle cell, or none.
    [[nodiscard]] u32 at(u32 ring, u32 angle) const noexcept { return blocks[usize{ring} * angles + angle]; }
};

/// Puts each block of the classes into the grid of rings × angles between the inner and the outer radius of the
/// spiral, and keeps the block of the highest rank (sector_class_rank()) of each cell. The first block of a rank
/// wins, so the result does not depend on the order of equal blocks.
[[nodiscard]] DiscRaster raster_disc(const DiscSpiral& spiral, std::span<const SectorClass> classes, u32 rings,
                                     u32 angles);

}  // namespace dc::dub
