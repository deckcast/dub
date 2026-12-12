// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "deckcast/dub/photo_cd_make.hpp"

#include "deckcast/dub/photo_cd_cdi.hpp"

#include <deckcast/fs/block_sink.hpp>
#include <deckcast/fs/cd_sector.hpp>
#include <deckcast/fs/iso_builder.hpp>
#include <deckcast/fs/photo_cd_writer.hpp>

// stb_image is compiled here with static functions, so that it does not clash with the copy in dc_ui.
#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#define STBI_NO_PSD
#define STBI_NO_HDR
#define STBI_NO_PIC
#define STBI_NO_PNM
#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#endif
#include <stb_image.h>
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <memory>
#include <system_error>
#include <utility>

namespace dc::dub {

namespace {

/// The largest picture that read_picture_file() decodes, in pixels.
constexpr u64 kMaxPicturePixels = 200'000'000;

/// Gives a copy of a text in lower case (ASCII only).
std::string lower(std::string text) {
    for (char& c : text) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return text;
}

/// Reads a whole file. It fails with not_found when the file does not open.
Result<std::vector<u8>> read_bytes(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        return fail(ErrorCode::not_found, "Cannot open " + file.string());
    }
    std::vector<u8> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (in.bad()) {
        return fail(ErrorCode::io, "Cannot read " + file.string());
    }
    return bytes;
}

/// Writes bytes to a file.
Result<void> write_bytes(const std::filesystem::path& file, std::span<const u8> bytes) {
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    if (!out) {
        return fail(ErrorCode::io, "Cannot write " + file.string());
    }
    return {};
}

/// Frees the pixels of stb_image when it goes out of scope.
struct StbPixels {
    unsigned char* data{nullptr};  ///< The pixels.
    /// Frees the pixels.
    ~StbPixels() { stbi_image_free(data); }
};

/// Removes a folder and its files when it goes out of scope.
struct RemoveFolder {
    std::filesystem::path folder;  ///< The folder.
    /// Removes the folder. An error is ignored.
    ~RemoveFolder() {
        std::error_code ec;
        std::filesystem::remove_all(folder, ec);
    }
};

/// Gives the current time in seconds from 1970-01-01 UTC.
s64 now_seconds() {
    return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch())
        .count();
}

}  // namespace

/// Compares the lower-case extension with the list of formats.
bool is_photo_cd_source(const std::filesystem::path& file) {
    static constexpr std::array<const char*, 8> kExtensions{".jpg", ".jpeg", ".png", ".bmp",
                                                            ".gif", ".tga",  ".pcd", ".jpe"};
    const std::string ext = lower(file.extension().string());
    return std::any_of(kExtensions.begin(), kExtensions.end(), [&](const char* e) { return ext == e; });
}

/// Lists the regular files of the folder and sorts them by name.
Result<std::vector<std::filesystem::path>> list_photo_cd_sources(const std::filesystem::path& folder) {
    std::error_code ec;
    std::filesystem::directory_iterator it(folder, ec);
    if (ec) {
        return fail(ErrorCode::not_found, "Cannot open the folder " + folder.string());
    }
    std::vector<std::filesystem::path> files;
    for (const auto& entry : it) {
        if (entry.is_regular_file(ec) && is_photo_cd_source(entry.path())) {
            files.push_back(entry.path());
        }
    }
    std::sort(files.begin(), files.end(),
              [](const auto& a, const auto& b) { return a.filename().string() < b.filename().string(); });
    return files;
}

/// Decodes with stb_image to RGBA, then puts each pixel on black with its alpha.
Result<fs::PcdRgb> read_picture_file(const std::filesystem::path& file) {
    auto bytes = read_bytes(file);
    if (!bytes.ok()) {
        return bytes.error();
    }
    const auto& data = bytes.value();
    if (data.empty() || data.size() > 0x7FFFFFFFU) {
        return fail(ErrorCode::parse, "The picture is empty or too large: " + file.string());
    }
    int w = 0;
    int h = 0;
    int channels = 0;
    const int size = static_cast<int>(data.size());
    if (stbi_info_from_memory(data.data(), size, &w, &h, &channels) == 0) {
        return fail(ErrorCode::parse, file.string() + " is not a picture that Dub can read: " + stbi_failure_reason());
    }
    if (w <= 0 || h <= 0 || static_cast<u64>(w) * static_cast<u64>(h) > kMaxPicturePixels) {
        return fail(ErrorCode::parse, "The picture is too large: " + file.string());
    }
    StbPixels pixels{stbi_load_from_memory(data.data(), size, &w, &h, &channels, 4)};
    if (pixels.data == nullptr) {
        return fail(ErrorCode::parse, file.string() + " does not decode: " + stbi_failure_reason());
    }
    fs::PcdRgb out{static_cast<u32>(w), static_cast<u32>(h), {}};
    const usize count = static_cast<usize>(w) * static_cast<usize>(h);
    out.rgb.resize(count * 3);
    for (usize i = 0; i < count; ++i) {
        const u32 a = pixels.data[4 * i + 3];
        for (usize c = 0; c < 3; ++c) {
            out.rgb[3 * i + c] = static_cast<u8>((pixels.data[4 * i + c] * a + 127) / 255);
        }
    }
    return out;
}

/// The CUE sheet of the vector disc: one FILE, one MODE2/2352 track, index 1 at 00:00:00.
std::string photo_cd_cue_text(const std::string& bin_name) {
    return "FILE \"" + bin_name + "\" BINARY\n  TRACK 01 MODE2/2352\n    INDEX 01 00:00:00\n";
}

/// Encodes or checks each picture into a temporary Image Pac, checks the disc size, then writes the
/// BIN file through a raw sector sink and the CUE sheet.
Result<PhotoCdMakeReport> make_photo_cd(const PhotoCdMakeSettings& settings,
                                        const std::function<void(int picture, f64 progress)>& progress,
                                        const std::atomic<bool>* cancel) {
    const usize n = settings.pictures.size();
    if (n == 0 || n > 9999) {
        return fail(ErrorCode::invalid_argument, "A Photo CD holds 1 to 9999 pictures");
    }
    if (settings.level != fs::PcdLevel::base && settings.level != fs::PcdLevel::four_base &&
        settings.level != fs::PcdLevel::sixteen_base) {
        return fail(ErrorCode::invalid_argument, "The level of a new Photo CD must be Base, 4Base or 16Base");
    }
    if (settings.output.empty() || settings.output.filename().empty()) {
        return fail(ErrorCode::invalid_argument, "The BIN file has no name");
    }
    PhotoCdMakeReport report;
    report.bin = settings.output;
    // The CUE sheet takes the letter case of the BIN extension: DISC.BIN and DISC.CUE, disc.bin and disc.cue.
    const std::string bin_ext = settings.output.extension().string();
    const bool upper_ext = bin_ext.size() > 1 && std::isupper(static_cast<unsigned char>(bin_ext[1])) != 0;
    report.cue = std::filesystem::path(settings.output).replace_extension(upper_ext ? ".CUE" : ".cue");
    std::error_code ec;
    for (const auto& file : {report.bin, report.cue}) {
        if (!settings.overwrite && std::filesystem::exists(file, ec)) {
            return fail(ErrorCode::conflict, "The file exists: " + file.string());
        }
    }
    const auto cancelled = [&] { return cancel != nullptr && cancel->load(); };
    const s64 created = settings.created.value_or(now_seconds());
    report.serial = settings.serial;
    if (report.serial.empty()) {
        std::array<char, 32> text{};
        std::snprintf(text.data(), text.size(), "DUB%09lld", static_cast<long long>(created % 1'000'000'000));
        report.serial = text.data();
    }

    // The Image Pacs, in a temporary folder next to the output.
    const std::filesystem::path parent = report.bin.parent_path().empty() ? "." : report.bin.parent_path();
    RemoveFolder temp{parent / (report.bin.filename().string() + ".pacs.tmp")};
    std::filesystem::remove_all(temp.folder, ec);
    std::filesystem::create_directories(temp.folder, ec);
    if (ec) {
        return fail(ErrorCode::io, "Cannot make the folder " + temp.folder.string());
    }
    std::vector<fs::PcdDiscImage> images;
    std::vector<fs::PcdCdiFile> cdi_files;
    u64 pac_sectors = 0;
    for (usize i = 0; i < n; ++i) {
        if (cancelled()) {
            return fail(ErrorCode::conflict, "The Photo CD was cancelled");
        }
        const std::filesystem::path& source = settings.pictures[i];
        std::filesystem::path pac_file;
        u64 size = 0;
        fs::PcdRgb upright;
        if (lower(source.extension().string()) == ".pcd") {
            auto bytes = read_bytes(source);
            if (!bytes.ok()) {
                return bytes.error();
            }
            auto info = fs::read_image_pac_info(bytes.value());
            if (!info.ok()) {
                return fail(info.error().code, source.string() + ": " + info.error().message);
            }
            size = bytes.value().size();
            if (size < fs::kPcdBasePacBytes || size % fs::kPcdSectorBytes != 0) {
                return fail(ErrorCode::parse, source.string() + " is not a whole Image Pac");
            }
            pac_file = source;
            if (settings.cdi_viewer) {
                auto planes = fs::decode_image_pac(bytes.value(), fs::PcdLevel::base);
                if (!planes.ok()) {
                    return fail(planes.error().code, source.string() + ": " + planes.error().message);
                }
                upright = fs::rotate_rgb(fs::pcd_to_rgb(planes.value(), settings.color), info.value().rotation);
            }
        } else {
            auto picture = read_picture_file(source);
            if (!picture.ok()) {
                return picture.error();
            }
            fs::ImagePacOptions options;
            options.scanned = created;
            options.modified = created;
            auto pac = fs::make_image_pac(picture.value(), options, settings.level, settings.color);
            if (!pac.ok()) {
                return fail(pac.error().code, source.string() + ": " + pac.error().message);
            }
            std::array<char, 32> name{};
            std::snprintf(name.data(), name.size(), "IMG%04u.PCD", static_cast<unsigned>(i + 1));
            pac_file = temp.folder / name.data();
            if (auto ok = write_bytes(pac_file, pac.value().bytes); !ok.ok()) {
                return ok.error();
            }
            size = pac.value().bytes.size();
            if (settings.cdi_viewer) {
                upright = std::move(picture.value());
            }
        }
        if (settings.cdi_viewer) {
            auto dyuv = photo_cd_cdi_picture(upright);
            if (!dyuv.ok()) {
                return fail(dyuv.error().code, source.string() + ": " + dyuv.error().message);
            }
            const std::string name = photo_cd_cdi_picture_name(i + 1);
            if (auto ok = write_bytes(temp.folder / name, dyuv.value()); !ok.ok()) {
                return ok.error();
            }
            cdi_files.push_back({name, dyuv.value().size(), fs::file_reader(temp.folder / name)});
        }
        pac_sectors += size / fs::kPcdSectorBytes;
        images.push_back({size, fs::file_reader(pac_file)});
        if (progress) {
            progress(static_cast<int>(i + 1), static_cast<f64>(i + 1) / static_cast<f64>(n + 1));
        }
    }
    // The file system and OVERVIEW.PCD need about 30 sectors and 18 for each picture. The CD-i
    // part needs the viewer and one DYUV file for each picture.
    const u64 cdi_sectors = settings.cdi_viewer ? 16 + n * ((kCdiPictureBytes + 2047) / 2048) : 0;
    if (pac_sectors + cdi_sectors + 18 * n + 64 > kPhotoCdMaxSectors) {
        return fail(ErrorCode::unsupported, "The pictures do not fit on an 80-minute CD");
    }
    // A cancel stops the image writer at its next read.
    for (auto& image : images) {
        image.read = [read = std::move(image.read), cancelled](u64 offset, std::span<u8> out) -> Result<void> {
            if (cancelled()) {
                return fail(ErrorCode::conflict, "The Photo CD was cancelled");
            }
            return read(offset, out);
        };
    }

    if (progress) {
        progress(0, static_cast<f64>(n) / static_cast<f64>(n + 1));
    }
    auto sink = fs::FileSink::create(report.bin, fs::kRawSectorBytes);
    if (!sink.ok()) {
        return sink.error();
    }
    fs::PhotoCdDiscOptions disc_options;
    disc_options.serial = report.serial;
    disc_options.created = created;
    if (settings.cdi_viewer) {
        auto module = photo_cd_viewer_module();
        if (!module.ok()) {
            return module.error();
        }
        const u64 module_size = module.value().size();
        cdi_files.push_back(
            {std::string(kPhotoCdViewerFile), module_size, fs::bytes_reader(std::move(module.value()))});
        std::vector<u8> index = photo_cd_cdi_index(static_cast<u16>(n), settings.cdi_hold_seconds);
        const u64 index_size = index.size();
        cdi_files.push_back({std::string(kPhotoCdIndexFile), index_size, fs::bytes_reader(std::move(index))});
        disc_options.application = std::string(kPhotoCdViewerPath);
        disc_options.cdi_files = std::move(cdi_files);
    }
    auto disc = fs::write_photo_cd_disc(images, disc_options, *sink.value());
    sink.value().reset();
    if (!disc.ok()) {
        std::filesystem::remove(report.bin, ec);
        return disc.error();
    }
    const std::string cue = photo_cd_cue_text(report.bin.filename().string());
    if (auto ok = write_bytes(report.cue, std::span<const u8>(reinterpret_cast<const u8*>(cue.data()), cue.size()));
        !ok.ok()) {
        return ok.error();
    }
    report.sectors = disc.value().sectors;
    report.pictures = static_cast<int>(n);
    report.cdi_viewer = settings.cdi_viewer;
    if (progress) {
        progress(0, 1.0);
    }
    return report;
}

}  // namespace dc::dub
