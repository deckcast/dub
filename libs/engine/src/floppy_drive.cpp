// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/dub/floppy_drive.hpp>

#include <deckcast/fs/flux.hpp>
#include <deckcast/fs/hfe.hpp>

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

}  // namespace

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

/// Opens the board, finds or looks up the format and reads the disk.
Result<FloppyDriveRead> read_floppy_drive(const FloppyDriveSettings& settings, const fs::FloppyProgress& progress,
                                          const std::atomic<bool>* cancel) {
    auto gw = open_board(settings.port);
    if (!gw.ok()) {
        return gw.error();
    }
    FloppyDriveRead out;
    if (settings.format.empty()) {
        auto found = detect_floppy_format(gw.value(), settings.drive);
        if (!found.ok()) {
            return found.error();
        }
        out.format = found.value();
    } else {
        out.format = fs::find_floppy_format(settings.format);
        if (out.format == nullptr) {
            return fail(ErrorCode::not_found, "There is no floppy format \"" + settings.format + "\"");
        }
    }
    auto geometry = fs::track_geometry(*out.format);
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

/// Opens the board and writes the image with the format of its size.
Result<fs::FloppyReport> write_floppy_drive(const FloppyDriveSettings& settings, std::span<const u8> image,
                                            const fs::FloppyProgress& progress, const std::atomic<bool>* cancel) {
    const auto* format = fs::find_floppy_format(u64{image.size()});
    if (format == nullptr) {
        return fail(ErrorCode::invalid_argument, "The image does not have the size of a floppy format");
    }
    auto geometry = fs::track_geometry(*format);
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
