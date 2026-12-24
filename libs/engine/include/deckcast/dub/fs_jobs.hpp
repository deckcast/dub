// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The filesystem jobs of core (dc_fs_jobs) with the names of Dub: image conversion, checksum files, the image
/// browser, writes to USB drives and images of drives.

#include <deckcast/base/job.hpp>
#include <deckcast/fs_jobs/checksums.hpp>
#include <deckcast/fs_jobs/disc_user_source.hpp>
#include <deckcast/fs_jobs/drive_image.hpp>
#include <deckcast/fs_jobs/image_browse.hpp>
#include <deckcast/fs_jobs/image_convert.hpp>
#include <deckcast/fs_jobs/sample_bank_volume.hpp>
#include <deckcast/fs_jobs/usb_write.hpp>

#include <atomic>
#include <functional>
#include <string_view>
#include <utility>

namespace dc::dub {

// The code of Dub uses the jobs as if they were in its own namespace.
using namespace dc::fs_jobs;

/// The program name that Dub writes in checksum files.
inline constexpr std::string_view kGenerator = "DeckCast Dub";

/// The progress of a conversion: the part ("Writing" or "Checksums") and a fraction from 0 to 1 of all the work.
using ImageConvertProgress = JobControl::Listener;

/// Makes the control of a job from a progress function that takes only the fraction.
/// @param progress  Receives the fraction from 0 to 1. Can be empty.
/// @param cancel    The cancel flag, which can be null.
[[nodiscard]] inline JobControl fraction_control(std::function<void(f64)> progress,
                                                 const std::atomic<bool>* cancel = nullptr) {
    if (!progress) {
        return JobControl({}, cancel);
    }
    return JobControl([progress = std::move(progress)](std::string_view, f64 fraction) { progress(fraction); }, cancel);
}

}  // namespace dc::dub
