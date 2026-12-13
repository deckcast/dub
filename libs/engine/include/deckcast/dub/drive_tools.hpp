// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// The drive tools of Dub: one request runs one tool of core (deckcast/cd/drive_tools.hpp) on a drive and
/// gives lines of text for the window and the command-line program. The tools show the drive (identity,
/// profiles, capabilities and region), lock the tray, close a track, a session or the disc, set the read
/// speed or the DVD region, format a BD-RE, and show one sector of the disc as hexadecimal bytes.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/cd/burn.hpp>
#include <deckcast/cd/drive.hpp>
#include <deckcast/cd/drive_tools.hpp>

#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace dc::dub {

/// The drive tools.
enum class DriveTool {
    info,                   ///< The identity, the profiles, the capabilities and the region of the drive.
    lock_tray,              ///< Lock the tray.
    unlock_tray,            ///< Unlock the tray.
    rezero,                 ///< Seek to the start of the disc.
    sync_cache,             ///< Write the cache of the drive to the disc.
    read_speed,             ///< Set the read speed: the value in kB/s, 0 for the maximum.
    close_track,            ///< Close a track: the value is the track number.
    close_session,          ///< Close the session. More sessions can follow.
    close_disc,             ///< Close the session and finalize the disc. No more data can be added.
    show_region,            ///< Show the DVD region of the drive.
    set_region,             ///< Set the DVD region: the value is the region, 1 to 8. It uses one change.
    format_bd_re,           ///< Format a BD-RE with spare areas.
    format_bd_re_no_spare,  ///< Format a BD-RE without spare areas.
    view_sector,            ///< Show a data sector (2048 bytes): the value is the LBA.
    view_raw_sector,  ///< Show a CD sector as on the disc (2352 bytes and the raw sub-channel): the value is the LBA.
};

/// All drive tools, in the order of the lists.
inline constexpr DriveTool kDriveTools[] = {
    DriveTool::info,
    DriveTool::lock_tray,
    DriveTool::unlock_tray,
    DriveTool::rezero,
    DriveTool::sync_cache,
    DriveTool::read_speed,
    DriveTool::close_track,
    DriveTool::close_session,
    DriveTool::close_disc,
    DriveTool::show_region,
    DriveTool::set_region,
    DriveTool::format_bd_re,
    DriveTool::format_bd_re_no_spare,
    DriveTool::view_sector,
    DriveTool::view_raw_sector,
};

/// One run of a drive tool.
struct DriveToolRequest {
    DriveTool tool{DriveTool::info};  ///< The tool.
    s64 value{0};                     ///< The value of the tool: a track, a speed, a region or an LBA.
};

/// Gives the name of a tool for the window, for example "Lock the tray".
[[nodiscard]] std::string_view drive_tool_label(DriveTool tool) noexcept;

/// Gives the name of a tool on the command line, for example "lock".
[[nodiscard]] std::string_view drive_tool_command(DriveTool tool) noexcept;

/// Finds a tool by its name on the command line. An unknown name gives nothing.
[[nodiscard]] std::optional<DriveTool> parse_drive_tool(std::string_view name) noexcept;

/// Tells if a tool takes a value (a track, a speed, a region or an LBA).
[[nodiscard]] bool drive_tool_has_value(DriveTool tool) noexcept;

/// Tells if a tool changes the disc or the drive so that the change cannot be undone: the close of the
/// disc, the region and the formats. Ask the user before these tools.
[[nodiscard]] bool drive_tool_is_permanent(DriveTool tool) noexcept;

/// Checks the value of a request: a track from 1 to 99, a speed from 0 to 65535 kB/s, a region from 1 to 8,
/// an LBA from 0. It fails with invalid_argument and a message for the user.
[[nodiscard]] Result<void> check_drive_tool(const DriveToolRequest& request);

/// Runs one tool on the drive and gives the lines of its result. The waits of the close and the formats
/// come from waits. It fails with the errors of check_drive_tool() and of the drive.
[[nodiscard]] Result<std::vector<std::string>> run_drive_tool(cd::Drive& drive, const DriveToolRequest& request,
                                                              const cd::BurnOptions& waits = {});

/// Gives the lines of the capabilities page: the media that the drive reads and writes, the CD-DA
/// features, the tray, the buffer and the write speeds.
[[nodiscard]] std::vector<std::string> describe_capabilities(const cd::DriveCapabilities& capabilities);

/// Gives one line for the region state, for example "Region 2 (RPC Phase II), 4 changes left".
[[nodiscard]] std::string describe_region(const cd::RegionState& region);

/// Gives the lines of a hexadecimal dump: 16 bytes for each line, with the offset from first_offset and
/// the printable ASCII characters.
[[nodiscard]] std::vector<std::string> hex_dump(std::span<const u8> data, u64 first_offset = 0);

}  // namespace dc::dub
