// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include "deckcast/dub/drive_tools.hpp"

#include <deckcast/cd/data_burn.hpp>
#include <deckcast/cd/mmc.hpp>

#include <cstdio>
#include <initializer_list>
#include <string>
#include <utility>
#include <vector>

namespace dc::dub {

namespace {

/// The facts of one tool: its label, its command-line name, if it takes a value, and if it is permanent.
struct ToolFacts {
    DriveTool tool;
    std::string_view label;
    std::string_view command;
    bool value;
    bool permanent;
};

/// The facts of each tool.
constexpr ToolFacts kFacts[] = {
    {DriveTool::info, "Show the drive", "info", false, false},
    {DriveTool::lock_tray, "Lock the tray", "lock", false, false},
    {DriveTool::unlock_tray, "Unlock the tray", "unlock", false, false},
    {DriveTool::rezero, "Seek to the start (ReZero)", "rezero", false, false},
    {DriveTool::sync_cache, "Write the cache (Synchronize Cache)", "sync", false, false},
    {DriveTool::read_speed, "Set the read speed (kB/s, 0 for the maximum)", "speed", true, false},
    {DriveTool::close_track, "Close a track (track number)", "close-track", true, false},
    {DriveTool::close_session, "Close the session", "close-session", false, false},
    {DriveTool::close_disc, "Close the disc", "close-disc", false, true},
    {DriveTool::show_region, "Show the DVD region", "region", false, false},
    {DriveTool::set_region, "Change the DVD region (1 to 8)", "set-region", true, true},
    {DriveTool::format_bd_re, "Format the BD-RE (with spare areas)", "format-bd", false, true},
    {DriveTool::format_bd_re_no_spare, "Format the BD-RE (no spare areas)", "format-bd-no-spare", false, true},
    {DriveTool::view_sector, "Show a data sector (LBA)", "sector", true, false},
    {DriveTool::view_raw_sector, "Show a raw CD sector (LBA)", "raw-sector", true, false},
};

/// Gives the facts of a tool.
const ToolFacts& facts(DriveTool tool) noexcept {
    for (const auto& f : kFacts) {
        if (f.tool == tool) {
            return f;
        }
    }
    return kFacts[0];
}

/// Gives "yes" or "no".
const char* yes_no(bool value) noexcept {
    return value ? "yes" : "no";
}

/// Gives the names of the media of a list of flags, or "none".
std::string media_list(std::initializer_list<std::pair<bool, const char*>> media) {
    std::string out;
    for (const auto& [on, name] : media) {
        if (on) {
            out += (out.empty() ? "" : ", ") + std::string(name);
        }
    }
    return out.empty() ? "none" : out;
}

/// Gives the lines of the drive: the identity, the profiles, the capabilities and the region.
std::vector<std::string> drive_info(cd::Drive& drive) {
    std::vector<std::string> lines;
    if (auto id = drive.identity(); id.ok()) {
        lines.push_back("Drive: " + id.value().vendor + " " + id.value().product + " " + id.value().revision);
    }
    if (auto current = drive.current_profile(); current.ok()) {
        lines.push_back(std::string("Disc: ") +
                        (current.value() == cd::profile::none ? "none" : cd::profile_name(current.value())));
    }
    if (auto profiles = cd::read_profiles(drive); profiles.ok()) {
        std::string list;
        for (const auto& p : profiles.value()) {
            list += (list.empty() ? "" : ", ") + std::string(cd::profile_name(p.number));
        }
        lines.push_back("Media: " + list);
    } else {
        lines.push_back("Media: the drive gives no profile list");
    }
    if (auto caps = cd::read_capabilities(drive); caps.ok()) {
        for (auto& line : describe_capabilities(caps.value())) {
            lines.push_back(std::move(line));
        }
    } else {
        lines.push_back("Capabilities: the drive gives no page 2Ah");
    }
    if (auto region = cd::read_region(drive); region.ok()) {
        lines.push_back(describe_region(region.value()));
    } else {
        lines.push_back("Region: none (not a DVD drive, or no disc)");
    }
    return lines;
}

/// Reads one sector and gives its dump.
Result<std::vector<std::string>> view_sector(cd::Drive& drive, s32 lba, bool raw) {
    std::vector<u8> sector(raw ? cd::read_cd_sector_size(cd::C2Mode::none, cd::SubchannelMode::raw)
                               : cd::data_sector_bytes);
    auto read = raw ? drive.read_raw(lba, 1, cd::SubchannelMode::raw, sector) : drive.read_data(lba, 1, sector);
    if (!read.ok()) {
        return read.error();
    }
    std::vector<std::string> lines{"Sector " + std::to_string(lba) +
                                   (raw ? ": 2352 bytes and 96 bytes of sub-channel" : ": 2048 bytes")};
    for (auto& line : hex_dump(sector)) {
        lines.push_back(std::move(line));
    }
    return lines;
}

/// Turns a result without lines into one line.
Result<std::vector<std::string>> done(Result<void> result, std::string line) {
    if (!result.ok()) {
        return result.error();
    }
    return std::vector<std::string>{std::move(line)};
}

}  // namespace

/// Gives the label of a tool.
std::string_view drive_tool_label(DriveTool tool) noexcept {
    return facts(tool).label;
}

/// Gives the command-line name of a tool.
std::string_view drive_tool_command(DriveTool tool) noexcept {
    return facts(tool).command;
}

/// Finds a tool by its command-line name.
std::optional<DriveTool> parse_drive_tool(std::string_view name) noexcept {
    for (const auto& f : kFacts) {
        if (f.command == name) {
            return f.tool;
        }
    }
    return std::nullopt;
}

/// Tells if a tool takes a value.
bool drive_tool_has_value(DriveTool tool) noexcept {
    return facts(tool).value;
}

/// Tells if a tool cannot be undone.
bool drive_tool_is_permanent(DriveTool tool) noexcept {
    return facts(tool).permanent;
}

/// Checks the value of a request against the range of its tool.
Result<void> check_drive_tool(const DriveToolRequest& request) {
    const s64 v = request.value;
    switch (request.tool) {
        case DriveTool::read_speed:
            if (v < 0 || v > 65535) {
                return fail(ErrorCode::invalid_argument, "The read speed must be from 0 to 65535 kB/s");
            }
            break;
        case DriveTool::close_track:
            if (v < 1 || v > 99) {
                return fail(ErrorCode::invalid_argument, "The track must be from 1 to 99");
            }
            break;
        case DriveTool::set_region:
            if (v < 1 || v > 8) {
                return fail(ErrorCode::invalid_argument, "The region must be from 1 to 8");
            }
            break;
        case DriveTool::view_sector:
        case DriveTool::view_raw_sector:
            if (v < 0 || v > 0x7FFFFFFF) {
                return fail(ErrorCode::invalid_argument, "The LBA must be 0 or more");
            }
            break;
        default: break;
    }
    return {};
}

/// Runs one tool.
Result<std::vector<std::string>> run_drive_tool(cd::Drive& drive, const DriveToolRequest& request,
                                                const cd::BurnOptions& waits) {
    if (auto checked = check_drive_tool(request); !checked.ok()) {
        return checked.error();
    }
    switch (request.tool) {
        case DriveTool::info: return drive_info(drive);
        case DriveTool::lock_tray: return done(cd::lock_tray(drive, true), "The tray is locked");
        case DriveTool::unlock_tray: return done(cd::lock_tray(drive, false), "The tray is unlocked");
        case DriveTool::rezero: return done(cd::rezero(drive), "The drive is at the start of the disc");
        case DriveTool::sync_cache: return done(cd::synchronize_cache(drive, waits), "The cache is written");
        case DriveTool::read_speed:
            return done(drive.set_speed(request.value == 0 ? u16{0xFFFF} : static_cast<u16>(request.value)),
                        request.value == 0 ? "The read speed is the maximum"
                                           : "The read speed is " + std::to_string(request.value) + " kB/s");
        case DriveTool::close_track:
            return done(cd::close_disc(drive, cd::CloseTarget::track, static_cast<u16>(request.value), waits),
                        "Track " + std::to_string(request.value) + " is closed");
        case DriveTool::close_session:
            return done(cd::close_disc(drive, cd::CloseTarget::session, 0, waits), "The session is closed");
        case DriveTool::close_disc:
            return done(cd::close_disc(drive, cd::CloseTarget::disc, 0, waits), "The disc is closed");
        case DriveTool::show_region: {
            auto region = cd::read_region(drive);
            if (!region.ok()) {
                return region.error();
            }
            return std::vector<std::string>{describe_region(region.value())};
        }
        case DriveTool::set_region: {
            if (auto set = cd::set_region(drive, static_cast<int>(request.value)); !set.ok()) {
                return set.error();
            }
            auto region = cd::read_region(drive);
            return std::vector<std::string>{"The region is changed",
                                            region.ok() ? describe_region(region.value()) : "Region: unknown"};
        }
        case DriveTool::format_bd_re:
            return done(cd::format_bd_re(drive, cd::BdFormat::spare, waits), "The BD-RE is formatted");
        case DriveTool::format_bd_re_no_spare:
            return done(cd::format_bd_re(drive, cd::BdFormat::no_spare, waits),
                        "The BD-RE is formatted without spare areas");
        case DriveTool::view_sector: return view_sector(drive, static_cast<s32>(request.value), false);
        case DriveTool::view_raw_sector: return view_sector(drive, static_cast<s32>(request.value), true);
    }
    return fail(ErrorCode::invalid_argument, "Unknown drive tool");
}

/// Gives the lines of the capabilities page.
std::vector<std::string> describe_capabilities(const cd::DriveCapabilities& c) {
    std::vector<std::string> lines;
    lines.push_back("Reads: " + media_list({{true, "CD-ROM"},
                                            {c.read_cd_r, "CD-R"},
                                            {c.read_cd_rw, "CD-RW"},
                                            {c.read_dvd_rom, "DVD-ROM"},
                                            {c.read_dvd_r, "DVD-R"},
                                            {c.read_dvd_ram, "DVD-RAM"}}));
    lines.push_back("Writes: " +
                    media_list({{c.write_cd_r, "CD-R"},
                                {c.write_cd_rw, "CD-RW"},
                                {c.write_dvd_r, "DVD-R"},
                                {c.write_dvd_ram, "DVD-RAM"}}) +
                    (c.test_write ? " (with test write)" : ""));
    lines.push_back(std::string("Audio: accurate stream ") + yes_no(c.accurate_stream) + ", C2 pointers " +
                    yes_no(c.c2_pointers) + ", R-W sub-channel " + yes_no(c.rw_subchannel) +
                    (c.rw_deinterleaved ? " (also corrected)" : "") + ", ISRC " + yes_no(c.reads_isrc) +
                    ", catalogue number " + yes_no(c.reads_upc));
    lines.push_back(std::string("Tray: ") + cd::loading_mechanism_name(c.loading_mechanism) + ", lock " +
                    yes_no(c.lockable) + (c.locked ? " (locked now)" : "") + ", eject " + yes_no(c.ejectable));
    std::string speeds;
    for (const u32 s : c.write_speeds) {
        speeds += (speeds.empty() ? "" : ", ") + std::to_string(s);
    }
    lines.push_back("Buffer: " + std::to_string(c.buffer_kb) +
                    " kB. Write speed: " + std::to_string(c.write_speed_kbps) + " kB/s" +
                    (speeds.empty() ? std::string() : " (speeds of the disc: " + speeds + " kB/s)"));
    return lines;
}

/// Gives one line for the region state.
std::string describe_region(const cd::RegionState& r) {
    static constexpr const char* kTypes[] = {"no region set", "region set", "last change", "no more changes"};
    const int region = r.region();
    std::string line = "Region: ";
    line += region == 0 ? std::string("none") : std::to_string(region);
    line += r.rpc2 ? " (RPC Phase II, " : " (RPC Phase I, ";
    line += kTypes[r.type & 3];
    line += "), " + std::to_string(r.user_changes) + " user changes and " + std::to_string(r.vendor_resets) +
            " vendor resets left";
    return line;
}

/// Gives the dump lines: the offset, 16 bytes in hexadecimal, and the printable characters.
std::vector<std::string> hex_dump(std::span<const u8> data, u64 first_offset) {
    std::vector<std::string> lines;
    for (usize at = 0; at < data.size(); at += 16) {
        char offset[24];
        std::snprintf(offset, sizeof offset, "%08llx ", static_cast<unsigned long long>(first_offset + at));
        std::string line = offset;
        std::string text;
        for (usize i = 0; i < 16; ++i) {
            if (at + i < data.size()) {
                char hex[4];
                std::snprintf(hex, sizeof hex, " %02x", data[at + i]);
                line += hex;
                const u8 b = data[at + i];
                text += b >= 0x20 && b < 0x7F ? static_cast<char>(b) : '.';
            } else {
                line += "   ";
            }
        }
        lines.push_back(line + "  " + text);
    }
    return lines;
}

}  // namespace dc::dub
