// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The filesystem jobs of core (dc_fs_jobs) with the names of Dub: image conversion, checksum files, the image
/// browser, writes to USB drives, images of drives, and data images from files and folders.

#include <deckcast/base/job.hpp>
#include <deckcast/fs_jobs/checksums.hpp>
#include <deckcast/fs_jobs/data_build.hpp>
#include <deckcast/fs_jobs/disc_user_source.hpp>
#include <deckcast/fs_jobs/drive_image.hpp>
#include <deckcast/fs_jobs/host_tree.hpp>
#include <deckcast/fs_jobs/image_browse.hpp>
#include <deckcast/fs_jobs/image_convert.hpp>
#include <deckcast/fs_jobs/mp3_disc.hpp>
#include <deckcast/fs_jobs/sample_bank_volume.hpp>
#include <deckcast/fs_jobs/usb_write.hpp>

#include <string_view>

namespace dc::dub {

// The code of Dub uses the jobs as if they were in its own namespace.
using namespace dc::fs_jobs;

/// The program name that Dub writes in checksum files and in data images.
inline constexpr std::string_view kGenerator = "DeckCast Dub";

/// The progress of a conversion: the part ("Writing" or "Checksums") and a fraction from 0 to 1 of all the work.
using ImageConvertProgress = JobControl::Listener;

}  // namespace dc::dub
