// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/base/cancel.hpp>
#include <deckcast/dub/floppy_drive.hpp>

#include <deckcast/dub/drive_image.hpp>

#include <deckcast/fs/amiga.hpp>
#include <deckcast/fs/amiga_track.hpp>
#include <deckcast/fs/flux.hpp>
#include <deckcast/fs/hfe.hpp>

#include <algorithm>
#include <map>
#include <mutex>
#include <utility>

namespace dc::dub {
namespace {

/// Guards the opener.
std::mutex& opener_mutex() {
    static std::mutex m;
    return m;
}

/// Keeps the function that opens boards.
GreaseweazleOpener& opener_slot() {
    static GreaseweazleOpener opener;
    return opener;
}

/// Opens a board with the opener that is set, or with fs::open_greaseweazle().
Result<fs::Greaseweazle> open_board(const std::string& port) {
    GreaseweazleOpener opener;
    {
        const std::lock_guard lock(opener_mutex());
        opener = opener_slot();
    }
    return opener ? opener(port) : fs::open_greaseweazle(port);
}

/// Reads a little-endian 16-bit value.
u32 le16(const u8* p) noexcept {
    return u32{p[0]} | (u32{p[1]} << 8U);
}

/// Turns the motor on for track 0 of side 0, reads two revolutions, and turns the motor off.
Result<fs::FluxTrack> read_track_zero(fs::Greaseweazle& gw, const fs::FloppyDriveOptions& drive) {
    if (auto r = gw.set_bus(drive.bus); !r.ok()) {
        return r.error();
    }
    if (auto r = gw.select(drive.unit); !r.ok()) {
        return r.error();
    }
    /// Starts the motor, goes to track 0 and reads it.
    auto flux = [&]() -> Result<fs::FluxTrack> {
        if (auto r = gw.motor(drive.unit, true); !r.ok()) {
            return r.error();
        }
        if (auto r = gw.seek(0, 0); !r.ok()) {
            return r.error();
        }
        return gw.read_flux(2);
    }();
    (void)gw.motor(drive.unit, false);
    (void)gw.deselect();
    return flux;
}

/// The bytes of a sector of a floppy drive of the system.
constexpr u32 kSectorBytes = 512;

/// Gives the error of a stopped floppy job.
Error stopped_error() {
    return Error{ErrorCode::conflict, "The floppy job was stopped"};
}

/// Gives the text of a sector, for example "Cylinder 3, head 1, sector 7".
std::string sector_name(u32 cylinder, u32 head, u32 sector) {
    return "Cylinder " + std::to_string(cylinder) + ", head " + std::to_string(head) + ", sector " +
           std::to_string(sector);
}

/// Reads bytes from a drive, trying again up to retries more times. It gives the last error.
Result<void> read_with_retries(fs::RawDrive& drive, u64 offset, std::span<u8> out, u32 retries) {
    Result<void> r;
    for (u32 attempt = 0; attempt <= retries; ++attempt) {
        r = drive.read(offset, out);
        if (r.ok()) {
            return r;
        }
    }
    return r;
}

/// Writes bytes to a drive and, with verify, reads them back. It tries again up to retries more times. It gives the
/// problem of the last try, or an empty text.
std::string write_with_retries(fs::RawDrive& drive, u64 offset, std::span<const u8> data, u32 retries, bool verify) {
    std::string problem;
    std::vector<u8> back(data.size());
    for (u32 attempt = 0; attempt <= retries; ++attempt) {
        if (auto w = drive.write(offset, data); !w.ok()) {
            problem = "write error: " + w.error().message;
            continue;
        }
        if (!verify) {
            return {};
        }
        if (auto f = drive.flush(); !f.ok()) {
            problem = "write error: " + f.error().message;
            continue;
        }
        if (auto r = drive.read(offset, back); !r.ok()) {
            problem = "verify read error: " + r.error().message;
            continue;
        }
        if (std::equal(back.begin(), back.end(), data.begin())) {
            return {};
        }
        problem = "verify: the data is different";
    }
    return problem;
}

/// Finds the format of a floppy drive of the system: the name of the settings, else the size of the drive.
Result<const fs::FloppyFormat*> block_format(const fs::RawDrive& drive, const FloppyDriveSettings& settings) {
    if (drive.sector_size() != kSectorBytes) {
        return fail(ErrorCode::unsupported, "The drive does not have sectors of 512 bytes");
    }
    if (!settings.format.empty()) {
        const auto* f = fs::find_floppy_format(settings.format);
        if (f == nullptr) {
            return fail(ErrorCode::not_found, "There is no floppy format \"" + settings.format + "\"");
        }
        if (f->bytes() > drive.size()) {
            return fail(ErrorCode::invalid_argument, "The disk is smaller than the format " + std::string(f->name));
        }
        return f;
    }
    const auto* f = fs::find_floppy_format(drive.size());
    if (f == nullptr) {
        return fail(ErrorCode::unsupported, "The drive does not have the size of a floppy format");
    }
    return f;
}

}  // namespace

/// Compares the size with the floppy format table.
bool is_system_floppy_drive(const fs::RemovableDrive& drive) {
    return drive.sector_size == kSectorBytes && fs::find_floppy_format(drive.size) != nullptr;
}

/// Keeps the removable drives of a floppy size.
std::vector<fs::RemovableDrive> list_system_floppy_drives() {
    auto drives = fs::list_removable_drives();
    std::erase_if(drives,
                  /// Tells if the drive is not a floppy drive.
                  [](const fs::RemovableDrive& d) { return !is_system_floppy_drive(d); });
    return drives;
}

/// Reads each track side, then each sector of a track side that fails.
Result<FloppyDriveRead> read_floppy_block(fs::RawDrive& drive, const FloppyDriveSettings& settings,
                                          const fs::FloppyProgress& progress, const std::atomic<bool>* cancel) {
    auto format = block_format(drive, settings);
    if (!format.ok()) {
        return format.error();
    }
    FloppyDriveRead out;
    out.format = format.value();
    out.format_name = out.format->name;
    const auto& f = *out.format;
    const usize track_bytes = usize{f.sectors_per_track} * kSectorBytes;
    out.report.image.assign(f.bytes(), 0);
    for (u32 c = 0; c < f.cylinders; ++c) {
        for (u32 h = 0; h < f.heads; ++h) {
            if (is_cancelled(cancel)) {
                return stopped_error();
            }
            if (progress) {
                progress(c, h);
            }
            const usize at = (usize{c} * f.heads + h) * track_bytes;
            auto track = std::span<u8>(out.report.image).subspan(at, track_bytes);
            if (drive.read(at, track).ok()) {
                continue;
            }
            ++out.report.retried_tracks;
            if (read_with_retries(drive, at, track, settings.retries).ok()) {
                continue;
            }
            // Read each sector alone, so that the good sectors of the track are kept.
            for (u32 s = 0; s < f.sectors_per_track; ++s) {
                auto sector = track.subspan(usize{s} * kSectorBytes, kSectorBytes);
                auto r = read_with_retries(drive, at + usize{s} * kSectorBytes, sector, settings.retries);
                if (r.ok()) {
                    continue;
                }
                std::fill(sector.begin(), sector.end(), u8{0});
                if (settings.stop_on_error) {
                    return fail(ErrorCode::io, sector_name(c, h, s + 1) + ": " + r.error().message);
                }
                out.report.bad.push_back({c, h, s + 1, "read error: " + r.error().message});
            }
        }
    }
    return out;
}

/// Writes each track side with a verify, then each sector of a track side that fails.
Result<fs::FloppyReport> write_floppy_block(fs::RawDrive& drive, const FloppyDriveSettings& settings,
                                            std::span<const u8> image, const fs::FloppyProgress& progress,
                                            const std::atomic<bool>* cancel) {
    const auto* f = fs::find_floppy_format(u64{image.size()});
    if (f == nullptr || image.size() > drive.size()) {
        return fail(ErrorCode::invalid_argument, "The image does not have the size of the floppy disk");
    }
    if (drive.sector_size() != kSectorBytes) {
        return fail(ErrorCode::unsupported, "The drive does not have sectors of 512 bytes");
    }
    fs::FloppyReport report;
    const usize track_bytes = usize{f->sectors_per_track} * kSectorBytes;
    for (u32 c = 0; c < f->cylinders; ++c) {
        for (u32 h = 0; h < f->heads; ++h) {
            if (is_cancelled(cancel)) {
                return stopped_error();
            }
            if (progress) {
                progress(c, h);
            }
            const usize at = (usize{c} * f->heads + h) * track_bytes;
            const auto track = image.subspan(at, track_bytes);
            if (write_with_retries(drive, at, track, 0, settings.verify).empty()) {
                continue;
            }
            ++report.retried_tracks;
            for (u32 s = 0; s < f->sectors_per_track; ++s) {
                const auto sector = track.subspan(usize{s} * kSectorBytes, kSectorBytes);
                const auto problem =
                    write_with_retries(drive, at + usize{s} * kSectorBytes, sector, settings.retries, settings.verify);
                if (problem.empty()) {
                    continue;
                }
                if (settings.stop_on_error) {
                    return fail(ErrorCode::io, sector_name(c, h, s + 1) + ": " + problem);
                }
                report.bad.push_back({c, h, s + 1, problem});
            }
        }
    }
    if (auto flushed = drive.flush(); !flushed.ok()) {
        return flushed.error();
    }
    return report;
}

/// Keeps the opener for the next reads and writes.
void set_greaseweazle_opener(GreaseweazleOpener opener) {
    const std::lock_guard lock(opener_mutex());
    opener_slot() = std::move(opener);
}

/// Asks core for the ports with the USB ID of the board.
std::vector<fs::SerialPortInfo> list_floppy_adapters() {
    return fs::list_greaseweazle_ports();
}

/// Decodes track 0 at each density and reads the size of the disk from the boot sector.
Result<const fs::FloppyFormat*> detect_floppy_format(fs::Greaseweazle& gw, const fs::FloppyDriveOptions& drive) {
    auto flux = read_track_zero(gw, drive);
    if (!flux.ok()) {
        return flux.error();
    }
    std::map<u32, std::vector<u8>> best;
    for (const double cell : {1.0, 2.0, 0.5}) {
        std::map<u32, std::vector<u8>> good;
        for (auto& s : fs::decode_mfm_track(fs::flux_to_cells(flux.value(), cell, 0).bits)) {
            if (s.header_ok && s.data_ok && s.cylinder == 0 && s.size == 512) {
                good.try_emplace(s.sector, std::move(s.data));
            }
        }
        if (good.size() > best.size()) {
            best = std::move(good);
        }
    }
    if (best.empty()) {
        return fail(ErrorCode::not_found, "Track 0 of the disk has no sectors that Dub reads (MFM, 512 bytes)");
    }
    const auto boot = best.find(1);
    if (boot != best.end()) {
        const u8* b = boot->second.data();
        const u32 total = le16(b + 19);
        if (le16(b + 11) == 512 && total != 0) {
            if (const auto* f = fs::find_floppy_format(u64{total} * 512); f != nullptr) {
                return f;
            }
        }
    }
    const auto spt = static_cast<u32>(best.rbegin()->first);
    const fs::FloppyFormat* pick = nullptr;
    for (const auto& f : fs::floppy_formats()) {
        if (f.sectors_per_track == spt && f.heads == 2 && (pick == nullptr || f.cylinders > pick->cylinders)) {
            pick = &f;
        }
    }
    if (pick == nullptr) {
        return fail(ErrorCode::unsupported,
                    "Track 0 has " + std::to_string(spt) + " sectors, which is not a floppy format that Dub knows");
    }
    return pick;
}

/// Decodes track 0 as Amiga sectors at 2 µs and at 1 µs cells, and keeps the density with more good sectors.
Result<fs::FloppyTrackGeometry> detect_amiga_disk(fs::Greaseweazle& gw, const fs::FloppyDriveOptions& drive) {
    auto flux = read_track_zero(gw, drive);
    if (!flux.ok()) {
        return flux.error();
    }
    usize best = 0;
    bool high = false;
    for (const bool hd : {false, true}) {
        const auto cells = fs::flux_to_cells(flux.value(), hd ? 1.0 : 2.0, 0);
        const auto sectors = fs::decode_amiga_mfm_track(cells.bits, cells.count);
        const auto good = static_cast<usize>(
            std::count_if(sectors.begin(), sectors.end(),
                          /// Tells if the sector is a good sector of track 0.
                          [](const fs::AmigaSector& a) { return a.header_ok && a.data_ok && a.track == 0; }));
        if (good > best) {
            best = good;
            high = hd;
        }
    }
    if (best == 0) {
        return fail(ErrorCode::not_found, "Track 0 of the disk has no sectors that Dub reads (PC or Amiga MFM)");
    }
    return fs::amiga_track_geometry(high);
}

/// Opens the system drive or the board, finds or looks up the format and reads the disk.
Result<FloppyDriveRead> read_floppy_drive(const FloppyDriveSettings& settings, const fs::FloppyProgress& progress,
                                          const std::atomic<bool>* cancel) {
    if (!settings.device.empty()) {
        auto drive = open_raw_drive(settings.device);
        if (!drive.ok()) {
            return drive.error();
        }
        return read_floppy_block(*drive.value(), settings, progress, cancel);
    }
    auto gw = open_board(settings.port);
    if (!gw.ok()) {
        return gw.error();
    }
    FloppyDriveRead out;
    Result<fs::FloppyTrackGeometry> geometry = fail(ErrorCode::not_found, "No format");
    if (settings.format == kAmigaDdFormat || settings.format == kAmigaHdFormat) {
        geometry = fs::amiga_track_geometry(settings.format == kAmigaHdFormat);
    } else if (settings.format.empty()) {
        auto found = detect_floppy_format(gw.value(), settings.drive);
        if (found.ok()) {
            out.format = found.value();
        } else if (found.error().code == ErrorCode::not_found) {
            // No PC sectors on track 0: look for an Amiga disk.
            geometry = detect_amiga_disk(gw.value(), settings.drive);
            if (!geometry.ok()) {
                return geometry.error();
            }
        } else {
            return found.error();
        }
    } else {
        out.format = fs::find_floppy_format(settings.format);
        if (out.format == nullptr) {
            return fail(ErrorCode::not_found, "There is no floppy format \"" + settings.format + "\"");
        }
    }
    if (out.format != nullptr) {
        geometry = fs::track_geometry(*out.format);
        out.format_name = out.format->name;
    } else {
        out.format_name = geometry.ok() && geometry.value().sectors == 22 ? kAmigaHdFormat : kAmigaDdFormat;
    }
    if (!geometry.ok()) {
        return geometry.error();
    }
    fs::FloppyReadOptions options;
    options.drive = settings.drive;
    options.revolutions = settings.revolutions;
    options.retries = settings.retries;
    auto report = fs::read_floppy(gw.value(), geometry.value(), options, progress, cancel);
    if (!report.ok()) {
        return report.error();
    }
    out.report = std::move(report).value();
    return out;
}

/// Opens the system drive or the board and writes the image with the format of its size.
Result<fs::FloppyReport> write_floppy_drive(const FloppyDriveSettings& settings, std::span<const u8> image,
                                            const fs::FloppyProgress& progress, const std::atomic<bool>* cancel) {
    if (!settings.device.empty()) {
        auto drive = open_raw_drive(settings.device);
        if (!drive.ok()) {
            return drive.error();
        }
        return write_floppy_block(*drive.value(), settings, image, progress, cancel);
    }
    const auto* format = fs::find_floppy_format(u64{image.size()});
    Result<fs::FloppyTrackGeometry> geometry = fail(ErrorCode::invalid_argument, "No format");
    if (format != nullptr) {
        geometry = fs::track_geometry(*format);
    } else if (image.size() == fs::kAdfDoubleDensityBytes || image.size() == fs::kAdfHighDensityBytes) {
        geometry = fs::amiga_track_geometry(image.size() == fs::kAdfHighDensityBytes);
    } else {
        return fail(ErrorCode::invalid_argument, "The image does not have the size of a floppy format");
    }
    if (!geometry.ok()) {
        return geometry.error();
    }
    auto gw = open_board(settings.port);
    if (!gw.ok()) {
        return gw.error();
    }
    fs::FloppyWriteOptions options;
    options.drive = settings.drive;
    options.verify = settings.verify;
    options.retries = settings.retries;
    return fs::write_floppy(gw.value(), geometry.value(), image, options, progress, cancel);
}

/// Writes one line for each bad sector.
std::vector<std::string> describe_bad_sectors(const fs::FloppyReport& report) {
    std::vector<std::string> lines;
    lines.reserve(report.bad.size());
    for (const auto& b : report.bad) {
        lines.push_back("Cylinder " + std::to_string(b.cylinder) + ", head " + std::to_string(b.head) + ", sector " +
                        std::to_string(b.sector) + ": " + b.problem);
    }
    return lines;
}

}  // namespace dc::dub
