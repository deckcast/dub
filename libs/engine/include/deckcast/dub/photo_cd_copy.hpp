// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#pragma once

/// @file
/// Copy of a Photo CD: the pictures of a disc image (BIN/CUE or ISO) or a single Image Pac to PNG
/// or TIFF files at a resolution that the user selects. The reader is dc::fs::decode_image_pac() in
/// core. Run the copy on a worker thread.

#include <deckcast/base/result.hpp>
#include <deckcast/base/types.hpp>
#include <deckcast/fs/block_source.hpp>
#include <deckcast/fs/photo_cd.hpp>

#include <atomic>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace dc::dub {

/// The format of the picture files.
enum class PictureFormat {
    png,   ///< PNG, 8 bits for each colour, compressed without loss.
    tiff,  ///< Baseline TIFF, 8 bits for each colour, not compressed.
};

/// Gives the name of a picture format: "png" or "tiff". It is also the file extension.
[[nodiscard]] const char* to_string(PictureFormat format) noexcept;

/// Encodes an RGB picture as a PNG file in memory.
[[nodiscard]] Result<std::vector<u8>> encode_png(const fs::PcdRgb& picture);

/// Encodes an RGB picture as a baseline TIFF file in memory, with the resolution in dots per inch
/// (0 writes no resolution).
[[nodiscard]] std::vector<u8> encode_tiff(const fs::PcdRgb& picture, u32 dpi = 0);

/// One picture of a Photo CD.
struct PhotoCdPicture {
    int number{0};          ///< The picture number, from 1, in the order of PHOTO_CD/IMAGES.
    std::string name;       ///< The file name, for example "IMG0001.PCD".
    u64 bytes{0};           ///< The size of the Image Pac.
    fs::ImagePacInfo info;  ///< The facts of the Image Pac.
};

/// The facts of a Photo CD.
struct PhotoCdDisc {
    std::optional<fs::PcdDiscInfo> info;   ///< INFO.PCD, when it can be read.
    std::vector<PhotoCdPicture> pictures;  ///< The pictures, in order.
};

/// An open Photo CD image: the source and the ISO 9660 volume. The source must live as long as the
/// volume, so this object holds both.
class PhotoCdImage {
public:
    /// Opens a disc image: a CUE sheet (its first file), a raw BIN file with 2352-byte sectors, or
    /// an ISO file with 2048-byte sectors. It fails with not_found or io when the file does not
    /// open, with parse when the image has no ISO 9660 volume, and with not_found when the volume
    /// has no PHOTO_CD/IMAGES folder.
    [[nodiscard]] static Result<std::unique_ptr<PhotoCdImage>> open(const std::filesystem::path& image);

    /// Opens a Photo CD on a source of 2048-byte blocks. The source must live longer than the image.
    [[nodiscard]] static Result<std::unique_ptr<PhotoCdImage>> open(fs::BlockSource& source);

    /// Frees the image.
    ~PhotoCdImage();
    PhotoCdImage(const PhotoCdImage&) = delete;
    PhotoCdImage& operator=(const PhotoCdImage&) = delete;

    /// Gives the facts of the disc.
    [[nodiscard]] const PhotoCdDisc& disc() const noexcept { return disc_; }

    /// Reads the Image Pac of a picture (number from 1).
    [[nodiscard]] Result<std::vector<u8>> read_pac(int number);

    /// Gives the thumbnail of a picture at Base/16 (192 x 128), upright, from OVERVIEW.PCD. When the
    /// disc has no OVERVIEW.PCD, it decodes Base/16 of the Image Pac.
    [[nodiscard]] Result<fs::PcdRgb> thumbnail(int number);

private:
    /// Makes an image from its parts.
    PhotoCdImage() = default;

    /// Reads the facts of the disc and of each picture.
    Result<void> load();

    std::unique_ptr<fs::BlockSource> file_;    ///< The file, when the image opened a file.
    std::unique_ptr<fs::BlockSource> raw_;     ///< The raw sector adapter, for a BIN file.
    fs::BlockSource* source_{nullptr};         ///< The 2048-byte source.
    std::optional<fs::IsoVolume> volume_;      ///< The ISO 9660 volume.
    fs::PhotoCd files_;                        ///< The Photo CD files.
    std::optional<std::vector<u8>> overview_;  ///< OVERVIEW.PCD, after the first thumbnail.
    PhotoCdDisc disc_;                         ///< The facts.
};

/// The settings of a Photo CD copy.
struct PhotoCdCopySettings {
    std::filesystem::path output_dir;          ///< The folder of the picture files.
    fs::PcdLevel level{fs::PcdLevel::base};    ///< The resolution. A picture without it uses its highest level.
    PictureFormat format{PictureFormat::png};  ///< The file format.
    fs::PcdColor color{fs::PcdColor::kodak};   ///< The colour conversion.
    bool upright{true};                        ///< Turn each picture with its rotation code.
    std::vector<int> pictures;                 ///< The picture numbers to copy. Empty copies all.
    bool overwrite{false};                     ///< Replace files that exist.
};

/// The result of one picture.
struct PhotoCdPictureResult {
    int number{0};                           ///< The picture number.
    std::filesystem::path output;            ///< The picture file.
    fs::PcdLevel level{fs::PcdLevel::base};  ///< The level that was decoded.
    u32 width{0};                            ///< The width of the file, after the rotation.
    u32 height{0};                           ///< The height of the file, after the rotation.
    usize bad_rows{0};                       ///< Coded rows that did not decode. They keep the lower level.
};

/// The result of a Photo CD copy.
struct PhotoCdCopyReport {
    PhotoCdDisc disc;                            ///< The facts of the disc.
    std::vector<PhotoCdPictureResult> pictures;  ///< The copied pictures, in order.
};

/// Gives the file name of a picture: the name of its Image Pac with the extension of the format,
/// for example "IMG0001.png".
[[nodiscard]] std::string picture_file_name(const PhotoCdPicture& picture, PictureFormat format);

/// Encodes a picture as the bytes of a PNG or TIFF file.
[[nodiscard]] Result<std::vector<u8>> encode_picture(const fs::PcdRgb& rgb, PictureFormat format);

/// Decodes one Image Pac to RGB at a level (or its highest level, when the level is higher), and
/// turns it upright when upright is true. The level that was decoded goes to used when it is not null.
[[nodiscard]] Result<fs::PcdRgb> decode_picture(std::span<const u8> pac, fs::PcdLevel level, fs::PcdColor color,
                                                bool upright, fs::PcdLevel* used = nullptr, usize* bad_rows = nullptr);

/// Copies the pictures of a Photo CD to files, one picture at a time. It fails with invalid_argument
/// for a picture number that is not on the disc, with conflict when a file exists (unless overwrite
/// is set) or when cancel becomes true, and with the error of the decoder when an Image Pac does not
/// decode. The progress gives the picture number and 0 to 1 for the whole copy.
[[nodiscard]] Result<PhotoCdCopyReport> copy_photo_cd(
    PhotoCdImage& image, const PhotoCdCopySettings& settings,
    const std::function<void(int picture, f64 progress)>& progress = {}, const std::atomic<bool>* cancel = nullptr);

/// Opens a disc image file with PhotoCdImage::open() and copies it with copy_photo_cd().
[[nodiscard]] Result<PhotoCdCopyReport> copy_photo_cd_file(
    const std::filesystem::path& image, const PhotoCdCopySettings& settings,
    const std::function<void(int picture, f64 progress)>& progress = {}, const std::atomic<bool>* cancel = nullptr);

/// Converts one Image Pac file (IMGnnnn.PCD) to a picture file. It fails like decode_picture(), and
/// with conflict when the output exists (unless overwrite is set).
[[nodiscard]] Result<PhotoCdPictureResult> convert_image_pac(const std::filesystem::path& pac_file,
                                                             const std::filesystem::path& output,
                                                             const PhotoCdCopySettings& settings);

}  // namespace dc::dub
