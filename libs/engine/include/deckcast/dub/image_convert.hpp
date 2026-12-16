// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#pragma once

/// @file
/// Convert › Disc image: opens a disc image of each container that core reads (ISO, BIN/CUE, CloneCD, Alcohol,
/// Nero, Toast, CDR and DMG) and writes it as another container. It tells before the conversion what the output
/// container cannot keep, and it can write checksum files (CRC-16 to BLAKE3, see checksums.hpp) of the output files. A
/// conversion never changes the input files. Run it on a worker thread.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/dub/checksums.hpp>
#include <deckcast/fs/disc_image.hpp>

#include <array>
#include <atomic>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace dc::dub {

/// The containers that a conversion writes.
enum class ImageOutput {
    bin_cue,      ///< A BIN file of raw 2352-byte sectors and a CUE sheet.
    clonecd,      ///< CloneCD: CCD, IMG and SUB files.
    alcohol,      ///< Alcohol 120%: MDS and MDF files.
    nero,         ///< Nero: one NRG file.
    iso,          ///< An ISO file: the 2048-byte user data of the first data track.
    toast,        ///< A Roxio Toast file (.toast): as an ISO file.
    cdr,          ///< An Apple CD/DVD master (.cdr): as an ISO file.
    dmg,          ///< An Apple disk image with zlib chunks (UDZO): the user data of the first data track.
    dmg_raw,      ///< An Apple disk image without compression (UDRO).
    discjuggler,  ///< DiscJuggler: one CDI file (version 3.5) with all sessions and tracks.
    dmg_bzip2,    ///< An Apple disk image with bzip2 chunks (UDBZ).
    dmg_lzfse,    ///< An Apple disk image with LZFSE chunks (ULFO, macOS 10.11 and later).
    dmg_lzma,     ///< An Apple disk image with LZMA chunks (ULMO, macOS 10.15 and later).
    cso,          ///< A CISO file (.cso, version 1): deflate blocks of the user data of the first data track.
    zso,          ///< A ZISO file (.zso): LZ4 blocks of the user data.
    dax,          ///< A DAX file (.dax): zlib frames of the user data.
    gzip,         ///< A gzip file (.gz) of the user data.
    bzip2,        ///< A bzip2 file (.bz2) of the user data.
    zip,          ///< A ZIP archive (.zip) with an ISO file of the user data.
    vhd,          ///< A dynamic Virtual PC disk (.vhd) of the user data.
    vhdx,         ///< A dynamic Hyper-V disk (.vhdx) of the user data.
    vmdk,         ///< A sparse VMware disk (.vmdk) of the user data.
    vdi,          ///< A dynamic VirtualBox disk (.vdi) of the user data.
    qcow2,        ///< A QEMU disk (.qcow2, version 3) of the user data.
    isobuster,    ///< IsoBuster: an IBP file and an IBQ file with all sessions and tracks.
};

/// The containers, in the order of the format list of the page. The page keeps the index of its choice, so new
/// containers go at the end.
inline constexpr std::array<ImageOutput, 25> kImageOutputs{
    ImageOutput::bin_cue,  ImageOutput::clonecd,     ImageOutput::alcohol,   ImageOutput::nero,
    ImageOutput::iso,      ImageOutput::toast,       ImageOutput::cdr,       ImageOutput::dmg,
    ImageOutput::dmg_raw,  ImageOutput::discjuggler, ImageOutput::dmg_bzip2, ImageOutput::dmg_lzfse,
    ImageOutput::dmg_lzma, ImageOutput::cso,         ImageOutput::zso,       ImageOutput::dax,
    ImageOutput::gzip,     ImageOutput::bzip2,       ImageOutput::zip,       ImageOutput::vhd,
    ImageOutput::vhdx,     ImageOutput::vmdk,        ImageOutput::vdi,       ImageOutput::qcow2,
    ImageOutput::isobuster};

/// Gives the name of a container for the command line: "bin-cue", "ccd", "mds", "nrg", "iso", "toast", "cdr", "dmg"
/// or "dmg-raw".
[[nodiscard]] const char* image_output_key(ImageOutput output) noexcept;

/// Gives the name of a container for the window, for example "CloneCD (CCD, IMG, SUB)".
[[nodiscard]] const char* image_output_name(ImageOutput output) noexcept;

/// Gives the extension of the main output file, for example ".ccd". The output file that a user selects has it.
[[nodiscard]] const char* image_output_extension(ImageOutput output) noexcept;

/// Tells if the container holds only the 2048-byte user data of one data track (ISO, Toast, CDR, DMG, compressed ISO
/// and virtual disk containers).
[[nodiscard]] bool image_output_user_data_only(ImageOutput output) noexcept;

/// Tells if the container is a DMG file, which can be encrypted.
[[nodiscard]] bool image_output_is_dmg(ImageOutput output) noexcept;

/// Tells if this build can write a container. A DMG with bzip2, LZFSE or LZMA chunks needs its library.
[[nodiscard]] bool image_output_available(ImageOutput output) noexcept;

/// Reads a name of image_output_key(). It fails with invalid_argument for another name.
[[nodiscard]] Result<ImageOutput> parse_image_output(std::string_view key);

/// Gives the container of an output file from its extension, for example .cue, .ccd, .mds, .nrg, .ibp, .iso or .dmg.
/// Other extensions give no value.
[[nodiscard]] std::optional<ImageOutput> image_output_from_path(const std::filesystem::path& file);

/// The settings of a conversion.
struct ImageConvertSettings {
    std::filesystem::path input;   ///< The input image: any file that dc::fs::open_disc_image() opens.
    std::filesystem::path output;  ///< The main output file. The other files get the same name with their extension.
    ImageOutput format{ImageOutput::bin_cue};  ///< The output container.
    ChecksumKinds checksums;                   ///< The checksum files to write next to the output.
    bool overwrite{false};                     ///< Replace output files that exist.
    std::string password;         ///< The password of an encrypted input image (DMG). Empty for other images.
    std::string output_password;  ///< Not empty: encrypt a DMG output with this password (AES, PBKDF2 key).
    u32 output_key_bits{256};     ///< The AES key of an encrypted DMG output: 128 or 256 bits.
};

/// The facts of an input image and what an output container keeps of it.
struct ImageConvertPlan {
    fs::ImageFormat input_format{fs::ImageFormat::unknown};  ///< The container of the input.
    fs::DiscLayout layout;                                   ///< The sessions and tracks of the input.
    bool subchannel{false};                                  ///< The input has a sub-channel.
    std::vector<std::string> losses;  ///< What the output does not keep, as sentences. Empty: it keeps all.
    std::optional<usize> data_track;  ///< The track (an index into layout.tracks) that an ISO, Toast, CDR or DMG
                                      ///< output gets: the first data track.
};

/// Opens an input image and tells what a container keeps of it. The password opens an encrypted image. It fails
/// with the errors of dc::fs::open_disc_image() (invalid_argument for a missing or wrong password), and with
/// unsupported when the output needs a data track and the image has none.
[[nodiscard]] Result<ImageConvertPlan> plan_image_convert(const std::filesystem::path& input, ImageOutput format,
                                                          std::string_view password = {});

/// Gives the sentences of what a container does not keep of an image.
[[nodiscard]] std::vector<std::string> image_output_losses(const fs::DiscLayout& layout, bool subchannel,
                                                           ImageOutput format);

/// The result of a conversion.
struct ImageConvertReport {
    ImageConvertPlan plan;                     ///< The input and the losses.
    std::vector<std::filesystem::path> files;  ///< The output files, main file first.
    std::vector<FileDigests> digests;          ///< The digests of the output files, when checksums are selected.
    std::vector<std::filesystem::path> checksum_files;  ///< The checksum files.
};

/// The progress of a conversion: the part ("Writing" or "Checksums") and a fraction from 0 to 1 of all the work.
using ImageConvertProgress = std::function<void(std::string_view part, f64 fraction)>;

/// Converts an image. It fails with invalid_argument when the output is the input, with conflict when an output file
/// exists and overwrite is off or when cancel becomes true, and with the errors of the reader and the writer.
[[nodiscard]] Result<ImageConvertReport> convert_image(const ImageConvertSettings& settings,
                                                       const ImageConvertProgress& progress = {},
                                                       const std::atomic<bool>* cancel = nullptr);

/// Writes a disc image as a BIN file of raw 2352-byte sectors and a CUE sheet: one FILE, a TRACK for each track
/// with FLAGS, ISRC, INDEX 00 for a pregap, INDEX 01 and the other indexes, CATALOG, and "REM SESSION nn" when the
/// image has more than one session. The BIN file holds the pregap and the sectors of each track, one track after the
/// other; the gaps between sessions are not in it. The progress gives 0 to 1.
[[nodiscard]] Result<void> write_bin_cue(const std::filesystem::path& cue, fs::DiscImage& image,
                                         const std::function<void(f64)>& progress = {},
                                         const std::atomic<bool>* cancel = nullptr);

}  // namespace dc::dub
