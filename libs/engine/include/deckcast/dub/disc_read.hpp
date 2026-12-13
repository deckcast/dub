// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#pragma once

/// @file
/// Read mode: read a disc to an image file. A CD goes through the disc image rip (raw sectors, the sub-channel and
/// re-reads) and then, for a container other than BIN/CUE, through the image conversion. A DVD or a BD gives an ISO
/// file of its 2048-byte sectors. Software retries read a failed sector again; hardware retries set the read retry
/// count of the drive (mode page 01h). A sector that no read gives is zero in the image. A log file next to the image
/// names the unreadable sectors. Run the reads on a worker thread.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/cd/drive.hpp>
#include <deckcast/dub/album.hpp>
#include <deckcast/dub/disc.hpp>
#include <deckcast/dub/disc_image.hpp>
#include <deckcast/dub/image_convert.hpp>
#include <deckcast/dub/raw_reader.hpp>

#include <atomic>
#include <filesystem>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace dc::dub {

/// The bytes of one data sector of a DVD, a BD or a Mode 1 CD track.
inline constexpr usize kDataSectorSize = 2048;

/// Reads 2048-byte data sectors from a disc.
class DataSectorReader {
public:
    /// Releases the reader.
    virtual ~DataSectorReader() = default;

    /// Reads count sectors from lba into out (count * 2048 bytes). It fails with io for a read error.
    [[nodiscard]] virtual Result<void> read_data(s32 lba, u32 count, std::span<u8> out) = 0;
};

/// Reads data sectors from a drive with READ (10), in parts of 32 sectors.
class DriveDataReader final : public DataSectorReader {
public:
    /// Makes a reader for a drive. The drive must stay open while the reader is used.
    explicit DriveDataReader(cd::Drive& drive) : drive_(drive) {}

    /// Reads sectors with Drive::read_data().
    [[nodiscard]] Result<void> read_data(s32 lba, u32 count, std::span<u8> out) override;

private:
    cd::Drive& drive_;
};

/// The settings of a data read (DVD, BD or a data CD to an ISO file).
struct DataReadSettings {
    std::filesystem::path iso;  ///< The ISO file. The log gets the same name with ".log".
    u32 block_sectors{32};      ///< The sectors of each read. A failed block is read again one sector at a time.
    int max_reads{4};           ///< The most reads of a sector that fails (software retries + 1). At least 1.
    bool write_log{true};       ///< Write the log file next to the image.
    bool overwrite{false};      ///< Replace files that exist.
};

/// The result of a data read.
struct DataReadReport {
    std::filesystem::path iso;    ///< The ISO file.
    std::filesystem::path log;    ///< The log file, or empty.
    s32 sectors{0};               ///< The sectors in the image.
    std::vector<s32> unreadable;  ///< Sectors that no read gave. The image has zeros there.
    s64 retries{0};               ///< Sector reads after the first read of a failed block.

    /// Tells if each sector was read.
    [[nodiscard]] bool complete() const noexcept { return unreadable.empty(); }
};

/// Reads sectors 0 to sectors - 1 of a disc to an ISO file, and makes its folder. The file is written under a temporary
/// name and renamed at the end. The progress is 0 to 1. It fails with invalid_argument for no sectors, with conflict
/// when the file exists and overwrite is false or when cancel becomes true (the files are removed), and with io when it
/// cannot write. An unreadable sector does not stop the read: it is zero in the image and the report names it.
[[nodiscard]] Result<DataReadReport> read_data_image(DataSectorReader& reader, s32 sectors,
                                                     const DataReadSettings& settings,
                                                     const std::function<void(f64)>& progress = {},
                                                     const std::atomic<bool>* cancel = nullptr);

/// Gives the sectors of the disc in the drive with READ CAPACITY (10): the last LBA + 1.
[[nodiscard]] Result<s32> read_capacity(cd::Drive& drive);

/// Sets the read retry count of the drive (byte 3 of the Read/Write Error Recovery mode page, 01h) and gives the
/// count that the drive had. It fails with the refusal of the drive, and with parse when the drive does not give
/// the page.
[[nodiscard]] Result<u8> set_read_retries(cd::Drive& drive, u8 count);

/// Gives the bytes of the Read/Write Error Recovery page with a new read retry count. page starts at the page code.
/// It fails with parse for a page that is not page 01h or that is shorter than 4 bytes.
[[nodiscard]] Result<void> apply_read_retries(std::span<u8> page, u8 count);

/// One line of facts for a read log: a name and a value, for example "Sectors" and "1500".
struct ReadLogFact {
    std::string name;   ///< The name.
    std::string value;  ///< The value.
};

/// Gives the text of a read log: a title line, the facts, then the unreadable and the suspicious sectors (each with
/// its LBA and its MSF time), or a line that tells that all sectors were read. The text has LF line ends.
[[nodiscard]] std::string read_log_text(std::string_view title, const std::vector<ReadLogFact>& facts,
                                        const std::vector<s32>& unreadable, const std::vector<s32>& suspicious);

/// The settings of a CD read to a container.
struct CdReadSettings {
    std::filesystem::path output;              ///< The main output file, with the extension of the container.
    ImageOutput format{ImageOutput::bin_cue};  ///< The container.
    ImageSettings rip;                         ///< The rip settings. rip.bin is set from output.
    ChecksumKinds checksums;                   ///< The checksum files of the output.
    bool write_log{true};                      ///< Write the log file next to the image.
};

/// The result of a CD read.
struct CdReadReport {
    ImageReport rip;                                    ///< The rip.
    std::vector<std::filesystem::path> files;           ///< The output files, main file first.
    std::vector<std::filesystem::path> checksum_files;  ///< The checksum files.
    std::filesystem::path log;                          ///< The log file, or empty.
    std::vector<std::string> losses;                    ///< What the container does not keep of the disc, as sentences.
};

/// Reads a CD to a container. BIN/CUE is the rip itself; another container is converted from a rip in a temporary
/// folder next to the output, which is removed at the end. The progress gives the part ("Reading" or "Writing") and
/// 0 to 1 of all the work. It fails with the errors of rip_image() and convert_image().
[[nodiscard]] Result<CdReadReport> read_cd_image(RawSectorReader& reader, const DiscInfo& disc,
                                                 const AlbumMetadata& album, const CdReadSettings& settings,
                                                 const ImageConvertProgress& progress = {},
                                                 const std::atomic<bool>* cancel = nullptr);

}  // namespace dc::dub
