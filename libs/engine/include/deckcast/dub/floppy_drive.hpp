// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Floppy drives on a Greaseweazle USB adapter (roadmap milestone 5, step 4). Dub reads a whole disk into an image
/// and writes an image to a disk, with retries and a verify pass. Core (deckcast/fs/greaseweazle.hpp) drives the
/// board and encodes and decodes the MFM tracks; this module picks the board and the format and finds the format of a
/// disk from its boot sector.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/fs/fat_image.hpp>
#include <deckcast/fs/greaseweazle.hpp>
#include <deckcast/fs/serial_port.hpp>

#include <atomic>
#include <functional>
#include <span>
#include <string>
#include <vector>

namespace dc::dub {

/// The settings of a floppy read or write.
struct FloppyDriveSettings {
    std::string port;              ///< The serial port of the board. Empty: the first Greaseweazle.
    std::string format;            ///< The floppy format (read only), for example "1.44 MB". Empty: find it.
    fs::FloppyDriveOptions drive;  ///< The bus, the drive unit and the double step.
    u32 revolutions{2};            ///< The revolutions of each read.
    u32 retries{3};                ///< The tries of a track side again when sectors are bad.
    bool verify{true};             ///< Read each written track back (write only).
};

/// The result of a floppy read: the format and the report of the sectors.
struct FloppyDriveRead {
    const fs::FloppyFormat* format{nullptr};  ///< The format of the disk.
    fs::FloppyReport report;                  ///< The image and the bad sectors.
};

/// Opens a Greaseweazle board on a port (empty: the first one). Tests put an emulated board here.
using GreaseweazleOpener = std::function<Result<fs::Greaseweazle>(const std::string& port)>;

/// Sets the function that opens boards. An empty function sets the default, fs::open_greaseweazle().
void set_greaseweazle_opener(GreaseweazleOpener opener);

/// Lists the serial ports with a Greaseweazle board (USB ID 1209:4D69).
[[nodiscard]] std::vector<fs::SerialPortInfo> list_floppy_adapters();

/// Finds the format of the disk in the drive: it reads track 0 of side 0 at each density, reads the BIOS parameter
/// block of the boot sector, and looks up the size of the disk. Without a usable BIOS parameter block it takes the
/// two-sided format with the sectors of the track and the most cylinders. It fails with not_found when no density gives
/// sectors, and with unsupported when the size is not a known format.
[[nodiscard]] Result<const fs::FloppyFormat*> detect_floppy_format(fs::Greaseweazle& gw,
                                                                   const fs::FloppyDriveOptions& drive);

/// Reads a whole disk. A cancel stops it with conflict.
[[nodiscard]] Result<FloppyDriveRead> read_floppy_drive(const FloppyDriveSettings& settings,
                                                        const fs::FloppyProgress& progress = {},
                                                        const std::atomic<bool>* cancel = nullptr);

/// Writes an image to a disk. The format comes from the size of the image. It fails with invalid_argument for an
/// image that is not of a floppy format size. A cancel stops it with conflict.
[[nodiscard]] Result<fs::FloppyReport> write_floppy_drive(const FloppyDriveSettings& settings,
                                                          std::span<const u8> image,
                                                          const fs::FloppyProgress& progress = {},
                                                          const std::atomic<bool>* cancel = nullptr);

/// Gives one line for each bad sector of a report, for example "Cylinder 3, head 1, sector 7: bad data CRC".
[[nodiscard]] std::vector<std::string> describe_bad_sectors(const fs::FloppyReport& report);

}  // namespace dc::dub
