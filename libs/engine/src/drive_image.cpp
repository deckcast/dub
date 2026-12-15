// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/dub/drive_image.hpp>

#include <deckcast/base/path.hpp>
#include <deckcast/cd/crc.hpp>
#include <deckcast/fs/block_source.hpp>
#include <deckcast/fs/virtual_disk.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <fstream>
#include <mutex>
#include <vector>

namespace dc::dub {
namespace {

/// The bytes of one read or write of a drive.
constexpr u64 kPartBytes = u64{4} << 20U;

/// The names of the formats, in the order of DriveImageFormat.
constexpr std::array<const char*, 7> kNames{"raw", "vhd-fixed", "vhd-dynamic", "vhdx", "vmdk", "vdi", "qcow2"};

/// Guards the opener of the device jobs.
std::mutex g_opener_mutex;
/// The opener of the device jobs, or empty for dc::fs::open_removable_drive().
RawDriveOpener g_opener;

/// Gives a failure when cancel is true.
Result<void> check_cancel(const std::atomic<bool>* cancel) {
    if (cancel != nullptr && cancel->load()) {
        return fail(ErrorCode::conflict, "The drive job was stopped");
    }
    return {};
}

/// Calls the progress with a value from 0 to 1.
void report(const std::function<void(f64)>& progress, f64 value) {
    if (progress) {
        progress(std::clamp(value, 0.0, 1.0));
    }
}

/// The sectors of a drive as a block source. It adds the bytes to an MD5 while the reads come in order.
class DriveSource final : public fs::BlockSource {
public:
    /// Keeps the drive and the progress of the reads.
    DriveSource(fs::RawDrive& drive, std::function<void(f64)> progress, const std::atomic<bool>* cancel)
        : drive_(drive), progress_(std::move(progress)), cancel_(cancel) {}

    /// Gives the sector size of the drive.
    [[nodiscard]] u32 block_size() const noexcept override { return drive_.sector_size(); }
    /// Gives the sectors of the drive.
    [[nodiscard]] u64 block_count() const noexcept override { return drive_.size() / drive_.sector_size(); }

    /// Reads sectors of the drive and hashes them when they follow the last read.
    Result<void> read(u64 first, u32 count, std::span<u8> out) override {
        if (auto stop = check_cancel(cancel_); !stop.ok()) {
            return stop;
        }
        const u64 offset = first * block_size();
        const auto bytes = std::span<u8>(out.data(), usize{count} * block_size());
        if (auto r = drive_.read(offset, bytes); !r.ok()) {
            return r;
        }
        if (offset == next_) {
            md5_.update(bytes);
            next_ += bytes.size();
        } else if (offset > next_ || offset + bytes.size() > next_) {
            in_order_ = false;
        }
        const u64 total = drive_.size();
        if (total != 0 && progress_) {
            progress_(static_cast<f64>(std::min(next_, total)) / static_cast<f64>(total));
        }
        return {};
    }

    /// Gives the MD5 of the drive, or an empty text when the reads were not in order or did not reach the end.
    [[nodiscard]] std::string md5() { return in_order_ && next_ == drive_.size() ? md5_.finish_hex() : std::string(); }

private:
    fs::RawDrive& drive_;                ///< The drive.
    std::function<void(f64)> progress_;  ///< The progress of the reads.
    const std::atomic<bool>* cancel_;    ///< Stops the reads when true.
    cd::Md5 md5_;                        ///< The MD5 of the bytes in order.
    u64 next_{0};                        ///< The offset of the next byte in order.
    bool in_order_{true};                ///< False when a read did not follow the one before.
};

/// Gives the MD5 of the first bytes of a source, in parts of 4 MiB.
Result<std::string> source_md5(fs::BlockSource& source, u64 bytes, const std::function<void(f64)>& progress,
                               const std::atomic<bool>* cancel) {
    const u32 block = source.block_size();
    if (bytes > source.block_count() * block) {
        return fail(ErrorCode::parse, "The image is shorter than the drive");
    }
    cd::Md5 md5;
    std::vector<u8> part(static_cast<usize>(kPartBytes / block * block));
    for (u64 done = 0; done < bytes;) {
        if (auto stop = check_cancel(cancel); !stop.ok()) {
            return stop.error();
        }
        const u64 n = std::min<u64>(part.size(), bytes - done);
        const u64 first = done / block;
        const auto blocks = static_cast<u32>((n + block - 1) / block);
        if (auto r = source.read(first, blocks, std::span<u8>(part.data(), usize{blocks} * block)); !r.ok()) {
            return r.error();
        }
        md5.update(std::span<const u8>(part.data(), static_cast<usize>(n)));
        done += n;
        report(progress, static_cast<f64>(done) / static_cast<f64>(bytes));
    }
    return md5.finish_hex();
}

/// Gives the MD5 of the first bytes of a drive, in parts of 4 MiB.
Result<std::string> drive_md5(fs::RawDrive& drive, u64 bytes, const std::function<void(f64)>& progress,
                              const std::atomic<bool>* cancel) {
    DriveSource source(drive, {}, cancel);
    return source_md5(source, bytes, progress, cancel);
}

/// Copies the sectors of a drive to a file in parts of 4 MiB.
Result<void> write_raw(fs::RawDrive& drive, const std::filesystem::path& temp, DriveSource& source) {
    std::ofstream out(temp, std::ios::binary | std::ios::trunc);
    if (!out) {
        return fail(ErrorCode::io, "Cannot write " + path_to_utf8(temp));
    }
    const u32 sector = drive.sector_size();
    std::vector<u8> part(static_cast<usize>(kPartBytes / sector * sector));
    for (u64 done = 0; done < drive.size();) {
        const u64 n = std::min<u64>(part.size(), drive.size() - done);
        if (auto r = source.read(done / sector, static_cast<u32>(n / sector), part); !r.ok()) {
            return r;
        }
        out.write(reinterpret_cast<const char*>(part.data()), static_cast<std::streamsize>(n));
        if (!out) {
            return fail(ErrorCode::io, "Cannot write " + path_to_utf8(temp));
        }
        done += n;
    }
    out.close();
    if (!out) {
        return fail(ErrorCode::io, "Cannot write " + path_to_utf8(temp));
    }
    return {};
}

/// Gives the virtual disk options of a format.
fs::VirtualDiskOptions virtual_options(DriveImageFormat format) {
    fs::VirtualDiskOptions o;
    switch (format) {
        case DriveImageFormat::vhd_fixed:
            o.format = fs::VirtualDiskFormat::vhd;
            o.fixed = true;
            break;
        case DriveImageFormat::vhdx: o.format = fs::VirtualDiskFormat::vhdx; break;
        case DriveImageFormat::vmdk: o.format = fs::VirtualDiskFormat::vmdk; break;
        case DriveImageFormat::vdi: o.format = fs::VirtualDiskFormat::vdi; break;
        case DriveImageFormat::qcow2: o.format = fs::VirtualDiskFormat::qcow2; break;
        default: o.format = fs::VirtualDiskFormat::vhd; break;
    }
    return o;
}

/// Opens an image file as its sectors: a virtual disk, or the bytes of the file (blocks of 1 byte).
Result<std::unique_ptr<fs::BlockSource>> open_image(const std::filesystem::path& file) {
    std::error_code ec;
    if (!std::filesystem::exists(file, ec)) {
        return fail(ErrorCode::not_found, "The image " + path_to_utf8(file) + " does not exist");
    }
    if (fs::detect_virtual_disk(file) != fs::VirtualDiskFormat::unknown) {
        return fs::open_virtual_disk(file);
    }
    auto raw = fs::FileSource::open(file, 1);
    if (!raw.ok()) {
        return raw.error();
    }
    return std::unique_ptr<fs::BlockSource>(std::move(raw.value()));
}

/// Gives the opener that is set, or dc::fs::open_removable_drive().
RawDriveOpener current_opener() {
    std::lock_guard lock(g_opener_mutex);
    if (g_opener) {
        return g_opener;
    }
    return  /// Opens a removable drive of the system.
        [](const std::string& device) { return fs::open_removable_drive(device); };
}

}  // namespace

/// Looks the name up in the table.
const char* drive_image_format_name(DriveImageFormat format) noexcept {
    return kNames[static_cast<usize>(format)];
}

/// Compares the name with each name of the table (case ignored).
Result<DriveImageFormat> parse_drive_image_format(std::string_view name) {
    std::string lower(name);
    std::transform(lower.begin(), lower.end(), lower.begin(),
                   /// Makes a letter small.
                   [](char c) { return static_cast<char>(std::tolower(static_cast<unsigned char>(c))); });
    if (lower == "vhd") {
        return DriveImageFormat::vhd_dynamic;
    }
    for (usize i = 0; i < kNames.size(); ++i) {
        if (lower == kNames[i]) {
            return static_cast<DriveImageFormat>(i);
        }
    }
    return fail(ErrorCode::invalid_argument, "Unknown drive image format " + std::string(name) +
                                                 " (use raw, vhd-fixed, vhd-dynamic, vhdx, vmdk, vdi or qcow2)");
}

/// Reads the extension.
DriveImageFormat drive_image_format_of(const std::filesystem::path& file) {
    std::string ext = path_to_utf8(file.extension());
    std::transform(ext.begin(), ext.end(), ext.begin(),
                   /// Makes a letter small.
                   [](char c) { return static_cast<char>(std::tolower(static_cast<unsigned char>(c))); });
    return ext == ".vhd"     ? DriveImageFormat::vhd_dynamic
           : ext == ".vhdx"  ? DriveImageFormat::vhdx
           : ext == ".vmdk"  ? DriveImageFormat::vmdk
           : ext == ".vdi"   ? DriveImageFormat::vdi
           : ext == ".qcow2" ? DriveImageFormat::qcow2
                             : DriveImageFormat::raw;
}

/// Copies the drive to a temporary file (or lets core write the virtual disk), renames it, then verifies it.
Result<DriveImageResult> read_drive_image(fs::RawDrive& drive, const std::filesystem::path& file,
                                          DriveImageFormat format, bool verify,
                                          const std::function<void(f64)>& progress, const std::atomic<bool>* cancel) {
    if (drive.size() == 0 || drive.sector_size() == 0) {
        return fail(ErrorCode::invalid_argument, "The drive is empty");
    }
    const f64 share = verify ? 0.8 : 1.0;
    /// Gives the progress of the read as a share of the job.
    const auto read_progress = [&progress, share](f64 v) { report(progress, v * share); };
    DriveSource source(drive, read_progress, cancel);
    DriveImageResult result;
    result.bytes = drive.size();
    if (format == DriveImageFormat::raw) {
        std::filesystem::path temp = file;
        temp += ".part";
        auto written = write_raw(drive, temp, source);
        std::error_code ec;
        if (!written.ok()) {
            std::filesystem::remove(temp, ec);
            return written.error();
        }
        std::filesystem::rename(temp, file, ec);
        if (ec) {
            std::filesystem::remove(temp, ec);
            return fail(ErrorCode::io, "Cannot write " + path_to_utf8(file));
        }
    } else if (auto written = fs::write_virtual_disk(file, source, virtual_options(format), {}, cancel);
               !written.ok()) {
        return written.error();
    }
    result.drive_md5 = source.md5();
    if (result.drive_md5.empty()) {
        // The writer did not read the drive in order: read it again for its MD5.
        auto again = drive_md5(drive, drive.size(), {}, cancel);
        if (!again.ok()) {
            return again.error();
        }
        result.drive_md5 = again.value();
    }
    if (verify) {
        auto image = open_image(file);
        if (!image.ok()) {
            return image.error();
        }
        auto sum = source_md5(
            *image.value(), drive.size(),
            /// Gives the progress of the verify as the last share of the job.
            [&progress, share](f64 v) { report(progress, share + v * (1.0 - share)); }, cancel);
        if (!sum.ok()) {
            return sum.error();
        }
        result.image_md5 = sum.value();
        result.verified = result.image_md5 == result.drive_md5;
    }
    report(progress, 1.0);
    return result;
}

/// Keeps the opener under the mutex.
void set_raw_drive_opener(RawDriveOpener opener) {
    std::lock_guard lock(g_opener_mutex);
    g_opener = std::move(opener);
}

/// Opens the drive with the opener that is set.
Result<std::unique_ptr<fs::RawDrive>> open_raw_drive(const std::string& device) {
    return current_opener()(device);
}

/// Opens the device, then reads it.
Result<DriveImageResult> read_drive_device(const std::string& device, const std::filesystem::path& file,
                                           DriveImageFormat format, bool verify,
                                           const std::function<void(f64)>& progress, const std::atomic<bool>* cancel) {
    auto drive = current_opener()(device);
    if (!drive.ok()) {
        return drive.error();
    }
    return read_drive_image(*drive.value(), file, format, verify, progress, cancel);
}

}  // namespace dc::dub
