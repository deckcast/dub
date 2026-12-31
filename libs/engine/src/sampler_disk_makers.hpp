// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The makers of sampler disks: Akai, Ensoniq and Fairlight CMI. They take sounds from audio files of any format, from
/// the disk images of other samplers and from E-mu banks, and convert them to the format of the sampler. Only
/// disk_maker.cpp uses this header.

#include <deckcast/dub/disk_maker.hpp>

#include <span>

namespace dc::dub::detail {

/// Gives the makers of the samplers, in the order of the user interface.
[[nodiscard]] std::span<const DiskMaker* const> sampler_disk_makers() noexcept;

}  // namespace dc::dub::detail
