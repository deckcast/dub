// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// A data disc image (.iso or .udf) from files and folders. Dub collects the files with their
/// dates, and dc::fs::IsoBuilder in core writes ISO 9660, Joliet and UDF over the same file data.
/// Run the build on a worker thread.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/fs/iso9660.hpp>
#include <deckcast/fs/iso_builder.hpp>

#include <atomic>
#include <filesystem>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace dc::dub {

/// The file systems of a data image.
enum class FileSystems {
    iso9660,             ///< ISO 9660 alone.
    iso9660_joliet,      ///< ISO 9660 and Joliet.
    iso9660_joliet_udf,  ///< ISO 9660, Joliet and UDF.
    iso9660_udf,         ///< ISO 9660 and UDF: the default.
    udf,                 ///< UDF alone.
};

/// Gives the name of a set of file systems, as the command line takes it: "iso", "iso+joliet",
/// "iso+joliet+udf", "iso+udf" or "udf".
[[nodiscard]] std::string_view file_systems_name(FileSystems systems) noexcept;

/// Reads the name of a set of file systems. It fails with invalid_argument for another name.
[[nodiscard]] Result<FileSystems> parse_file_systems(std::string_view name);

/// Reads a UDF revision: "1.02", "1.50", "2.00", "2.01", "2.50" or "2.60". It fails with
/// invalid_argument for another text.
[[nodiscard]] Result<fs::UdfRevision> parse_udf_revision(std::string_view text);

/// The settings of a data image.
struct DataBuildSettings {
    /// The files and folders, in order. One folder alone gives its contents to the root folder of
    /// the image. Else each file and folder goes into the root folder with its name.
    std::vector<std::filesystem::path> sources;
    std::filesystem::path output;  ///< The image file. A folder that exists gets the file of the label and ".iso"
                                   ///< (".udf" for UDF alone).
    std::string label;             ///< The volume label. Empty: the name of the one folder, else
                                   ///< "DATA".
    std::string program{"DeckCast Dub"};            ///< The preparer and the application of the volume header.
    FileSystems systems{FileSystems::iso9660_udf};  ///< The file systems.
    fs::UdfRevision udf{fs::UdfRevision::r1_02};    ///< The UDF revision.
    s32 iso_level{1};                               ///< The ISO 9660 level: 1 (8.3 names), 2 or 3 (files of 4
                                                    ///< GiB and more).
    bool overwrite{false};                          ///< Replace the image file when it exists.
};

/// The result of a data image.
struct DataBuildReport {
    std::filesystem::path image;  ///< The image file.
    std::string label;            ///< The volume label.
    u64 sectors{0};               ///< The size of the image in 2048-byte sectors.
    u64 files{0};                 ///< The number of files.
    u64 folders{0};               ///< The number of folders, without the root.
    u64 bytes{0};                 ///< The bytes of file data.
};

/// Gives the date of a file or a folder on the disk in the local time zone, with the offset from
/// UTC. A date that does not read gives a date that is not set.
[[nodiscard]] fs::DateTime file_date(const std::filesystem::path& path);

/// Builds the image. progress gets the part of the file data done, from 0 to 1. A set cancel
/// stops the build with ErrorCode::conflict and removes the image file. It fails with
/// invalid_argument for settings that cannot be written, with not_found for a source that does not
/// exist, with conflict when the image exists and overwrite is false, and with io for a file that
/// does not read or write.
[[nodiscard]] Result<DataBuildReport> build_data_image(const DataBuildSettings& settings,
                                                       const std::function<void(f64)>& progress = {},
                                                       const std::atomic<bool>* cancel = nullptr);

}  // namespace dc::dub
