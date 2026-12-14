// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Checksums of each track of a disc image, and the check of a dump against DAT files of the preservation
/// databases: Redump, TOSEC and No-Intro. A DAT file lists games (discs), and for each game its files with their
/// sizes and checksums. Dub reads the Logiqx XML form and the older clrmamepro text form. A track is hashed as a file
/// of a split BIN/CUE dump holds it: its raw 2352-byte sectors from its index 0 to its end. An ISO image is hashed as
/// the file itself.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/dub/checksums.hpp>
#include <deckcast/fs/disc_image.hpp>

#include <array>
#include <atomic>
#include <filesystem>
#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace dc::dub {

/// One file of a game in a DAT file. The checksums are lower-case hexadecimal digits, or empty.
struct DatRom {
    std::string name;    ///< The file name, for example "Game (Track 01).bin".
    u64 size{0};         ///< The bytes.
    std::string crc32;   ///< The CRC-32.
    std::string md5;     ///< The MD5.
    std::string sha1;    ///< The SHA-1.
    std::string sha256;  ///< The SHA-256, when the DAT has it.
};

/// One game of a DAT file: a disc, or a set of files.
struct DatGame {
    std::string name;          ///< The name of the game.
    std::string description;   ///< The description, often the same as the name.
    std::vector<DatRom> roms;  ///< The files.

    /// Gives the files that a dump must have: all files except the CUE sheet, GDI and CCD-type index files.
    [[nodiscard]] usize data_files() const noexcept;
};

/// A DAT file.
struct Dat {
    std::filesystem::path file;  ///< The file that it was read from.
    std::string name;            ///< The name in the header, for example "Sony - PlayStation".
    std::string description;     ///< The description in the header.
    std::vector<DatGame> games;  ///< The games.
};

/// Reads a DAT file from text: Logiqx XML (a "datafile" with "game" or "machine" elements and "rom" elements), or the
/// clrmamepro text form ("game ( name ... rom ( name ... size ... crc ... ) )"). It fails with parse for a text
/// that has neither form.
[[nodiscard]] Result<Dat> parse_dat(std::string_view text);

/// Reads a DAT file. It fails with not_found or io for a file that cannot be read, and as parse_dat().
[[nodiscard]] Result<Dat> read_dat(const std::filesystem::path& file);

/// Reads DAT files: each file, and each .dat and .xml file in each folder and its subfolders. It fails with the first
/// error. A folder without DAT files gives no DAT.
[[nodiscard]] Result<std::vector<Dat>> read_dats(const std::vector<std::filesystem::path>& paths);

/// The checksums that the check against DAT files needs: CRC-32, MD5, SHA-1 and SHA-256.
[[nodiscard]] ChecksumKinds dat_checksums() noexcept;

/// The checksums of one item: a track of a disc image, or a file.
struct ItemDigests {
    std::string label;                                   ///< "Track 01", or the file name.
    int track{0};                                        ///< The track number, or 0 for a file.
    fs::TrackMode mode{fs::TrackMode::mode1};            ///< The mode of a track.
    s32 first{0};                                        ///< The first sector of a track.
    u32 sectors{0};                                      ///< The sectors of a track.
    u64 bytes{0};                                        ///< The bytes that were hashed.
    std::array<std::string, kChecksumKinds.size()> hex;  ///< The digest of each kind in hexadecimal, or empty.

    /// Gives the digest of a kind, or an empty text.
    [[nodiscard]] const std::string& of(ChecksumKind kind) const noexcept { return hex[static_cast<usize>(kind)]; }
};

/// Calculates the checksums of each track of a disc image: the raw sectors from the index 0 of the track (not before
/// sector 0) to its end, as one file of a split BIN/CUE dump. The progress gives 0 to 1. It fails with the error of
/// the image, and with conflict when cancel becomes true.
[[nodiscard]] Result<std::vector<ItemDigests>> digest_tracks(fs::DiscImage& image, const ChecksumKinds& kinds,
                                                             const std::function<void(f64)>& progress = {},
                                                             const std::atomic<bool>* cancel = nullptr);

/// Where an item is in the DAT files.
struct DatMatch {
    usize dat{0};   ///< The index of the DAT.
    usize game{0};  ///< The index of the game in the DAT.
    usize rom{0};   ///< The index of the file in the game.
};

/// The files of DAT files, found by their checksums.
class DatIndex {
public:
    /// Indexes the files of the DATs by SHA-1, and by size and CRC-32 for the files without SHA-1.
    explicit DatIndex(std::vector<Dat> dats);

    /// Gives the DATs.
    [[nodiscard]] const std::vector<Dat>& dats() const noexcept { return dats_; }
    /// Gives the number of games of all DATs.
    [[nodiscard]] usize games() const noexcept;
    /// Gives the game of a match.
    [[nodiscard]] const DatGame& game(const DatMatch& m) const { return dats_[m.dat].games[m.game]; }
    /// Gives the file of a match.
    [[nodiscard]] const DatRom& rom(const DatMatch& m) const { return game(m).roms[m.rom]; }

    /// Gives the files with the size and the checksums of an item. Each checksum that both have must be the same, and
    /// SHA-1 or CRC-32 must be in both.
    [[nodiscard]] std::vector<DatMatch> find(const ItemDigests& item) const;

private:
    std::vector<Dat> dats_;
    std::multimap<std::string, DatMatch> by_sha1_;
    std::multimap<std::string, DatMatch> by_crc_;
};

/// The result of the check of a dump against DAT files.
struct DatVerdict {
    /// How well the dump matches.
    enum class Status {
        verified,  ///< Each item matches a file of one game, and the game has no other data file.
        partial,   ///< Some items match a game, but not all, or the game has more data files.
        unknown,   ///< No item matches.
    };

    Status status{Status::unknown};      ///< The result.
    std::string game;                    ///< The name of the game with the most matches, or empty.
    std::string dat;                     ///< The name of its DAT, or empty.
    usize matched{0};                    ///< The items that match a file of the game.
    usize expected{0};                   ///< The data files of the game.
    std::vector<std::string> item_roms;  ///< For each item, the name of its file in the game, or empty.
};

/// Gives the name of a status: "Verified", "Partial match" or "Not in the DAT files".
[[nodiscard]] const char* to_string(DatVerdict::Status status) noexcept;

/// Checks items against the DAT files: it takes the game that matches the most items.
[[nodiscard]] DatVerdict verify_items(const DatIndex& index, const std::vector<ItemDigests>& items);

/// The checksums and the check of a disc image.
struct DiscCheck {
    std::vector<ItemDigests> items;  ///< The tracks, or the file of an ISO image.
    DatVerdict verdict;              ///< The check against the DAT files (unknown without DAT files).
};

/// Calculates the checksums of a disc image (each track, or the file of an ISO image) with the kinds and the
/// checksums of dat_checksums(), and checks them against the DAT files. The progress gives 0 to 1. It fails with
/// the error of the image, and with conflict when cancel becomes true. The password opens an encrypted DMG.
[[nodiscard]] Result<DiscCheck> check_disc_image(const std::filesystem::path& image, const ChecksumKinds& kinds,
                                                 const DatIndex& index, const std::function<void(f64)>& progress = {},
                                                 const std::atomic<bool>* cancel = nullptr,
                                                 std::string_view password = {});

}  // namespace dc::dub
