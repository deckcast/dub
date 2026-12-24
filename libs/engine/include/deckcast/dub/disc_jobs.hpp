// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The disc jobs of core (dc_disc_jobs) with the names of Dub: the data of a disc, the rip of an album, the online
/// databases, the drive offset, CD+G, HDCD, and the jobs that burn, verify and copy discs.

#include <deckcast/cd/disc_reader.hpp>
#include <deckcast/disc_jobs/accuraterip_db.hpp>
#include <deckcast/disc_jobs/album.hpp>
#include <deckcast/disc_jobs/cd_copy.hpp>
#include <deckcast/disc_jobs/cover_art.hpp>
#include <deckcast/disc_jobs/ctdb.hpp>
#include <deckcast/disc_jobs/cue_burn.hpp>
#include <deckcast/disc_jobs/cue_sheet.hpp>
#include <deckcast/disc_jobs/data_burn.hpp>
#include <deckcast/disc_jobs/demo_disc.hpp>
#include <deckcast/disc_jobs/disc.hpp>
#include <deckcast/disc_jobs/disc_verify.hpp>
#include <deckcast/disc_jobs/drive_offset.hpp>
#include <deckcast/disc_jobs/gap_plan.hpp>
#include <deckcast/disc_jobs/hdcd_scan.hpp>
#include <deckcast/disc_jobs/image_burn.hpp>
#include <deckcast/disc_jobs/karaoke.hpp>
#include <deckcast/disc_jobs/rip_session.hpp>
#include <deckcast/disc_jobs/wav_writer.hpp>

namespace dc::dub {

// The code of Dub uses the jobs as if they were in its own namespace.
using namespace dc::disc_jobs;

}  // namespace dc::dub
