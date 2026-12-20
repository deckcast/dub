// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/base/cancel.hpp>
#include <deckcast/dub/file_erase.hpp>

#include <algorithm>
#include <map>
#include <utility>

namespace dc::dub {

/// Rounds each range out to whole sectors and joins the runs that touch or overlap.
std::vector<SectorRange> sectors_of(const std::vector<fs::Extent>& ranges, u32 sector_bytes, u64 drive_sectors) {
    std::vector<SectorRange> out;
    if (sector_bytes == 0) {
        return out;
    }
    std::vector<std::pair<u64, u64>> runs;  // The first sector and the sector after the last one.
    runs.reserve(ranges.size());
    for (const auto& r : ranges) {
        const u64 first = r.block / sector_bytes;
        const u64 end = std::min(drive_sectors, (r.block + r.length + sector_bytes - 1) / sector_bytes);
        if (r.length != 0 && end > first) {
            runs.emplace_back(first, end);
        }
    }
    std::sort(runs.begin(), runs.end());
    for (const auto& [first, end] : runs) {
        if (!out.empty() && first <= out.back().first + out.back().sectors) {
            out.back().sectors = std::max(out.back().sectors, end - out.back().first);
        } else {
            out.push_back({first, end - first});
        }
    }
    return out;
}

/// Erases the sectors of the data, then puts the patches in the sectors that hold them and writes those sectors.
Result<FileEraseReport> write_erase_plan(fs::RawDrive& drive, const fs::ErasePlan& plan, EraseMode mode,
                                         const std::function<void(f64)>& progress, const std::atomic<bool>* cancel) {
    const u32 sector = drive.sector_size();
    if (sector == 0) {
        return fail(ErrorCode::invalid_argument, "The drive has no sector size");
    }
    const u64 drive_sectors = drive.size() / sector;
    for (const auto& p : plan.remove) {
        if (p.offset + p.bytes.size() > drive.size()) {
            return fail(ErrorCode::invalid_argument, "A change of the plan is past the end of the drive");
        }
    }
    FileEraseReport report;
    report.files = plan.files;
    report.folders = plan.folders;
    report.bytes = plan.bytes;
    report.kept = plan.kept;
    const auto runs = sectors_of(plan.data, sector, drive_sectors);
    for (const auto& r : runs) {
        report.overwritten += r.sectors * sector;
    }
    const auto data_progress = [&](f64 part) {
        if (progress) {
            progress(part * 0.98);
        }
    };
    if (auto erased = erase_sector_ranges(drive, runs, mode, data_progress, cancel); !erased.ok()) {
        return erased.error();
    }
    if (is_cancelled(cancel)) {
        return fail(ErrorCode::conflict, "The erase was cancelled");
    }
    std::map<u64, std::vector<u8>> sectors;  // The changed sectors, by number.
    for (const auto& p : plan.remove) {
        for (u64 at = 0; at < p.bytes.size();) {
            const u64 offset = p.offset + at;
            const u64 number = offset / sector;
            auto it = sectors.find(number);
            if (it == sectors.end()) {
                std::vector<u8> data(sector);
                if (auto read = drive.read(number * sector, data); !read.ok()) {
                    return read.error();
                }
                it = sectors.emplace(number, std::move(data)).first;
            }
            const u64 inside = offset % sector;
            const u64 n = std::min<u64>(sector - inside, p.bytes.size() - at);
            std::copy_n(p.bytes.begin() + static_cast<std::ptrdiff_t>(at), static_cast<std::ptrdiff_t>(n),
                        it->second.begin() + static_cast<std::ptrdiff_t>(inside));
            at += n;
        }
    }
    for (const auto& [number, data] : sectors) {
        if (auto written = drive.write(number * sector, data); !written.ok()) {
            return written.error();
        }
    }
    if (auto flushed = drive.flush(); !flushed.ok()) {
        return flushed.error();
    }
    report.removed = !plan.remove.empty();
    if (progress) {
        progress(1.0);
    }
    return report;
}

}  // namespace dc::dub
