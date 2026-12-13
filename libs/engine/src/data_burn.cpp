// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "deckcast/dub/data_burn.hpp"

#include "deckcast/dub/time_format.hpp"

#include <deckcast/fs/block_source.hpp>
#include <deckcast/fs/iso9660.hpp>

#include <algorithm>
#include <cctype>
#include <fstream>
#include <system_error>

namespace dc::dub {

namespace {

/// Tells if cancel is set.
bool cancelled(const std::atomic<bool>* cancel) {
    return cancel != nullptr && cancel->load();
}

/// Gives the bytes of an open image file, in order, as the data source of the writer.
cd::DataSource file_stream(std::ifstream& in, const std::atomic<bool>* cancel) {
    return [&in, cancel](std::span<u8> out) -> Result<void> {
        if (cancelled(cancel)) {
            return fail(ErrorCode::conflict, "The burn was cancelled");
        }
        in.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(out.size()));
        if (in.gcount() != static_cast<std::streamsize>(out.size())) {
            return fail(ErrorCode::io, "Cannot read the image file");
        }
        return {};
    };
}

}  // namespace

/// Checks the size of the file and reads the ISO 9660 label.
Result<DataImage> read_data_image(const std::filesystem::path& file) {
    std::error_code ec;
    if (!std::filesystem::is_regular_file(file, ec)) {
        return fail(ErrorCode::not_found, "The image file " + file.string() + " does not exist");
    }
    const auto bytes = std::filesystem::file_size(file, ec);
    if (ec) {
        return fail(ErrorCode::io, "Cannot read the size of " + file.string());
    }
    if (bytes == 0 || bytes % cd::data_sector_bytes != 0) {
        return fail(ErrorCode::invalid_argument,
                    file.filename().string() + " is not a whole number of 2048-byte sectors");
    }
    DataImage image;
    image.file = file;
    image.sectors = static_cast<s64>(bytes / cd::data_sector_bytes);
    if (auto source = fs::FileSource::open(file, static_cast<u32>(cd::data_sector_bytes)); source.ok()) {
        if (fs::has_iso9660(*source.value())) {
            image.iso9660 = true;
            if (auto volume = fs::open_iso9660(*source.value()); volume.ok()) {
                image.label = volume.value().info().label;
            }
        }
    }
    return image;
}

/// Compares the extension with .iso and .udf.
bool is_data_image_name(const std::filesystem::path& file) {
    std::string extension = file.extension().string();
    std::transform(extension.begin(), extension.end(), extension.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return extension == ".iso" || extension == ".udf";
}

/// Writes the image to each disc.
Result<DataBurnResult> burn_data_image(cd::Drive& drive, const std::filesystem::path& file,
                                       const DataBurnSettings& settings, const std::function<void(f64)>& progress,
                                       const NextDisc& next_disc, const std::atomic<bool>* cancel) {
    if (settings.copies < 1 || settings.copies > 99) {
        return fail(ErrorCode::invalid_argument, "The number of copies must be from 1 to 99");
    }
    auto image = read_data_image(file);
    if (!image.ok()) {
        return image.error();
    }
    DataBurnResult result;
    result.image = std::move(image.value());
    cd::DataBurnOptions options;
    options.burn.write_kbps = settings.write_kbps;
    options.burn.test_write = settings.test_write;
    options.mode = settings.mode;
    options.keep_appendable = settings.keep_appendable;
    const f64 share = 1.0 / static_cast<f64>(settings.copies);
    for (int copy = 1; copy <= settings.copies; ++copy) {
        if (copy > 1) {
            (void)drive.eject(true);
            if (!next_disc || !next_disc(copy)) {
                result.stopped = true;
                return result;
            }
        }
        if (cancelled(cancel)) {
            return fail(ErrorCode::conflict, "The burn was cancelled");
        }
        std::ifstream in(result.image.file, std::ios::binary);
        if (!in) {
            return fail(ErrorCode::io, "Cannot read the image file " + result.image.file.string());
        }
        const f64 base = share * static_cast<f64>(copy - 1);
        auto written = cd::write_data_disc(drive, result.image.sectors, file_stream(in, cancel), options, [&](f64 p) {
            if (progress) {
                progress(base + share * p);
            }
            return !cancelled(cancel);
        });
        if (!written.ok()) {
            return written.error().code == ErrorCode::conflict && cancelled(cancel)
                       ? fail(ErrorCode::conflict, "The burn was cancelled")
                       : Result<DataBurnResult>(written.error());
        }
        result.discs.push_back(written.value());
        ++result.copies;
    }
    if (settings.eject_when_done) {
        (void)drive.eject(true);
    }
    if (progress) {
        progress(1.0);
    }
    return result;
}

/// Names the media, the size, the start and the state of the disc.
std::string describe_data_disc(const cd::DataBurnReport& disc, bool test_write) {
    std::string state;
    if (test_write) {
        state = "simulated";
    } else if (disc.model == cd::WriteModel::overwrite) {
        state = disc.formatted ? "formatted and written" : "written";
    } else {
        state = disc.appendable ? "appendable" : "closed";
    }
    return std::string(cd::profile_name(disc.profile)) + ": " +
           format_size(static_cast<u64>(disc.sectors) * cd::data_sector_bytes) + " at LBA " +
           std::to_string(disc.start) + ", " + state;
}

}  // namespace dc::dub
