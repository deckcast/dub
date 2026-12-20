// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Floppy drives (roadmap milestone 5, steps 3 and 4). Dub reads a whole disk into an image and writes an image to a
/// disk, with retries and a verify pass, through one of two kinds of drive:
///
/// - A floppy drive of the system (step 3): a USB floppy drive or a built-in drive, opened as a removable drive
///   (dc::fs::open_removable_drive()). Dub reads and writes one track at a time, then each sector of a track that
///   fails, so that each bad sector is named by its cylinder, head and sector.
/// - A Greaseweazle USB adapter (step 4). Core (deckcast/fs/greaseweazle.hpp) drives the board and encodes and
///   decodes the MFM tracks; this module picks the board and the format and finds the format of a disk from its boot
///   sector.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/fs/fat_image.hpp>
#include <deckcast/fs/greaseweazle.hpp>
#include <deckcast/fs/removable_drive.hpp>
#include <deckcast/fs/serial_port.hpp>

#include <atomic>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace dc::dub {

/// The settings of a floppy read or write.
struct FloppyDriveSettings {
    std::string device;  ///< A floppy drive of the system (see list_system_floppy_drives()). Empty: a Greaseweazle.
    std::string port;    ///< The serial port of the board. Empty: the first Greaseweazle.
    std::string format;  ///< The floppy format (read only), for example "1.44 MB". Empty: find it.
    fs::FloppyDriveOptions drive;  ///< The bus, the drive unit and the double step.
    u32 revolutions{2};            ///< The revolutions of each read.
    u32 retries{3};                ///< The tries of a track side again when sectors are bad.
    bool verify{true};             ///< Read each written track back (write only).
    bool stop_on_error{false};     ///< Stop at the first sector that stays bad after the retries (system drives).
};

/// The name of the Amiga double density format (880 KB, 11 sectors on each track side). FloppyDriveSettings::format
/// takes it.
inline constexpr std::string_view kAmigaDdFormat = "Amiga 880 KB";
/// The name of the Amiga high density format (1.76 MB, 22 sectors on each track side).
inline constexpr std::string_view kAmigaHdFormat = "Amiga 1.76 MB";

/// The result of a floppy read: the format and the report of the sectors.
struct FloppyDriveRead {
    const fs::FloppyFormat* format{nullptr};  ///< The FAT format of the disk, or nullptr for an Amiga disk.
    std::string format_name;                  ///< The name of the format, for example "1.44 MB" or "Amiga 880 KB".
    fs::FloppyReport report;                  ///< The image and the bad sectors (an ADF image for an Amiga disk).
};

/// Opens a Greaseweazle board on a port (empty: the first one). Tests put an emulated board here.
using GreaseweazleOpener = std::function<Result<fs::Greaseweazle>(const std::string& port)>;

/// Sets the function that opens boards. An empty function sets the default, fs::open_greaseweazle().
void set_greaseweazle_opener(GreaseweazleOpener opener);

/// Lists the serial ports with a Greaseweazle board (USB ID 1209:4D69).
[[nodiscard]] std::vector<fs::SerialPortInfo> list_floppy_adapters();

/// Tells if a removable drive is a floppy drive with a disk: its size is the size of a floppy format and its sectors
/// have 512 bytes.
[[nodiscard]] bool is_system_floppy_drive(const fs::RemovableDrive& drive);

/// Lists the floppy drives of the system that have a disk: the removable drives for which is_system_floppy_drive()
/// is true.
[[nodiscard]] std::vector<fs::RemovableDrive> list_system_floppy_drives();

/// Reads a whole disk of a floppy drive of the system, one track at a time. The format is settings.format, or else
/// the format of the size of the drive. A track that fails is read again (settings.retries times), then each of its
/// sectors is read alone with the same retries. A sector that stays bad is zeros in the image and is in the report,
/// or, with stop_on_error, stops the read with io and the cylinder, head and sector in the message. A cancel stops it
/// with conflict.
[[nodiscard]] Result<FloppyDriveRead> read_floppy_block(fs::RawDrive& drive, const FloppyDriveSettings& settings,
                                                        const fs::FloppyProgress& progress = {},
                                                        const std::atomic<bool>* cancel = nullptr);

/// Writes an image to a disk of a floppy drive of the system, one track at a time. With verify, each track is read
/// back and written again when it differs, up to settings.retries times. A sector that stays bad is in the report,
/// or, with stop_on_error, stops the write with io. It fails with invalid_argument when the image does not have the
/// size of the drive or of a floppy format. A cancel stops it with conflict.
[[nodiscard]] Result<fs::FloppyReport> write_floppy_block(fs::RawDrive& drive, const FloppyDriveSettings& settings,
                                                          std::span<const u8> image,
                                                          const fs::FloppyProgress& progress = {},
                                                          const std::atomic<bool>* cancel = nullptr);

/// Finds the format of the disk in the drive: it reads track 0 of side 0 at each density, reads the BIOS parameter
/// block of the boot sector, and looks up the size of the disk. Without a usable BIOS parameter block it takes the
/// two-sided format with the sectors of the track and the most cylinders. It fails with not_found when no density gives
/// sectors, and with unsupported when the size is not a known format.
[[nodiscard]] Result<const fs::FloppyFormat*> detect_floppy_format(fs::Greaseweazle& gw,
                                                                   const fs::FloppyDriveOptions& drive);

/// Finds an Amiga disk in the drive: it reads track 0 of side 0 and decodes Amiga sectors at double and high density.
/// It gives the Amiga geometry (see fs::amiga_track_geometry()), and fails with not_found when track 0 has no Amiga
/// sectors.
[[nodiscard]] Result<fs::FloppyTrackGeometry> detect_amiga_disk(fs::Greaseweazle& gw,
                                                                const fs::FloppyDriveOptions& drive);

/// Reads a whole disk: from the drive of settings.device (see read_floppy_block()), else from a Greaseweazle. With a
/// Greaseweazle and no format, it finds the format from the boot sector, else it looks for an Amiga disk and gives an
/// ADF image. A cancel stops it with conflict.
[[nodiscard]] Result<FloppyDriveRead> read_floppy_drive(const FloppyDriveSettings& settings,
                                                        const fs::FloppyProgress& progress = {},
                                                        const std::atomic<bool>* cancel = nullptr);

/// Writes an image to a disk: to the drive of settings.device (see write_floppy_block()), else through a Greaseweazle.
/// The format comes from the size of the image. Through a Greaseweazle, an image of 901120 or 1802240 bytes (an ADF
/// image) is written as an Amiga disk. It fails with invalid_argument for an
/// image that is not of a floppy format size. A cancel stops it with conflict.
[[nodiscard]] Result<fs::FloppyReport> write_floppy_drive(const FloppyDriveSettings& settings,
                                                          std::span<const u8> image,
                                                          const fs::FloppyProgress& progress = {},
                                                          const std::atomic<bool>* cancel = nullptr);

/// Gives one line for each bad sector of a report, for example "Cylinder 3, head 1, sector 7: bad data CRC".
[[nodiscard]] std::vector<std::string> describe_bad_sectors(const fs::FloppyReport& report);

}  // namespace dc::dub
