// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "deckcast/dub/photo_cd_copy.hpp"

#include <zlib.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <fstream>
#include <iterator>
#include <system_error>
#include <utility>

namespace dc::dub {

namespace {

/// The bytes of a raw CD sector.
constexpr u32 kRawSector = 2352;

/// Adds a 32-bit number, most significant byte first.
void put_be32(std::vector<u8>& out, u32 v) {
    out.push_back(static_cast<u8>(v >> 24U));
    out.push_back(static_cast<u8>(v >> 16U));
    out.push_back(static_cast<u8>(v >> 8U));
    out.push_back(static_cast<u8>(v));
}

/// Adds a 16-bit number, least significant byte first.
void put_le16(std::vector<u8>& out, u32 v) {
    out.push_back(static_cast<u8>(v));
    out.push_back(static_cast<u8>(v >> 8U));
}

/// Adds a 32-bit number, least significant byte first.
void put_le32(std::vector<u8>& out, u32 v) {
    put_le16(out, v & 0xFFFFU);
    put_le16(out, v >> 16U);
}

/// Adds one PNG chunk: the length, the type, the data and the CRC of the type and the data.
void put_chunk(std::vector<u8>& out, const char* type, std::span<const u8> data) {
    put_be32(out, static_cast<u32>(data.size()));
    const usize start = out.size();
    out.insert(out.end(), type, type + 4);
    out.insert(out.end(), data.begin(), data.end());
    const auto crc = crc32(0L, out.data() + start, static_cast<uInt>(out.size() - start));
    put_be32(out, static_cast<u32>(crc));
}

/// Writes bytes to a new file. It fails with conflict when the file exists and overwrite is false.
Result<void> write_file(const std::filesystem::path& file, std::span<const u8> bytes, bool overwrite) {
    std::error_code ec;
    if (!overwrite && std::filesystem::exists(file, ec)) {
        return fail(ErrorCode::conflict, "The file exists: " + file.string());
    }
    if (file.has_parent_path()) {
        std::filesystem::create_directories(file.parent_path(), ec);
    }
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    if (!out) {
        return fail(ErrorCode::io, "Cannot write " + file.string());
    }
    out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    if (!out) {
        return fail(ErrorCode::io, "Cannot write " + file.string());
    }
    return {};
}

/// Reads a whole file into memory.
Result<std::vector<u8>> read_file(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        return fail(ErrorCode::not_found, "Cannot open " + file.string());
    }
    std::vector<u8> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    return bytes;
}

/// Gives a copy of a text in upper case (ASCII only).
std::string upper(std::string text) {
    for (char& c : text) {
        c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    }
    return text;
}

/// The data file and the sector size of a CUE sheet.
struct CueData {
    std::filesystem::path file;  ///< The data file, next to the CUE sheet.
    u32 block{0};                ///< 2352 or 2048.
};

/// Reads the first FILE and the first TRACK of a CUE sheet. It fails with parse when there is no
/// file, and with unsupported for a track mode that is not MODE1/2352, MODE2/2352 or MODE1/2048.
Result<CueData> read_cue(const std::filesystem::path& cue) {
    std::ifstream in(cue);
    if (!in) {
        return fail(ErrorCode::not_found, "Cannot open " + cue.string());
    }
    CueData data;
    std::string line;
    while (std::getline(in, line)) {
        const auto first = line.find_first_not_of(" \t");
        if (first == std::string::npos) {
            continue;
        }
        const std::string word = upper(line.substr(first, line.find_first_of(" \t", first) - first));
        if (word == "FILE" && data.file.empty()) {
            const auto open = line.find('"');
            const auto close = open == std::string::npos ? open : line.find('"', open + 1);
            std::string name;
            if (close != std::string::npos) {
                name = line.substr(open + 1, close - open - 1);
            } else {
                const auto start = line.find_first_not_of(" \t", first + 4);
                name = line.substr(start, line.find_first_of(" \t", start) - start);
            }
            data.file = cue.parent_path() / std::filesystem::path(name);
        } else if (word == "TRACK" && data.block == 0) {
            const std::string mode = upper(line);
            if (mode.find("MODE1/2048") != std::string::npos) {
                data.block = 2048;
            } else if (mode.find("/2352") != std::string::npos && mode.find("AUDIO") == std::string::npos) {
                data.block = kRawSector;
            } else {
                return fail(ErrorCode::unsupported,
                            "The first track of the CUE sheet is not a data track with "
                            "2048-byte or 2352-byte sectors");
            }
        }
    }
    if (data.file.empty()) {
        return fail(ErrorCode::parse, "The CUE sheet has no FILE line");
    }
    if (data.block == 0) {
        data.block = kRawSector;
    }
    return data;
}

/// Tells if a file starts with the sync pattern of a raw CD sector.
bool starts_with_sync(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    std::array<char, 12> head{};
    in.read(head.data(), static_cast<std::streamsize>(head.size()));
    if (!in) {
        return false;
    }
    if (head[0] != 0 || head[11] != 0) {
        return false;
    }
    return std::all_of(head.begin() + 1, head.begin() + 11, [](char c) { return static_cast<u8>(c) == 0xFFU; });
}

}  // namespace

/// Gives "png" or "tiff".
const char* to_string(PictureFormat format) noexcept {
    return format == PictureFormat::tiff ? "tiff" : "png";
}

/// Filters each row with the PNG "Sub" filter, compresses the rows with zlib, and adds the chunks.
Result<std::vector<u8>> encode_png(const fs::PcdRgb& picture) {
    const usize stride = usize{picture.width} * 3;
    if (picture.width == 0 || picture.height == 0 || picture.rgb.size() != stride * picture.height) {
        return fail(ErrorCode::invalid_argument, "The picture has no pixels or the wrong size");
    }
    std::vector<u8> rows((stride + 1) * picture.height);
    for (u32 y = 0; y < picture.height; ++y) {
        const u8* src = picture.rgb.data() + usize{y} * stride;
        u8* dst = rows.data() + usize{y} * (stride + 1);
        dst[0] = 1;  // Sub: each byte less the same colour of the pixel on the left.
        for (usize i = 0; i < stride; ++i) {
            dst[i + 1] = static_cast<u8>(src[i] - (i >= 3 ? src[i - 3] : 0U));
        }
    }
    uLongf packed_size = compressBound(static_cast<uLong>(rows.size()));
    std::vector<u8> packed(packed_size);
    if (compress2(packed.data(), &packed_size, rows.data(), static_cast<uLong>(rows.size()), 6) != Z_OK) {
        return fail(ErrorCode::internal, "zlib did not compress the picture");
    }
    packed.resize(packed_size);

    std::vector<u8> out{0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
    std::vector<u8> header;
    put_be32(header, picture.width);
    put_be32(header, picture.height);
    header.insert(header.end(), {8, 2, 0, 0, 0});  // 8 bits, RGB, deflate, filter set 0, no interlace.
    put_chunk(out, "IHDR", header);
    // sRGB: the pixels use the sRGB colour space, with the perceptual intent.
    const std::array<u8, 1> intent{0};
    put_chunk(out, "sRGB", intent);
    put_chunk(out, "IDAT", packed);
    put_chunk(out, "IEND", {});
    return out;
}

/// Writes a little-endian TIFF: the header, the pixels as one strip, then the directory.
std::vector<u8> encode_tiff(const fs::PcdRgb& picture, u32 dpi) {
    const u32 pixel_bytes = picture.width * picture.height * 3;
    std::vector<u8> out{'I', 'I', 42, 0};
    const u32 data_at = 8;
    const u32 bits_at = data_at + pixel_bytes + (pixel_bytes & 1U);
    const u32 res_at = bits_at + 6;
    const u32 ifd_at = res_at + 16;
    put_le32(out, ifd_at);
    out.insert(out.end(), picture.rgb.begin(), picture.rgb.end());
    if ((pixel_bytes & 1U) != 0) {
        out.push_back(0);
    }
    put_le16(out, 8);
    put_le16(out, 8);
    put_le16(out, 8);
    put_le32(out, dpi == 0 ? 72 : dpi);
    put_le32(out, 1);
    put_le32(out, dpi == 0 ? 72 : dpi);
    put_le32(out, 1);

    struct Tag {
        u16 id;
        u16 type;
        u32 count;
        u32 value;
    };
    constexpr u16 kShort = 3;
    constexpr u16 kLong = 4;
    constexpr u16 kRational = 5;
    const std::array<Tag, 12> tags{{
        {256, kLong, 1, picture.width},   // ImageWidth
        {257, kLong, 1, picture.height},  // ImageLength
        {258, kShort, 3, bits_at},        // BitsPerSample: 8, 8, 8
        {259, kShort, 1, 1},              // Compression: none
        {262, kShort, 1, 2},              // PhotometricInterpretation: RGB
        {273, kLong, 1, data_at},         // StripOffsets
        {277, kShort, 1, 3},              // SamplesPerPixel
        {278, kLong, 1, picture.height},  // RowsPerStrip
        {279, kLong, 1, pixel_bytes},     // StripByteCounts
        {282, kRational, 1, res_at},      // XResolution
        {283, kRational, 1, res_at + 8},  // YResolution
        {296, kShort, 1, 2},              // ResolutionUnit: inch
    }};
    put_le16(out, static_cast<u32>(tags.size()));
    for (const Tag& tag : tags) {
        put_le16(out, tag.id);
        put_le16(out, tag.type);
        put_le32(out, tag.count);
        if (tag.type == kShort && tag.count == 1) {
            put_le16(out, tag.value);
            put_le16(out, 0);
        } else {
            put_le32(out, tag.value);
        }
    }
    put_le32(out, 0);
    return out;
}

/// Opens the file, finds its sector size, and opens the volume.
Result<std::unique_ptr<PhotoCdImage>> PhotoCdImage::open(const std::filesystem::path& image) {
    std::filesystem::path data = image;
    u32 block = 2048;
    if (upper(image.extension().string()) == ".CUE") {
        auto cue = read_cue(image);
        if (!cue.ok()) {
            return cue.error();
        }
        data = cue.value().file;
        block = cue.value().block;
    } else {
        std::error_code ec;
        const auto size = std::filesystem::file_size(image, ec);
        if (!ec && size % kRawSector == 0 && starts_with_sync(image)) {
            block = kRawSector;
        }
    }
    auto file = fs::FileSource::open(data, block);
    if (!file.ok()) {
        return file.error();
    }
    std::unique_ptr<PhotoCdImage> out(new PhotoCdImage());
    out->file_ = std::move(file).value();
    if (block == kRawSector) {
        out->raw_ = std::make_unique<fs::RawSectorSource>(*out->file_);
        out->source_ = out->raw_.get();
    } else {
        out->source_ = out->file_.get();
    }
    if (auto r = out->load(); !r.ok()) {
        return r.error();
    }
    return out;
}

/// Opens the volume on the source.
Result<std::unique_ptr<PhotoCdImage>> PhotoCdImage::open(fs::BlockSource& source) {
    std::unique_ptr<PhotoCdImage> out(new PhotoCdImage());
    out->source_ = &source;
    if (auto r = out->load(); !r.ok()) {
        return r.error();
    }
    return out;
}

/// Frees the volume before the sources.
PhotoCdImage::~PhotoCdImage() {
    volume_.reset();
}

/// Opens the volume, finds the files and reads the first sectors of each Image Pac.
Result<void> PhotoCdImage::load() {
    auto volume = fs::open_iso9660(*source_);
    if (!volume.ok()) {
        return volume.error();
    }
    volume_.emplace(std::move(volume).value());
    auto files = fs::find_photo_cd(*volume_);
    if (!files.ok()) {
        return files.error();
    }
    files_ = std::move(files).value();
    disc_.info = files_.info;
    std::vector<u8> head(3 * fs::kPcdSectorBytes);
    for (usize i = 0; i < files_.images.size(); ++i) {
        const fs::Entry& entry = files_.images[i];
        PhotoCdPicture picture;
        picture.number = static_cast<int>(i + 1);
        picture.name = entry.name;
        picture.bytes = entry.size;
        auto n = volume_->read(entry, 0, head);
        if (n.ok()) {
            if (auto info = fs::read_image_pac_info(std::span<const u8>(head).first(n.value())); info.ok()) {
                picture.info = info.value();
            }
        }
        disc_.pictures.push_back(std::move(picture));
    }
    return {};
}

/// Reads the whole file of the picture.
Result<std::vector<u8>> PhotoCdImage::read_pac(int number) {
    if (number < 1 || static_cast<usize>(number) > files_.images.size()) {
        return fail(ErrorCode::invalid_argument, "The disc has no picture " + std::to_string(number));
    }
    return fs::read_iso_file(*volume_, files_.images[static_cast<usize>(number - 1)]);
}

/// Uses OVERVIEW.PCD when it has the picture, else Base/16 of the Image Pac.
Result<fs::PcdRgb> PhotoCdImage::thumbnail(int number) {
    if (number < 1 || static_cast<usize>(number) > files_.images.size()) {
        return fail(ErrorCode::invalid_argument, "The disc has no picture " + std::to_string(number));
    }
    if (!overview_ && files_.overview) {
        auto bytes = fs::read_iso_file(*volume_, *files_.overview);
        overview_ = bytes.ok() ? std::move(bytes).value() : std::vector<u8>{};
    }
    const auto index = static_cast<usize>(number - 1);
    if (overview_ && !overview_->empty()) {
        auto header = fs::parse_overview_pcd(*overview_);
        auto planes = fs::overview_thumbnail(*overview_, index);
        if (header.ok() && planes.ok() && index < header.value().rotations.size()) {
            return fs::rotate_rgb(fs::pcd_to_rgb(planes.value()), header.value().rotations[index]);
        }
    }
    auto pac = read_pac(number);
    if (!pac.ok()) {
        return pac.error();
    }
    return decode_picture(pac.value(), fs::PcdLevel::base16, fs::PcdColor::kodak, true);
}

/// Changes the extension of the Image Pac name.
std::string picture_file_name(const PhotoCdPicture& picture, PictureFormat format) {
    std::filesystem::path name = picture.name.empty() ? "IMG" + std::to_string(picture.number) : picture.name;
    name.replace_extension(to_string(format));
    return name.string();
}

/// Lowers the level to the highest one of the pac, decodes, converts and turns the picture.
Result<fs::PcdRgb> decode_picture(std::span<const u8> pac, fs::PcdLevel level, fs::PcdColor color, bool upright,
                                  fs::PcdLevel* used, usize* bad_rows) {
    auto info = fs::read_image_pac_info(pac);
    if (!info.ok()) {
        return info.error();
    }
    const fs::PcdLevel actual = std::min(level, info.value().top);
    auto planes = fs::decode_image_pac(pac, actual);
    if (!planes.ok()) {
        return planes.error();
    }
    if (used != nullptr) {
        *used = actual;
    }
    if (bad_rows != nullptr) {
        *bad_rows = planes.value().bad_rows;
    }
    auto rgb = fs::pcd_to_rgb(planes.value(), color);
    return upright ? fs::rotate_rgb(rgb, info.value().rotation) : rgb;
}

namespace {

/// Encodes a picture in the format of the settings.
Result<std::vector<u8>> encode_picture(const fs::PcdRgb& rgb, PictureFormat format) {
    if (format == PictureFormat::tiff) {
        return encode_tiff(rgb);
    }
    return encode_png(rgb);
}

/// Decodes one Image Pac and writes its file.
Result<PhotoCdPictureResult> write_picture(std::span<const u8> pac, const std::filesystem::path& output,
                                           const PhotoCdCopySettings& settings) {
    PhotoCdPictureResult result;
    result.output = output;
    auto rgb = decode_picture(pac, settings.level, settings.color, settings.upright, &result.level, &result.bad_rows);
    if (!rgb.ok()) {
        return rgb.error();
    }
    result.width = rgb.value().width;
    result.height = rgb.value().height;
    auto bytes = encode_picture(rgb.value(), settings.format);
    if (!bytes.ok()) {
        return bytes.error();
    }
    if (auto w = write_file(output, bytes.value(), settings.overwrite); !w.ok()) {
        return w.error();
    }
    return result;
}

}  // namespace

/// Checks the numbers and the files first, then decodes and writes one picture at a time.
Result<PhotoCdCopyReport> copy_photo_cd(PhotoCdImage& image, const PhotoCdCopySettings& settings,
                                        const std::function<void(int, f64)>& progress,
                                        const std::atomic<bool>* cancel) {
    const auto& pictures = image.disc().pictures;
    std::vector<int> numbers = settings.pictures;
    if (numbers.empty()) {
        for (const auto& p : pictures) {
            numbers.push_back(p.number);
        }
    }
    for (int n : numbers) {
        if (n < 1 || static_cast<usize>(n) > pictures.size()) {
            return fail(ErrorCode::invalid_argument, "The disc has no picture " + std::to_string(n));
        }
        const auto out = settings.output_dir / picture_file_name(pictures[static_cast<usize>(n - 1)], settings.format);
        std::error_code ec;
        if (!settings.overwrite && std::filesystem::exists(out, ec)) {
            return fail(ErrorCode::conflict, "The file exists: " + out.string());
        }
    }
    PhotoCdCopyReport report;
    report.disc = image.disc();
    for (usize i = 0; i < numbers.size(); ++i) {
        if (cancel != nullptr && cancel->load()) {
            return fail(ErrorCode::conflict, "The copy was cancelled");
        }
        const int n = numbers[i];
        if (progress) {
            progress(n, static_cast<f64>(i) / static_cast<f64>(numbers.size()));
        }
        auto pac = image.read_pac(n);
        if (!pac.ok()) {
            return pac.error();
        }
        const auto out = settings.output_dir / picture_file_name(pictures[static_cast<usize>(n - 1)], settings.format);
        auto result = write_picture(pac.value(), out, settings);
        if (!result.ok()) {
            return result.error();
        }
        result.value().number = n;
        report.pictures.push_back(std::move(result).value());
    }
    if (progress && !numbers.empty()) {
        progress(numbers.back(), 1.0);
    }
    return report;
}

/// Opens the image and copies it.
Result<PhotoCdCopyReport> copy_photo_cd_file(const std::filesystem::path& image, const PhotoCdCopySettings& settings,
                                             const std::function<void(int, f64)>& progress,
                                             const std::atomic<bool>* cancel) {
    auto open = PhotoCdImage::open(image);
    if (!open.ok()) {
        return open.error();
    }
    return copy_photo_cd(*open.value(), settings, progress, cancel);
}

/// Reads the Image Pac file and writes the picture.
Result<PhotoCdPictureResult> convert_image_pac(const std::filesystem::path& pac_file,
                                               const std::filesystem::path& output,
                                               const PhotoCdCopySettings& settings) {
    std::error_code ec;
    if (!settings.overwrite && std::filesystem::exists(output, ec)) {
        return fail(ErrorCode::conflict, "The file exists: " + output.string());
    }
    auto pac = read_file(pac_file);
    if (!pac.ok()) {
        return pac.error();
    }
    auto result = write_picture(pac.value(), output, settings);
    if (result.ok()) {
        result.value().number = 1;
    }
    return result;
}

}  // namespace dc::dub
