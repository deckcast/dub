// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Forensic images: EnCase images of sectors (E01, Ex01) and of files (L01, Lx01). make_forensic_image() writes a
/// disc image or a folder as a forensic image. verify_forensic_image() reads a forensic image again and compares it
/// with the MD5 and SHA-1 digests that the image keeps. The image browser (image_browse.hpp) opens the files of these
/// images. Core (deckcast/fs/ewf.hpp) reads and writes the format; this file selects the core function and gives one
/// report for the window and the command line.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/fs/ewf.hpp>

#include <atomic>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace dc::dub {

/// The kinds of forensic image that make_forensic_image() writes.
enum class ForensicFormat {
    e01,   ///< An EWF version 1 image of sectors (EnCase 6 layout): .E01, .E02, ...
    ex01,  ///< An EWF version 2 image of sectors (EnCase 7): .Ex01, .Ex02, ...
    l01,   ///< Logical evidence of files and folders (EWF version 1): .L01, .L02, ...
};

/// Gives the name of a format, for example "E01".
[[nodiscard]] const char* to_string(ForensicFormat format) noexcept;

/// Gives the format of a name such as "e01", "Ex01" or "l01" (case is ignored), or nothing.
[[nodiscard]] std::optional<ForensicFormat> forensic_format_from_name(std::string_view name) noexcept;

/// Gives the format that the extension of a path selects (.E01, .Ex01, .L01; case is ignored), or nothing.
[[nodiscard]] std::optional<ForensicFormat> forensic_format_of(const std::filesystem::path& path);

/// Tells if a file is the first segment of a forensic image: its signature is an EWF signature.
[[nodiscard]] bool is_forensic_image(const std::filesystem::path& file);

/// The options of make_forensic_image().
struct ForensicMakeOptions {
    ForensicFormat format{ForensicFormat::e01};                ///< The kind of image to write.
    fs::EwfCompression compression{fs::EwfCompression::fast};  ///< The compression of the chunks.
    u64 segment_bytes{1500ULL << 20U};                         ///< The largest segment file (at least 1 MiB).
    fs::EwfCase info;                                          ///< The case facts. Empty dates become the time now.
};

/// The result of make_forensic_image().
struct ForensicMakeReport {
    ForensicFormat format{ForensicFormat::e01};  ///< The kind of image written.
    std::vector<std::filesystem::path> files;    ///< The segment files, in order.
    u64 media_bytes{0};                          ///< The bytes of the media data.
    u64 entries{0};                              ///< L01: the files and folders written.
    std::string md5;                             ///< The MD5 digest of the media data (hexadecimal).
    std::string sha1;                            ///< The SHA-1 digest of the media data (hexadecimal).
};

/// Writes a forensic image. For E01 and Ex01, source is a disc image that core opens (ISO, BIN/CUE, CloneCD and
/// the others); the image gets the user data of its first data track. For L01, source is a folder or one file. The
/// extension of output is replaced by the extension of the format. The progress gives 0 to 1. It fails with
/// invalid_argument when the source does not agree with the format, with not_found for a missing source, with io,
/// and with conflict when cancel becomes true.
[[nodiscard]] Result<ForensicMakeReport> make_forensic_image(const std::filesystem::path& source,
                                                             const std::filesystem::path& output,
                                                             const ForensicMakeOptions& options = {},
                                                             const std::function<void(f64)>& progress = {},
                                                             const std::atomic<bool>* cancel = nullptr);

/// The result of verify_forensic_image().
struct ForensicVerifyReport {
    fs::EwfInfo info;                   ///< The facts of the image.
    u64 chunks{0};                      ///< The chunks read.
    u64 bad_chunks{0};                  ///< The chunks with a bad checksum or bad compressed data.
    u64 first_bad_chunk{0};             ///< The first bad chunk, when bad_chunks is not 0.
    std::string md5;                    ///< The MD5 digest of the media data that the check calculated.
    std::string sha1;                   ///< The SHA-1 digest of the media data that the check calculated.
    std::optional<bool> md5_match;      ///< The MD5 digest agrees with the stored one. Empty when none is stored.
    std::optional<bool> sha1_match;     ///< The SHA-1 digest agrees with the stored one. Empty when none is stored.
    u64 files{0};                       ///< L01: the files read.
    u64 files_checked{0};               ///< L01: the files with a stored MD5 digest that was compared.
    std::vector<std::string> mismatch;  ///< L01: the paths whose data does not agree with the stored digest.
    std::vector<std::string> failed;    ///< L01: the paths that could not be read, with the reason.

    /// Tells if the image is good: no bad chunk, and each stored digest agrees.
    [[nodiscard]] bool ok() const noexcept {
        return bad_chunks == 0 && md5_match.value_or(true) && sha1_match.value_or(true) && mismatch.empty() &&
               failed.empty();
    }
    /// Tells if the image keeps a digest of the media data that the check compared.
    [[nodiscard]] bool has_stored_digest() const noexcept { return md5_match.has_value() || sha1_match.has_value(); }
};

/// Reads all chunks of a forensic image from its first segment file, checks each chunk checksum, and compares the
/// MD5 and SHA-1 digests of the media data with the stored digests. For logical evidence it also compares the data
/// of each file with its stored MD5 digest. The progress gives 0 to 1. It fails with the errors of core (parse for a
/// damaged image, not_found for a missing segment file) and with conflict when cancel becomes true.
[[nodiscard]] Result<ForensicVerifyReport> verify_forensic_image(const std::filesystem::path& first,
                                                                 const std::function<void(f64)>& progress = {},
                                                                 const std::atomic<bool>* cancel = nullptr);

}  // namespace dc::dub
