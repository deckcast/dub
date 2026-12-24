// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Opens the file system of the disc in a drive with the image browser of core.

#include <deckcast/base/result.hpp>
#include <deckcast/cd/drive.hpp>
#include <deckcast/dub/fs_jobs.hpp>

#include <memory>

namespace dc::dub {

/// Opens the file system of the disc in a drive (CD, DVD or BD). The browser keeps the drive. It reads the full TOC
/// when the drive gives it (all sessions); otherwise it reads the session information (READ TOC format 1) and opens
/// the last session. It fails with not_found for a blank disc or a disc with no data track, and with unsupported for
/// a session other than the last when the drive gives no full TOC.
[[nodiscard]] Result<std::unique_ptr<ImageBrowser>> open_drive_browser(std::unique_ptr<cd::Drive> drive,
                                                                       const BrowseOptions& options = {});

}  // namespace dc::dub
