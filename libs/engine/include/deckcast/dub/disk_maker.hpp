// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// New disk images of other computers (roadmap milestone 5, step 8). A DiskMaker makes the images of one computer:
/// the Commodore Amiga (ADF), the Acorn BBC Micro and Archimedes (ADFS), the Commodore 64 (D64), the Apple II
/// (DOS 3.3 and ProDOS) and CP/M computers. It also makes the disks of the Akai, Ensoniq and Fairlight CMI samplers
/// from sounds: audio files, E-mu banks and the disk images of other samplers. Each maker turns the same list of files
/// into the structures of its file system with a core maker (deckcast/fs). The command line (floppy make) and Create ›
/// Floppy use the list of makers, so a new computer needs only a new DiskMaker.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/fs/volume.hpp>

#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace dc::dub {

/// One disk format of a computer.
struct DiskMakerFormat {
    std::string_view name;         ///< The short name, for example "880k-ffs".
    std::string_view description;  ///< The text for people, for example "880 KB double density, FFS".
    std::string_view extension;    ///< The usual extension of the image file, for example ".adf".
};

/// A file or folder for a new disk image.
struct DiskMakerFile {
    std::string path;      ///< The path in the image, with "/" between folders, for example "GAMES/ELITE".
    bool folder{false};    ///< True for a folder. A folder comes before its contents.
    std::vector<u8> data;  ///< The bytes of a file.
};

/// What to put on a new disk image.
struct DiskMakeRequest {
    std::string format;                ///< The short name of the format. Empty: the first format of the computer.
    std::string label;                 ///< The name of the disk. Empty: the default of the computer.
    std::vector<DiskMakerFile> files;  ///< The files and folders.
    fs::DateTime date;                 ///< The date of the disk and its files. Not set: now.
};

/// Makes the disk images of one computer. The derived classes give the formats and the conversion of the files.
class DiskMaker {
public:
    /// Lets derived classes be deleted through a pointer to the base.
    virtual ~DiskMaker() = default;

    /// Gives the short name of the computer, for example "amiga". The command line uses it.
    [[nodiscard]] virtual std::string_view system() const noexcept = 0;
    /// Gives the name of the computer for people, for example "Commodore Amiga".
    [[nodiscard]] virtual std::string_view title() const noexcept = 0;
    /// Gives the formats. The first one is the default.
    [[nodiscard]] virtual std::span<const DiskMakerFormat> formats() const noexcept = 0;
    /// Tells if the file system of the computer has folders.
    [[nodiscard]] virtual bool folders() const noexcept = 0;
    /// Gives a note about the names and types of the files, for the help text.
    [[nodiscard]] virtual std::string_view file_notes() const noexcept = 0;

    /// Finds a format by its short name (case is ignored), or gives nullptr.
    [[nodiscard]] const DiskMakerFormat* find_format(std::string_view name) const noexcept;
    /// Reads the sources of the computer into the files of a request. A maker of a computer takes files and folders
    /// (see gather_disk_files()). A maker of a sampler takes sounds: audio files, E-mu banks and disk images of
    /// samplers, and the sounds in folders. It gives each sound as an audio file.
    [[nodiscard]] virtual Result<std::vector<DiskMakerFile>> gather(
        std::span<const std::filesystem::path> sources) const;
    /// Makes the image of a request. notes gets a line for each change that a person must know, for example a sound
    /// that is cut; it can be nullptr. It fails with not_found for an unknown format, with invalid_argument for a
    /// folder on a computer without folders, and as the core maker fails for bad names and files that do not fit.
    [[nodiscard]] Result<std::vector<u8>> make(const DiskMakeRequest& request,
                                               std::vector<std::string>* notes = nullptr) const;

protected:
    /// Lets only derived classes make a maker.
    DiskMaker() = default;
    /// Lets derived classes copy the base.
    DiskMaker(const DiskMaker&) = default;
    /// Lets derived classes assign the base.
    DiskMaker& operator=(const DiskMaker&) = default;

    /// Makes the image of a request in a format of the computer. The date of the request is set. notes can be nullptr.
    [[nodiscard]] virtual Result<std::vector<u8>> make_format(const DiskMakerFormat& format,
                                                              const DiskMakeRequest& request,
                                                              std::vector<std::string>* notes) const = 0;
};

/// Gives the makers of all computers and samplers, in the order of the user interface.
[[nodiscard]] std::span<const DiskMaker* const> disk_makers() noexcept;

/// Finds a maker by its short name (case is ignored), or gives nullptr.
[[nodiscard]] const DiskMaker* find_disk_maker(std::string_view system) noexcept;

/// Reads files and folders of the computer into a list for a new image. A folder becomes a folder of the image with
/// all its contents when folders is true. When folders is false, a folder gives its files and fails with
/// invalid_argument when it has a folder in it. It fails with io when a file cannot be read.
[[nodiscard]] Result<std::vector<DiskMakerFile>> gather_disk_files(std::span<const std::filesystem::path> sources,
                                                                   bool folders);

/// Makes an image of a request and writes it to a file. It fails with conflict when the file exists and overwrite is
/// false, and with io when the file cannot be written. notes is as for DiskMaker::make().
[[nodiscard]] Result<void> make_disk_image_file(const DiskMaker& maker, const DiskMakeRequest& request,
                                                const std::filesystem::path& file, bool overwrite,
                                                std::vector<std::string>* notes = nullptr);

}  // namespace dc::dub
