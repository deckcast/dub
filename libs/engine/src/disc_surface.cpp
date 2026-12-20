// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/dub/disc_surface.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>

namespace dc::dub {

namespace {

/// The radius of the last sector of a full disc, in mm.
constexpr f64 kOuterMm = 58.0;

}  // namespace

/// Gives sqrt(r0² + s × a / π) for the sectors from the origin.
f64 DiscSpiral::radius(u64 block) const noexcept {
    const f64 s = std::max(static_cast<f64>(static_cast<s64>(block) - origin), 0.0);
    return std::sqrt(inner_mm * inner_mm + s * sector_area / std::numbers::pi);
}

/// Gives the part of a turn of the measured angle, or else of the turns of the model from the inner edge.
f64 DiscSpiral::turn(u64 block) const noexcept {
    if (dpm) {
        if (const auto t = dpm->turns(static_cast<s32>(static_cast<s64>(block) + first_address))) {
            return *t - std::floor(*t);
        }
    }
    const f64 turns = (radius(block) - inner_mm) / pitch_mm;
    return turns - std::floor(turns);
}

/// With measured angles: finds the block of the model at the radius, then the block near it whose measured angle is
/// the turn. Otherwise the block of the model.
f64 DiscSpiral::block_at(f64 radius_mm, f64 turn) const noexcept {
    const f64 model = model_block_at(radius_mm, turn);
    if (!dpm || model < 0) {
        return model;
    }
    const f64 lba = model + static_cast<f64>(first_address);
    const auto t = dpm->turns(static_cast<s32>(std::floor(lba)));
    if (!t) {
        return model;
    }
    f64 target = std::round(*t - turn) + turn;
    if (target < 0) {
        target += 1.0;
    }
    const auto at = dpm->lba_at(target);
    return at ? *at - static_cast<f64>(first_address) : model;
}

/// Finds the turn of the track nearest to the radius at the angle, then the sector there.
f64 DiscSpiral::model_block_at(f64 radius_mm, f64 turn) const noexcept {
    if (radius_mm < inner_mm || sector_area <= 0) {
        return -1.0;
    }
    const f64 k = std::round((radius_mm - inner_mm) / pitch_mm - turn);
    const f64 r = inner_mm + (k + turn) * pitch_mm;
    return std::max(std::numbers::pi * (r * r - inner_mm * inner_mm) / sector_area, 0.0) + static_cast<f64>(origin);
}

/// Picks the radius and the pitch of the media, then the area that fills the capacity up to 58 mm, and takes the
/// measured angles of the map when they are asked for.
DiscSpiral disc_spiral(const LinearMap& map, bool measured) noexcept {
    DiscSpiral spiral;
    const std::string& media = map.disc_media();
    if (media.rfind("CD", 0) == 0) {
        spiral.inner_mm = 25.0;
        // An 80-minute CD has a pitch of 1.5 µm, a 99-minute CD 1.4 µm; the Red Book disc has 1.6 µm.
        spiral.pitch_mm = media.find("80") != std::string::npos   ? 0.0015
                          : media.find("99") != std::string::npos ? 0.0014
                                                                  : 0.0016;
        spiral.origin = -150 - map.first_address();
    } else if (media.rfind("BD", 0) == 0) {
        spiral.inner_mm = 24.0;
        spiral.pitch_mm = 0.00032;
        spiral.origin = -map.first_address();
    } else {
        spiral.inner_mm = 24.0;
        spiral.pitch_mm = 0.00074;
        spiral.origin = -map.first_address();
    }
    spiral.outer_mm = kOuterMm;
    const f64 capacity = static_cast<f64>(std::max<u64>({map.disc_capacity(), map.size(), 1}));
    spiral.sector_area = std::numbers::pi * (kOuterMm * kOuterMm - spiral.inner_mm * spiral.inner_mm) / capacity;
    if (measured && map.has_dpm()) {
        spiral.dpm = map.dpm();
        spiral.first_address = map.first_address();
    }
    return spiral;
}

/// Computes the exact radius and turn at the start of each run of kRunBlocks blocks (a run with measured angles stops
/// at the next DPM entry), and steps the ring and the angle of the blocks in the run by the slope of the spiral there.
/// In a run of 64 blocks the curve of the spiral moves the angle by less than a hundredth of an angle cell, and the run
/// saves the square root of each block.
DiscRaster raster_disc(const DiscSpiral& spiral, std::span<const SectorClass> classes, u32 rings, u32 angles) {
    constexpr usize kRunBlocks = 64;
    DiscRaster raster;
    raster.rings = std::max<u32>(rings, 1);
    raster.angles = std::max<u32>(angles, 1);
    raster.blocks.assign(usize{raster.rings} * raster.angles, DiscRaster::none);
    std::vector<u8> ranks(raster.blocks.size(), 0);
    const f64 r0 = spiral.inner_mm;
    const f64 ring_mm = (spiral.outer_mm - r0) / raster.rings;
    const f64 area_over_pi = spiral.sector_area / std::numbers::pi;
    const f64 cells_per_mm = raster.angles / spiral.pitch_mm;
    const f64 last_angle = raster.angles;
    // Rank + 1 of each class, so that 0 means an empty cell.
    std::array<u8, kSectorClassCount> rank_of{};
    for (usize c = 0; c < rank_of.size(); ++c) {
        rank_of[c] = static_cast<u8>(sector_class_rank(static_cast<SectorClass>(c)) + 1);
    }
    for (usize run = 0, end = 0; run < classes.size(); run = end) {
        end = std::min(classes.size(), run + kRunBlocks);
        const f64 s = std::max(static_cast<f64>(static_cast<s64>(run) - spiral.origin), 0.0);
        const f64 r = std::sqrt(r0 * r0 + s * area_over_pi);
        // dr/ds = (a / π) / 2r. Blocks before the origin stay at the inner edge.
        const f64 dr = static_cast<s64>(run) < spiral.origin ? 0.0 : area_over_pi * 0.5 / r;
        const f64 turns = (r - r0) / spiral.pitch_mm;
        f64 angle = (turns - std::floor(turns)) * raster.angles;
        f64 ring = (r - r0) / ring_mm;
        f64 angle_step = dr * cells_per_mm;
        if (spiral.dpm) {
            // The measured angle is linear between two entries: a run stops at the next entry.
            const auto lba = static_cast<s32>(static_cast<s64>(run) + spiral.first_address);
            const auto t = spiral.dpm->turns(lba);
            if (t) {
                const auto& d = *spiral.dpm;
                const s64 next = d.start + (static_cast<s64>(lba - d.start) / d.resolution + 1) * d.resolution;
                end = std::min<usize>(end, static_cast<usize>(next - spiral.first_address));
                angle = (*t - std::floor(*t)) * raster.angles;
                angle_step = *d.density(lba) * raster.angles;
            }
        }
        const f64 ring_step = dr / ring_mm;
        for (usize b = run; b < end; ++b) {
            if (angle >= last_angle) {
                angle -= last_angle;
            }
            const auto ring_cell = std::min(static_cast<u32>(ring), raster.rings - 1);
            const auto angle_cell = std::min(static_cast<u32>(angle), raster.angles - 1);
            const usize cell = usize{ring_cell} * raster.angles + angle_cell;
            const u8 rank = rank_of[static_cast<u8>(classes[b])];
            if (rank > ranks[cell]) {
                ranks[cell] = rank;
                raster.blocks[cell] = static_cast<u32>(b);
            }
            angle += angle_step;
            ring += ring_step;
        }
    }
    return raster;
}

}  // namespace dc::dub
