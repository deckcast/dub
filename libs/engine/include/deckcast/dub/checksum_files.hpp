// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Checksum files for files, groups of files and folders: make them, and check the files against them. The
/// "checksum" command, the Explore › Checksums page and the file manager menus use this module.
///
/// A checksum file has one line for each file. The name in a line is relative to the folder of the checksum file,
/// with "/" between folders. The module reads the formats of md5sum, sha*sum, b2sum, b3sum and xxhsum ("digest  name"
/// and "digest *name"), the BSD tag format ("SHA256 (name) = digest") and SFV ("name CRC").

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/dub/checksums.hpp>

#include <atomic>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace dc::dub {

/// One file to digest.
struct ChecksumInput {
    std::filesystem::path file;  ///< The file.
    std::string name;            ///< The name in the checksum file: relative to the base folder, with "/".
    u64 size{0};                 ///< The size in bytes.
};

/// The files to digest and the place of the checksum files.
struct ChecksumPlan {
    std::filesystem::path base;  ///< The folder of the checksum files. The names are relative to it.
    std::filesystem::path main;  ///< The checksum files are this path with an extension, for example "MAIN.sha256".
    std::vector<ChecksumInput> files;  ///< The files, in the order of the checksum files.

    /// Gives the sum of the sizes.
    [[nodiscard]] u64 total_bytes() const noexcept;
};

/// Tells if a file name is the name of a checksum file: an extension of checksum_extension(), or a name such as
/// "SHA256SUMS" or "MD5SUMS".
[[nodiscard]] bool is_checksum_file_name(const std::filesystem::path& file);

/// Finds the files to digest and the place of the checksum files.
///
/// - One file "F": the checksum files are "F.sha256" and so on, next to it.
/// - One folder "D": the checksum files are "D/D.sha256" and so on, in the folder. They have all the files of the
///   folder and of its subfolders.
/// - More than one item: the checksum files are "checksums.sha256" and so on, in the deepest folder that has all the
///   items. A folder adds all its files.
///
/// A folder does not add checksum files (see is_checksum_file_name()) or links. The files of a folder are in name
/// order. A non-empty output replaces "main": the names are then relative to the folder of output. It fails with
/// invalid_argument for no items, not_found for an item that does not exist, and invalid_argument when no files
/// remain.
[[nodiscard]] Result<ChecksumPlan> plan_checksums(const std::vector<std::filesystem::path>& items,
                                                  const std::filesystem::path& output = {});

/// The progress of a checksum job.
struct ChecksumProgress {
    usize file{0};   ///< The index of the file that is in progress.
    usize files{0};  ///< The number of files.
    u64 done{0};     ///< The bytes that are done, of all files.
    u64 total{0};    ///< The bytes of all files.
};

/// The result of make_checksums().
struct ChecksumRun {
    std::vector<FileDigests> digests;            ///< The digests of each file, in the order of the plan.
    std::vector<std::filesystem::path> written;  ///< The checksum files that were written.
};

/// Digests each file of a plan in one read, and writes a checksum file for each kind. It fails with conflict when
/// cancel becomes true, with not_found or io for a file that cannot be read, and with invalid_argument when kinds
/// is empty. No checksum file is written when a file fails.
[[nodiscard]] Result<ChecksumRun> make_checksums(const ChecksumPlan& plan, const ChecksumKinds& kinds,
                                                 const std::function<void(const ChecksumProgress&)>& progress = {},
                                                 const std::atomic<bool>* cancel = nullptr);

/// One line of a checksum file.
struct ChecksumEntry {
    ChecksumKind kind{ChecksumKind::sha256};  ///< The kind of the digest.
    std::string name;                         ///< The name of the file, as the line has it.
    std::string expected;                     ///< The digest in lower-case hexadecimal, without "XXH3_".
};

/// Finds the kind of a checksum file from its name: the extension (".md5", ".sfv", ...) or a name such as
/// "SHA256SUMS". Gives no value for another name.
[[nodiscard]] std::optional<ChecksumKind> checksum_kind_of_file(const std::filesystem::path& file);

/// Reads the lines of the text of a checksum file. The kind of a line comes from its BSD tag, else from the
/// fallback, else from the length of the digest (8: CRC-32, 32: MD5, 40: SHA-1, 64: SHA-256, 128: SHA-512). Empty
/// lines and comments (";" or "#") are skipped. It fails with invalid_argument for a line that it cannot read.
[[nodiscard]] Result<std::vector<ChecksumEntry>> parse_checksum_text(std::string_view text,
                                                                     std::optional<ChecksumKind> fallback);

/// Reads a checksum file with parse_checksum_text() and the kind of checksum_kind_of_file(). It fails with
/// not_found when the file cannot be read.
[[nodiscard]] Result<std::vector<ChecksumEntry>> read_checksum_file(const std::filesystem::path& file);

/// The result of one line.
enum class EntryStatus : u8 {
    ok,          ///< The digest is the same.
    mismatch,    ///< The digest is different.
    missing,     ///< The file does not exist.
    unreadable,  ///< The file cannot be read.
};

/// Gives the text of a status for the window and the command line: "OK", "FAILED", "MISSING" or "UNREADABLE".
[[nodiscard]] const char* entry_status_text(EntryStatus status) noexcept;

/// The result of one line of a checksum file.
struct CheckedEntry {
    ChecksumEntry entry;                       ///< The line.
    std::filesystem::path file;                ///< The file that the line names.
    EntryStatus status{EntryStatus::missing};  ///< The result.
    std::string actual;                        ///< The digest of the file, or empty.
};

/// The result of check_checksum_file().
struct ChecksumCheck {
    std::filesystem::path list;         ///< The checksum file.
    std::vector<CheckedEntry> entries;  ///< One result for each line.

    /// Gives the number of lines with a status.
    [[nodiscard]] usize count(EntryStatus status) const noexcept;
    /// Tells if all lines are ok.
    [[nodiscard]] bool all_ok() const noexcept { return count(EntryStatus::ok) == entries.size(); }
};

/// Reads a checksum file and digests each file that it names, relative to its folder. A file that more than one line
/// names is read one time. The total of the progress is the sum of the sizes of the files that exist. It fails with
/// conflict when cancel becomes true, and with the errors of read_checksum_file().
[[nodiscard]] Result<ChecksumCheck> check_checksum_file(
    const std::filesystem::path& list, const std::function<void(const ChecksumProgress&)>& progress = {},
    const std::atomic<bool>* cancel = nullptr);

}  // namespace dc::dub
