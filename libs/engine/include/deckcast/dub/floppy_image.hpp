// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Floppy image files (roadmap milestone 5, step 2). FloppyImage opens a FAT12 or FAT16 floppy image from an IMA,
/// IMG, VFD, FLP or DSK file (the sectors as they are) or from an IMZ file (a ZIP file with one image), or makes a
/// new image of a floppy format. It lists the folders, injects files and folders from the computer, extracts them,
/// deletes and renames them, makes folders, sets the label, and reads and writes the boot sector. save() writes the
/// image as a file of sectors or as an IMZ file. Core (deckcast/fs/fat_image.hpp and fat_reader.hpp) changes and
/// reads the FAT volume. The IMZ layout comes from the dub-re-wimg reference design: one ZIP entry with the name of
/// the image and the extension .IMA.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/fs/fat_image.hpp>
#include <deckcast/fs/flux_map.hpp>
#include <deckcast/fs/iso9660.hpp>

#include <filesystem>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace dc::dub {

/// The kinds of floppy image file.
enum class FloppyFileKind {
    sectors,   ///< The sectors as they are: .ima, .img, .vfd, .flp, .dsk, .st and other names.
    imz,       ///< A ZIP file with one image: .imz.
    msa,       ///< An Atari ST MSA file (Magic Shadow Archiver): .msa.
    kryoflux,  ///< A track file of a KryoFlux dump (trackCC.H.raw): the folder holds all tracks.
    scp,       ///< An SCP flux image: .scp.
    d88,       ///< A D88 image of the PC-98 and PC-88 emulators: .d88, .d77, .88d, .d98 or .98d.
    fdi,       ///< An FDI image of the Anex86 PC-98 emulator: .fdi.
};

/// Gives the kind of a floppy image file from its name (.imz is imz, .msa is msa, trackCC.H.raw is kryoflux, .scp is
/// scp, .d88 and its other extensions are d88, .fdi is fdi, other names are sectors).
[[nodiscard]] FloppyFileKind floppy_file_kind(const std::filesystem::path& file);

/// Tells if the extension is one of the floppy image extensions: .ima, .img, .vfd, .flp, .dsk, .st, .msa, .imz, .scp,
/// .fdi, .d88, .d77, .88d, .d98 or .98d (any case), or if the name is a KryoFlux track file (trackCC.H.raw).
[[nodiscard]] bool is_floppy_image_file(const std::filesystem::path& file);

/// A FAT12 or FAT16 floppy image in memory, with the changes that are not saved yet.
class FloppyImage {
public:
    /// Makes a new image of the floppy format with the name, for example "1.44 MB" (see fs::floppy_formats()). It
    /// fails with not_found for a name that is not in the format table.
    [[nodiscard]] static Result<FloppyImage> create(std::string_view format, const fs::FloppyOptions& options = {});
    /// Reads an image file. An IMZ file gives its largest entry (an IMZ file has one). It fails with io when
    /// the file cannot be read, with parse when it has no FAT volume and with unsupported for FAT32. A KryoFlux track
    /// file gives the sectors of all track files of its folder. An SCP file gives the sectors of its MFM tracks. A D88
    /// or FDI file gives its sectors; a FAT volume with sectors of 1024 bytes (the 1.2 MB PC-98 format) gives
    /// unsupported here, and Explore › Files reads it.
    [[nodiscard]] static Result<FloppyImage> open(const std::filesystem::path& file);
    /// Takes the sectors of a disk, for example from a floppy drive, as a changed image that will be saved to the
    /// file. It fails with parse when the sectors have no FAT volume.
    [[nodiscard]] static Result<FloppyImage> from_sectors(std::vector<u8> sectors, std::filesystem::path file);

    /// Writes the image to a file: an IMZ file for the .imz extension, an MSA file for the .msa extension (with the
    /// geometry of the boot sector), a KryoFlux dump in the folder of the file for a name trackCC.H.raw (MFM tracks
    /// of the format of the image size, written in place), an SCP file for .scp (two revolutions of MFM tracks of the
    /// format of the image size), a D88 or FDI file for those extensions (with the geometry of the boot sector), else
    /// the sectors. The file is written under a temporary name
    /// and renamed at the end. After the write, changed() is false and file() is the new file.
    [[nodiscard]] Result<void> save(const std::filesystem::path& file);

    /// Lists a folder of the image ("" or "/" is the root folder): folders first, then files, as fs::FatVolume does.
    [[nodiscard]] Result<std::vector<fs::Entry>> list(std::string_view folder) const;
    /// Copies a file, or a folder with all of its contents, from the computer into a folder of the image. The file
    /// dates come with the files. replace overwrites files with the same name. It stops at the first error; the
    /// files that were copied before the error stay in the image.
    [[nodiscard]] Result<void> inject(const std::filesystem::path& source, std::string_view folder,
                                      bool replace = false);
    /// Copies a file, or a folder with all of its contents, of the image into a folder of the computer. The file
    /// dates come with the files. It fails with conflict when a file is there already and overwrite is false.
    [[nodiscard]] Result<void> extract(std::string_view path, const std::filesystem::path& target,
                                       bool overwrite = false) const;
    /// Deletes a file, or a folder with all of its contents.
    [[nodiscard]] Result<void> remove(std::string_view path);
    /// Gives a new name to a file or a folder in its folder.
    [[nodiscard]] Result<void> rename(std::string_view path, std::string_view new_name);
    /// Makes a folder, and the missing folders of its path.
    [[nodiscard]] Result<void> make_folder(std::string_view path);
    /// Sets the volume label (up to 11 characters). An empty label removes it.
    [[nodiscard]] Result<void> set_label(std::string_view label);
    /// Puts the boot code of a 512-byte file in the boot sector and keeps the BIOS parameter block of the image.
    [[nodiscard]] Result<void> load_boot_sector(const std::filesystem::path& file);
    /// Writes the boot sector of the image (512 bytes) to a file.
    [[nodiscard]] Result<void> save_boot_sector(const std::filesystem::path& file) const;

    /// Gives the volume label, or an empty text.
    [[nodiscard]] std::string label() const;
    /// Gives the free bytes.
    [[nodiscard]] u64 free_bytes() const { return image_.free_bytes(); }
    /// Gives the size of the image in bytes.
    [[nodiscard]] u64 size() const noexcept { return image_.bytes().size(); }
    /// Gives the floppy format with the same size, or nullptr for another size (for example a hard disk image).
    [[nodiscard]] const fs::FloppyFormat* format() const noexcept { return fs::find_floppy_format(u64{size()}); }
    /// Tells if the volume is FAT12 (else FAT16).
    [[nodiscard]] bool fat12() const noexcept { return image_.fat12(); }
    /// Gives the bytes of the image.
    [[nodiscard]] const std::vector<u8>& bytes() const noexcept { return image_.bytes(); }
    /// Tells if the image has changes that are not saved.
    [[nodiscard]] bool changed() const noexcept { return changed_; }
    /// Gives the file that the image was opened from or saved to, or an empty path for a new image.
    [[nodiscard]] const std::filesystem::path& file() const noexcept { return file_; }
    /// Gives where each sector was found on each track side when the image was opened from a flux image (KryoFlux or
    /// SCP), else an empty map. The map shows the read; a later change of the image does not change it.
    [[nodiscard]] const fs::FluxMap& flux_map() const noexcept { return flux_; }
    /// Keeps the sector map of a flux read, for example of a Greaseweazle read of the disk of the image.
    void set_flux_map(fs::FluxMap map) { flux_ = std::move(map); }

private:
    /// Keeps the opened or new image.
    FloppyImage(fs::FatImage image, std::filesystem::path file, bool changed);
    /// Copies one file or folder of the computer into the folder of the image (the recursion of inject()).
    [[nodiscard]] Result<void> inject_one(const std::filesystem::path& source, const std::string& folder, bool replace);

    fs::FatImage image_;          ///< The FAT volume.
    fs::FluxMap flux_;            ///< The sector map of the flux read, or empty.
    std::filesystem::path file_;  ///< The file of the image, or empty.
    bool changed_{false};         ///< True when a change is not saved.
};

}  // namespace dc::dub
