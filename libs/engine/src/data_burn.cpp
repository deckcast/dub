// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include "deckcast/dub/data_burn.hpp"
#include "deckcast/dub/dvd_image.hpp"

#include "deckcast/dub/time_format.hpp"

#include <deckcast/cd/crc.hpp>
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
                image.dvd_layer_break =
                    static_cast<s32>(dvd_video_layer_break(volume.value(), static_cast<u64>(image.sectors)));
            }
        }
    }
    return image;
}

/// Closes the disc and lets the drive pick the write type: track at once with Mode 1 on a CD.
void apply_mp3_disc_preset(DataBurnSettings& settings) {
    settings.keep_appendable = false;
    settings.mode = cd::DataWriteMode::automatic;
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
    options.layer_break = settings.layer_break;
    const f64 share = 1.0 / static_cast<f64>(settings.copies);
    const bool verify = settings.verify && !settings.test_write;
    const f64 write_share = verify ? 0.5 * share : share;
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
        if (settings.layer_break == kBalancedLayerBreak) {
            // Half on each layer, only for a disc that takes a layer break.
            auto current = drive.current_profile();
            options.layer_break =
                current.ok() && cd::takes_layer_break(current.value())
                    ? (result.image.dvd_layer_break > 0 ? result.image.dvd_layer_break
                                                        : cd::balanced_layer_break(result.image.sectors))
                    : 0;
        }
        std::ifstream in(result.image.file, std::ios::binary);
        if (!in) {
            return fail(ErrorCode::io, "Cannot read the image file " + result.image.file.string());
        }
        const f64 base = share * static_cast<f64>(copy - 1);
        auto written = cd::write_data_disc(drive, result.image.sectors, file_stream(in, cancel), options, [&](f64 p) {
            if (progress) {
                progress(base + write_share * p);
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
        if (verify) {
            auto checked = verify_data_disc(
                drive, result.image.file, written.value().start, result.image.sectors,
                [&](f64 p) {
                    if (progress) {
                        progress(base + write_share + write_share * p);
                    }
                },
                cancel);
            if (!checked.ok()) {
                return checked.error();
            }
            result.verified.push_back(std::move(checked.value()));
        }
    }
    if (settings.eject_when_done) {
        (void)drive.eject(true);
    }
    if (progress) {
        progress(1.0);
    }
    return result;
}

/// Reads the sectors in blocks, again one at a time after a failed read, and compares them with the file.
Result<DataVerify> verify_data_disc(cd::Drive& drive, const std::filesystem::path& file, s32 start, s64 sectors,
                                    const std::function<void(f64)>& progress, const std::atomic<bool>* cancel) {
    constexpr s64 kBlock = cd::data_sectors_per_write;
    constexpr usize kMaxListed = 100;
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        return fail(ErrorCode::io, "Cannot read the image file " + file.string());
    }
    DataVerify verify;
    verify.sectors = sectors;
    cd::Md5 image_md5;
    cd::Md5 disc_md5;
    std::vector<u8> image(static_cast<usize>(kBlock) * cd::data_sector_bytes);
    std::vector<u8> disc(image.size());
    for (s64 done = 0; done < sectors;) {
        if (cancelled(cancel)) {
            return fail(ErrorCode::conflict, "The verification was cancelled");
        }
        if (progress) {
            progress(static_cast<f64>(done) / static_cast<f64>(sectors));
        }
        const s64 count = std::min(kBlock, sectors - done);
        const usize bytes = static_cast<usize>(count) * cd::data_sector_bytes;
        in.read(reinterpret_cast<char*>(image.data()), static_cast<std::streamsize>(bytes));
        if (in.gcount() != static_cast<std::streamsize>(bytes)) {
            return fail(ErrorCode::io, "Cannot read the image file " + file.string());
        }
        const s32 lba = start + static_cast<s32>(done);
        std::vector<bool> failed(static_cast<usize>(count), false);
        if (!drive.read_data(lba, static_cast<u16>(count), std::span<u8>(disc).first(bytes)).ok()) {
            // Read each sector of the block alone, to find the sectors that cannot be read.
            for (s64 i = 0; i < count; ++i) {
                auto one =
                    std::span<u8>(disc).subspan(static_cast<usize>(i) * cd::data_sector_bytes, cd::data_sector_bytes);
                if (!drive.read_data(lba + static_cast<s32>(i), 1, one).ok()) {
                    std::fill(one.begin(), one.end(), u8{0});
                    failed[static_cast<usize>(i)] = true;
                }
            }
        }
        for (s64 i = 0; i < count; ++i) {
            const auto at = static_cast<std::ptrdiff_t>(i) * static_cast<std::ptrdiff_t>(cd::data_sector_bytes);
            const auto size = static_cast<std::ptrdiff_t>(cd::data_sector_bytes);
            const bool bad = failed[static_cast<usize>(i)];
            if (bad || !std::equal(image.begin() + at, image.begin() + at + size, disc.begin() + at)) {
                ++verify.different_count;
                verify.unreadable += bad ? 1 : 0;
                if (verify.different.size() < kMaxListed) {
                    verify.different.push_back(lba + static_cast<s32>(i));
                }
            }
        }
        image_md5.update(std::span<const u8>(image).first(bytes));
        disc_md5.update(std::span<const u8>(disc).first(bytes));
        done += count;
    }
    verify.image_md5 = image_md5.finish_hex();
    verify.disc_md5 = disc_md5.finish_hex();
    if (progress) {
        progress(1.0);
    }
    return verify;
}

/// Says if the disc is the same, or how many sectors differ.
std::string describe_data_verify(const DataVerify& verify) {
    if (verify.ok()) {
        return "Verify: the disc is the same as the image (MD5 " + verify.disc_md5 + ")";
    }
    std::string line = "Verify: " + std::to_string(verify.different_count) + " of " + std::to_string(verify.sectors) +
                       " sectors are not the same";
    if (verify.unreadable > 0) {
        line += ", " + std::to_string(verify.unreadable) + " could not be read";
    }
    return line + ", first at LBA " + std::to_string(verify.different.front());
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
           std::to_string(disc.start) + ", " + state +
           (disc.layer_break > 0 ? ", layer break at sector " + std::to_string(disc.layer_break) : "");
}

}  // namespace dc::dub
