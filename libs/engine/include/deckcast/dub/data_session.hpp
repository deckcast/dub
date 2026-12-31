// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#pragma once

/// @file
/// Multisession data discs: add a session to an appendable disc and keep the files of the earlier sessions. The new
/// session has the new files and a new ISO 9660 (and Joliet) volume that also points to the old files, so a reader
/// that opens the last session sees all files. Only the new files take space.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/cd/disc_reader.hpp>
#include <deckcast/cd/drive.hpp>
#include <deckcast/dub/disc_jobs.hpp>
#include <deckcast/dub/fs_jobs.hpp>
#include <deckcast/fs/block_source.hpp>

#include <atomic>
#include <filesystem>
#include <functional>

namespace dc::dub {

/// The 2048-byte sectors of a disc reader as a block source, from LBA 0 to the end of the written area.
class DiscBlockSource : public fs::BlockSource {
public:
    /// Makes a source of blocks sectors of the reader. The reader must stay valid.
    DiscBlockSource(cd::DiscReader& reader, u64 blocks) noexcept : reader_(reader), blocks_(blocks) {}

    /// Gives 2048.
    [[nodiscard]] u32 block_size() const noexcept override { return 2048; }
    /// Gives the number of blocks.
    [[nodiscard]] u64 block_count() const noexcept override { return blocks_; }
    /// Reads the sectors with DiscReader::read_data().
    Result<void> read(u64 first, u32 count, std::span<u8> out) override;

private:
    cd::DiscReader& reader_;
    u64 blocks_;
};

/// The sectors of the disc in a drive as a block source.
class DriveBlockSource : public DiscBlockSource {
public:
    /// Makes a source of blocks sectors of the disc in the drive. The drive must stay open. The base class only keeps
    /// the reference to the reader, so the reader can come after it.
    DriveBlockSource(cd::Drive& drive, u64 blocks) noexcept : DiscBlockSource(reader_, blocks), reader_(drive) {}

private:
    cd::DriveReader reader_;
};

/// The facts of the disc for a new session.
struct SessionTarget {
    int sessions{0};       ///< The sessions on the disc.
    s32 last_session{0};   ///< The first sector of the last session.
    s32 next_writable{0};  ///< The first sector of the new session.
    s32 free{0};           ///< The sectors that the new session can use.
    std::string label;     ///< The label of the volume of the last session.
    u64 files{0};          ///< The files of the volume of the last session.
};

/// Reads the facts of an appendable disc for a new session: the state of the disc, the start of the last session
/// (READ TOC format 1) and its ISO 9660 volume. It fails with invalid_argument when the disc is blank or closed,
/// and with unsupported when the last session has no ISO 9660 volume.
[[nodiscard]] Result<SessionTarget> read_session_target(cd::Drive& drive);

/// The result of a new session.
struct SessionAppend {
    SessionTarget target;   ///< The disc before the write.
    DataBuildReport build;  ///< The image of the new session.
    DataBurnResult burn;    ///< The write of the image.
};

/// Plans the image of a new session: the same as plan_data_image() with the files of the last session. It fails as
/// read_session_target() and plan_data_image() do, and with invalid_argument when the session does not fit.
[[nodiscard]] Result<SessionAppend> plan_data_session(cd::Drive& drive, const DataBuildSettings& build);

/// Adds a session to the appendable disc in the drive: it reads the last session, builds the image of the new
/// session at build.output (with the files of the last session, see DataBuildSettings::previous), then writes it
/// with burn (one copy). The disc stays appendable when burn.keep_appendable is set. The progress gives 0 to 1: the
/// build first, then the write. It fails as plan_data_session(), DataBuildJob and DataBurnJob do, and
/// with io when the drive writes the session at another sector than it gave before.
[[nodiscard]] Result<SessionAppend> append_data_session(cd::Drive& drive, DataBuildSettings build,
                                                        DataBurnSettings burn,
                                                        const std::function<void(f64)>& progress = {},
                                                        const std::atomic<bool>* cancel = nullptr);

}  // namespace dc::dub
