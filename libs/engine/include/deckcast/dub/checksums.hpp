// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Checksum files of output files: CRC-16, CRC-32, CRC-64, MD5, SHA-1, SHA-256, SHA-512, SHA3-256, BLAKE2b and
/// BLAKE3, with the algorithms of core. One read of a file gives all the selected digests.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>

#include <array>
#include <atomic>
#include <filesystem>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace dc::dub {

/// The kinds of checksum.
enum class ChecksumKind : u8 {
    crc16,     ///< CRC-16/ARC, 4 hexadecimal digits, in a .crc16 file.
    crc32,     ///< CRC-32 (as zlib and PKZIP), in an SFV file (.sfv).
    crc64,     ///< CRC-64/XZ (as XZ and 7-Zip), 16 hexadecimal digits, in a .crc64 file.
    md5,       ///< MD5, in a .md5 file (md5sum).
    sha1,      ///< SHA-1, in a .sha1 file (sha1sum).
    sha256,    ///< SHA-256, in a .sha256 file (sha256sum).
    sha512,    ///< SHA-512, in a .sha512 file (sha512sum).
    sha3_256,  ///< SHA3-256, in a .sha3-256 file.
    blake2b,   ///< BLAKE2b-512, in a .b2 file (b2sum).
    blake3,    ///< BLAKE3 with 32 bytes, in a .b3 file (b3sum).
};

/// The kinds, in the order of the boxes of the window and of the checksum files.
inline constexpr std::array<ChecksumKind, 10> kChecksumKinds{
    ChecksumKind::crc16,  ChecksumKind::crc32,  ChecksumKind::crc64,    ChecksumKind::md5,     ChecksumKind::sha1,
    ChecksumKind::sha256, ChecksumKind::sha512, ChecksumKind::sha3_256, ChecksumKind::blake2b, ChecksumKind::blake3};

/// Gives the name of a kind for the command line: "crc16", "crc32", "crc64", "md5", "sha1", "sha256", "sha512",
/// "sha3-256", "blake2b" or "blake3".
[[nodiscard]] const char* checksum_key(ChecksumKind kind) noexcept;

/// Gives the name of a kind for the window, for example "SHA3-256".
[[nodiscard]] const char* checksum_name(ChecksumKind kind) noexcept;

/// Gives the extension of the checksum file of a kind, with the dot, for example ".sfv" or ".b3".
[[nodiscard]] const char* checksum_extension(ChecksumKind kind) noexcept;

/// Reads a name of checksum_key(). It fails with invalid_argument for another name.
[[nodiscard]] Result<ChecksumKind> parse_checksum(std::string_view key);

/// A set of checksum kinds.
struct ChecksumKinds {
    u32 mask{0};  ///< Bit n is the kind with the value n.

    /// Gives the set of all kinds.
    [[nodiscard]] static ChecksumKinds all() noexcept { return {(1U << kChecksumKinds.size()) - 1U}; }
    /// Tells if the set has a kind.
    [[nodiscard]] bool has(ChecksumKind kind) const noexcept { return (mask & (1U << static_cast<u32>(kind))) != 0; }
    /// Adds or removes a kind.
    void set(ChecksumKind kind, bool on = true) noexcept {
        mask = on ? (mask | (1U << static_cast<u32>(kind))) : (mask & ~(1U << static_cast<u32>(kind)));
    }
    /// Tells if the set has a kind.
    [[nodiscard]] bool any() const noexcept { return mask != 0; }
    /// Gives the set with one more kind.
    [[nodiscard]] ChecksumKinds with(ChecksumKind kind) const noexcept {
        ChecksumKinds k = *this;
        k.set(kind);
        return k;
    }
};

/// Reads a list of names of checksum_key() with commas, or "all". It fails with invalid_argument for another name.
[[nodiscard]] Result<ChecksumKinds> parse_checksum_list(std::string_view list);

/// The digests of one file.
struct FileDigests {
    std::filesystem::path file;                          ///< The file.
    std::array<std::string, kChecksumKinds.size()> hex;  ///< The digest of each kind in hexadecimal, or empty.

    /// Gives the digest of a kind, or an empty text.
    [[nodiscard]] const std::string& of(ChecksumKind kind) const noexcept { return hex[static_cast<usize>(kind)]; }
};

/// Calculates the selected digests of a file in one read, in parts. The progress gives the bytes that are done. It
/// fails with not_found or io for a file that cannot be read, and with conflict when cancel becomes true.
[[nodiscard]] Result<FileDigests> digest_file(const std::filesystem::path& file, const ChecksumKinds& kinds,
                                              const std::function<void(u64)>& progress = {},
                                              const std::atomic<bool>* cancel = nullptr);

/// Gives the text of a checksum file. An SFV file has a comment line, then "name CRC" with 8 upper-case digits for
/// each file. The other files have "digest  name" for each file, as md5sum, sha256sum, b2sum and b3sum write them.
[[nodiscard]] std::string checksum_file_text(ChecksumKind kind, const std::vector<FileDigests>& digests);

/// Writes a checksum file for each selected kind next to a main file: "MAIN.md5", "MAIN.sfv" and so on. Gives the
/// files that it wrote.
[[nodiscard]] Result<std::vector<std::filesystem::path>> write_checksum_files(const std::filesystem::path& main,
                                                                              const ChecksumKinds& kinds,
                                                                              const std::vector<FileDigests>& digests);

}  // namespace dc::dub
