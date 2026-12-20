// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "deckcast/dub/raw_reader.hpp"

#include <deckcast/base/types.hpp>

#include <chrono>
#include <vector>

namespace dc::dub {

namespace {

/// The speed of a DPM measure: 10x (1764 kB/s), at a constant angular velocity.
constexpr u16 kDpmKbps = 1764;

/// The distance of the cache defeat read, in sectors. It is larger than the cache of most drives
/// (about 2 MB, or 900 sectors).
constexpr s32 kCacheDistance = 2000;

}  // namespace

/// Sends READ CD for raw sectors.
Result<void> DriveRawReader::read_raw(s32 lba, u32 count, cd::SubchannelMode subchannel, std::span<u8> out) {
    return drive_.read_raw(lba, count, subchannel, out);
}

/// Reads one sector at a distance from lba, or at the other end of a short disc.
void DriveRawReader::defeat_raw_cache(s32 lba, s32 disc_end) {
    s32 far = lba + kCacheDistance;
    if (far >= disc_end) {
        far = lba - kCacheDistance;
    }
    if (far < 0) {
        far = lba < disc_end / 2 ? disc_end - 1 : 0;
    }
    std::vector<u8> sector(cd::sector_bytes);
    (void)drive_.read_raw(far, 1, cd::SubchannelMode::none, sector);
}

/// Sets CAV for the measure and the default speed after it. A drive that refuses keeps its speed.
void DriveRawReader::set_dpm_speed(bool on) {
    (void)(on ? drive_.set_speed(kDpmKbps, cd::Rotation::cav) : drive_.set_speed(0xFFFF, cd::Rotation::clv));
}

/// Reads the steady clock.
f64 RawSectorReader::clock() const {
    return std::chrono::duration<f64>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

/// Reads the sector, then reads the clock.
Result<f64> ReaderDpmProbe::timed_read(s32 lba) {
    auto r = reader_.read_raw(lba, 1, cd::SubchannelMode::none, sector_);
    const f64 now = reader_.clock();
    if (!r.ok()) {
        return r.error();
    }
    return now;
}

}  // namespace dc::dub
