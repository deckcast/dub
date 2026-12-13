// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include "deckcast/dub/usb_write.hpp"

#include "deckcast/dub/time_format.hpp"

#include <deckcast/cd/crc.hpp>

#include <algorithm>
#include <fstream>
#include <memory>
#include <system_error>

namespace dc::dub {

namespace {

/// The bytes of one part of the write and of the verification: 4 MiB.
constexpr u64 part_bytes = 4ULL << 20U;

/// Tells if the flag asks to stop.
bool stopped(const std::atomic<bool>* cancel) {
    return cancel != nullptr && cancel->load();
}

/// Rounds a number of bytes up to whole sectors.
u64 round_up(u64 bytes, u32 sector) {
    return (bytes + sector - 1) / sector * sector;
}

/// Reads one part of the image file at an offset into the buffer (bytes after the end of the file are zeros).
Result<void> read_part(std::ifstream& in, u64 offset, u64 file_bytes, std::span<u8> out) {
    std::fill(out.begin(), out.end(), u8{0});
    const u64 count = std::min<u64>(out.size(), file_bytes > offset ? file_bytes - offset : 0);
    in.clear();
    in.seekg(static_cast<std::streamoff>(offset));
    in.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(count));
    if (static_cast<u64>(in.gcount()) != count) {
        return fail(ErrorCode::io, "Cannot read the image file");
    }
    return {};
}

}  // namespace

/// Tells if each drive is good.
bool UsbWriteResult::ok() const noexcept {
    return !drives.empty() && std::all_of(drives.begin(), drives.end(), [](const UsbDriveResult& d) { return d.ok(); });
}

/// Writes the image to each drive, then verifies each drive.
Result<UsbWriteResult> write_usb_image(const std::filesystem::path& image, const std::vector<UsbTarget>& targets,
                                       const UsbWriteSettings& settings, const std::function<void(f64)>& progress,
                                       const std::atomic<bool>* cancel) {
    if (targets.empty()) {
        return fail(ErrorCode::invalid_argument, "Select one or more USB drives");
    }
    std::error_code error;
    const auto size = std::filesystem::file_size(image, error);
    if (error) {
        return fail(ErrorCode::not_found, "Cannot find the image " + image.string());
    }
    if (size == 0) {
        return fail(ErrorCode::invalid_argument, "The image is empty");
    }
    for (const auto& t : targets) {
        if (t.drive == nullptr || round_up(size, t.drive->sector_size()) > t.drive->size()) {
            return fail(ErrorCode::invalid_argument, "The image (" + format_size(size) + ") is larger than " +
                                                         t.device + " (" +
                                                         format_size(t.drive == nullptr ? 0 : t.drive->size()) + ")");
        }
    }
    std::ifstream in(image, std::ios::binary);
    if (!in) {
        return fail(ErrorCode::io, "Cannot open the image " + image.string());
    }
    UsbWriteResult result;
    result.image = image;
    result.image_bytes = size;
    for (const auto& t : targets) {
        UsbDriveResult r;
        r.device = t.device;
        result.drives.push_back(std::move(r));
    }
    const u32 largest_sector =
        std::max_element(targets.begin(), targets.end(), [](const UsbTarget& a, const UsbTarget& b) {
            return a.drive->sector_size() < b.drive->sector_size();
        })->drive->sector_size();
    const f64 write_share = settings.verify ? 0.5 : 1.0;
    const f64 total = static_cast<f64>(size);
    std::vector<u8> buffer(static_cast<usize>(round_up(part_bytes, largest_sector)));
    cd::Md5 image_md5;

    // The write: each part to each drive that has no error.
    for (u64 offset = 0; offset < size; offset += buffer.size()) {
        if (stopped(cancel)) {
            return fail(ErrorCode::conflict, "The write was cancelled");
        }
        if (auto read = read_part(in, offset, size, buffer); !read.ok()) {
            return read.error();
        }
        const u64 data = std::min<u64>(buffer.size(), size - offset);
        image_md5.update(std::span<const u8>(buffer).first(static_cast<usize>(data)));
        for (usize i = 0; i < targets.size(); ++i) {
            auto& r = result.drives[i];
            if (!r.error.empty()) {
                continue;
            }
            const u64 bytes = round_up(data, targets[i].drive->sector_size());
            auto written = targets[i].drive->write(offset, std::span<const u8>(buffer).first(static_cast<usize>(bytes)));
            if (!written.ok()) {
                r.error = written.error().message;
                continue;
            }
            r.written = offset + bytes;
        }
        if (progress) {
            progress(write_share * static_cast<f64>(offset + data) / total);
        }
    }
    result.image_md5 = image_md5.finish_hex();
    for (usize i = 0; i < targets.size(); ++i) {
        if (result.drives[i].error.empty()) {
            if (auto flushed = targets[i].drive->flush(); !flushed.ok()) {
                result.drives[i].error = flushed.error().message;
            }
        }
    }
    if (!settings.verify) {
        return result;
    }

    // The verification: each drive is read again and compared with the image, part by part.
    std::vector<u8> back(buffer.size());
    for (usize i = 0; i < targets.size(); ++i) {
        auto& r = result.drives[i];
        if (!r.error.empty()) {
            continue;
        }
        cd::Md5 drive_md5;
        bool read_error = false;
        for (u64 offset = 0; offset < size && !read_error; offset += buffer.size()) {
            if (stopped(cancel)) {
                return fail(ErrorCode::conflict, "The verification was cancelled");
            }
            if (auto read = read_part(in, offset, size, buffer); !read.ok()) {
                return read.error();
            }
            const u64 data = std::min<u64>(buffer.size(), size - offset);
            const u64 bytes = round_up(data, targets[i].drive->sector_size());
            auto got = targets[i].drive->read(offset, std::span<u8>(back).first(static_cast<usize>(bytes)));
            if (!got.ok()) {
                r.error = "Verify: " + got.error().message;
                read_error = true;
                break;
            }
            drive_md5.update(std::span<const u8>(back).first(static_cast<usize>(data)));
            if (r.first_difference < 0) {
                const auto at = std::mismatch(buffer.begin(), buffer.begin() + static_cast<std::ptrdiff_t>(data),
                                              back.begin());
                if (at.first != buffer.begin() + static_cast<std::ptrdiff_t>(data)) {
                    r.first_difference = static_cast<s64>(offset) + (at.first - buffer.begin());
                }
            }
            if (progress) {
                progress(0.5 + 0.5 * (static_cast<f64>(i) + static_cast<f64>(offset + data) / total) /
                                   static_cast<f64>(targets.size()));
            }
        }
        if (!read_error) {
            r.verified = true;
            r.drive_md5 = drive_md5.finish_hex();
        }
    }
    return result;
}

/// Opens each device, then writes.
Result<UsbWriteResult> write_usb_devices(const std::filesystem::path& image, const std::vector<std::string>& devices,
                                         const UsbWriteSettings& settings, const std::function<void(f64)>& progress,
                                         const std::atomic<bool>* cancel) {
    std::vector<std::unique_ptr<fs::RawDrive>> opened;
    std::vector<UsbTarget> targets;
    for (const auto& device : devices) {
        auto drive = fs::open_removable_drive(device);
        if (!drive.ok()) {
            return drive.error();
        }
        opened.push_back(std::move(drive).value());
        targets.push_back({device, opened.back().get()});
    }
    return write_usb_image(image, targets, settings, progress, cancel);
}

/// Gives one line for a removable drive.
std::string describe_removable_drive(const fs::RemovableDrive& drive) {
    std::string line = drive.device + ": " + (drive.model.empty() ? std::string("Removable drive") : drive.model) +
                       ", " + fs::drive_bus_name(drive.bus) + ", " + format_size(drive.size);
    if (!drive.volumes.empty()) {
        std::string volumes;
        for (const auto& v : drive.volumes) {
            volumes += (volumes.empty() ? "" : ", ") + v;
        }
        line += " (mounted at " + volumes + ")";
    }
    return line;
}

/// Gives one line for the result of one drive.
std::string describe_usb_drive(const UsbDriveResult& drive, bool verify) {
    if (!drive.error.empty()) {
        return drive.device + ": failed: " + drive.error;
    }
    if (drive.first_difference >= 0) {
        return drive.device + ": written, but the verify found a difference at byte " +
               std::to_string(drive.first_difference);
    }
    if (verify && drive.verified) {
        return drive.device + ": written and verified, MD5 " + drive.drive_md5;
    }
    return drive.device + ": written (" + format_size(drive.written) + ")";
}

}  // namespace dc::dub
