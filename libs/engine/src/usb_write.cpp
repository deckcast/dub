// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors
#include "deckcast/dub/usb_write.hpp"

#include "deckcast/dub/time_format.hpp"

#include <deckcast/cd/crc.hpp>
#include <deckcast/fs/block_source.hpp>
#include <deckcast/fs/fat32.hpp>
#include <deckcast/fs/iso9660.hpp>
#include <deckcast/fs/ntfs.hpp>
#include <deckcast/fs/udf_reader.hpp>
#include <deckcast/fs/virtual_disk.hpp>
#include <deckcast/fs/wim_split.hpp>

#include <algorithm>
#include <array>
#include <chrono>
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

/// The bytes of an image to write as it is: the bytes of the file, or the sectors of a virtual disk.
class ImageReader {
public:
    /// Opens a file. A virtual disk (VHD, VHDX, VMDK, VDI or QCOW2) gives its sectors.
    [[nodiscard]] static Result<ImageReader> open(const std::filesystem::path& image) {
        ImageReader r;
        if (fs::detect_virtual_disk(image) != fs::VirtualDiskFormat::unknown) {
            auto disk = fs::open_virtual_disk(image);
            if (!disk.ok()) {
                return disk.error();
            }
            r.disk_ = std::move(disk.value());
            r.bytes_ = r.disk_->block_count() * r.disk_->block_size();
            return r;
        }
        std::error_code error;
        r.bytes_ = std::filesystem::file_size(image, error);
        if (error) {
            return fail(ErrorCode::not_found, "Cannot find the image " + image.string());
        }
        r.file_ = std::make_unique<std::ifstream>(image, std::ios::binary);
        if (!*r.file_) {
            return fail(ErrorCode::io, "Cannot open the image " + image.string());
        }
        return r;
    }

    /// Gives the bytes of the image.
    [[nodiscard]] u64 bytes() const noexcept { return bytes_; }
    /// Tells if the image is a virtual disk.
    [[nodiscard]] bool virtual_disk() const noexcept { return disk_ != nullptr; }

    /// Ends the image at a smaller size when the bytes after it are zeros (a virtual disk that is a little larger
    /// than the drive it came from: VHD rounds up to its geometry). It gives false when they are not zeros.
    [[nodiscard]] bool trim_to(u64 size) {
        if (size >= bytes_) {
            return true;
        }
        std::vector<u8> part(static_cast<usize>(part_bytes));
        for (u64 at = size; at < bytes_; at += part.size()) {
            if (!read(at, part).ok() || std::any_of(part.begin(), part.end(),
                                                    /// Tells if a byte is not zero.
                                                    [](u8 b) { return b != 0; })) {
                return false;
            }
        }
        bytes_ = size;
        return true;
    }

    /// Reads bytes from an offset; the bytes after the end of the image are zeros.
    Result<void> read(u64 offset, std::span<u8> out) {
        if (file_) {
            return read_part(*file_, offset, bytes_, out);
        }
        std::fill(out.begin(), out.end(), u8{0});
        const u32 block = disk_->block_size();
        const u64 end = std::min<u64>(offset + out.size(), disk_->block_count() * block);
        if (offset >= end) {
            return {};
        }
        // The offsets of the writes are multiples of the part size, so they start on a block.
        const u64 first = offset / block;
        const auto count = static_cast<u32>((end - first * block + block - 1) / block);
        const usize skip = static_cast<usize>(offset - first * block);
        std::vector<u8> blocks(usize{count} * block);
        if (auto r = disk_->read(first, count, blocks); !r.ok()) {
            return r;
        }
        const usize n = static_cast<usize>(std::min<u64>(out.size(), end - offset));
        std::copy_n(blocks.begin() + static_cast<std::ptrdiff_t>(skip), n, out.begin());
        return {};
    }

private:
    std::unique_ptr<std::ifstream> file_;    ///< The image file, when it is not a virtual disk.
    std::unique_ptr<fs::BlockSource> disk_;  ///< The sectors of a virtual disk.
    u64 bytes_{0};                           ///< The bytes of the image.
};

/// The bytes of a sector of an ISO 9660 volume.
constexpr u32 kIsoBlock = 2048;
/// The start of the first partition: 1 MiB.
constexpr u64 kPartitionStart = 1ULL << 20U;

/// An open ISO 9660 or UDF volume and the files to copy.
struct IsoFiles {
    std::unique_ptr<fs::FileSource> source;  ///< The image file.
    std::unique_ptr<fs::Volume> volume;      ///< The UDF or ISO 9660 volume that the files come from.
    bool from_udf{false};                    ///< The files come from UDF, not from ISO 9660.
    std::string label;                       ///< The volume label.
    std::vector<fs::FatNode> nodes;          ///< The files and folders, with readers from the volume.
    std::vector<std::string> large_files;    ///< The files of 4 GiB or more.
    u64 file_bytes{0};                       ///< The bytes of the files.
};

/// Walks a volume and makes a FAT node with a reader for each entry.
Result<void> collect_nodes(fs::Volume* v, IsoFiles& out) {
    return v->walk([&out, v](const std::string& path, const fs::Entry& entry) {
        fs::FatNode node;
        node.path = path.size() > 1 && path.front() == '/' ? path.substr(1) : path;
        node.folder = entry.folder;
        node.size = entry.folder ? 0 : entry.size;
        node.modified = entry.modified;
        if (!entry.folder) {
            out.file_bytes += entry.size;
            if (entry.size >= (1ULL << 32U)) {
                out.large_files.push_back(node.path);
            }
            node.read = [v, entry](u64 offset, std::span<u8> data) -> Result<void> {
                auto got = v->read(entry, offset, data);
                if (!got.ok()) {
                    return got.error();
                }
                if (got.value() != data.size()) {
                    return fail(ErrorCode::io, "The image ends inside " + entry.name);
                }
                return {};
            };
        }
        out.nodes.push_back(std::move(node));
        return true;
    });
}

/// Opens the files of an image: from UDF when the image has UDF (a Windows ISO keeps its files only there), else
/// from ISO 9660.
Result<IsoFiles> open_iso_files(const std::filesystem::path& image) {
    IsoFiles out;
    auto source = fs::FileSource::open(image, kIsoBlock);
    if (!source.ok()) {
        return source.error();
    }
    out.source = std::move(source).value();
    if (fs::has_udf(*out.source)) {
        auto udf = fs::open_udf(*out.source);
        if (udf.ok()) {
            out.label = udf.value().info().label;
            out.volume = std::make_unique<fs::UdfVolume>(std::move(udf).value());
            out.from_udf = true;
            if (auto walked = collect_nodes(out.volume.get(), out); !walked.ok()) {
                return walked.error();
            }
            return out;
        }
    }
    auto volume = fs::open_iso9660(*out.source);
    if (!volume.ok()) {
        return volume.error();
    }
    out.label = volume.value().info().label;
    out.volume = std::make_unique<fs::IsoVolume>(std::move(volume).value());
    if (auto walked = collect_nodes(out.volume.get(), out); !walked.ok()) {
        return walked.error();
    }
    return out;
}

/// Tells if the image has a UDF volume: a "NSR02" or "NSR03" descriptor in sectors 16 to 31.
bool has_udf(std::ifstream& in) {
    std::array<char, 6> id{};
    for (u64 sector = 16; sector < 32; ++sector) {
        in.clear();
        in.seekg(static_cast<std::streamoff>(sector * kIsoBlock));
        in.read(id.data(), static_cast<std::streamsize>(id.size()));
        if (in.gcount() != static_cast<std::streamsize>(id.size())) {
            return false;
        }
        const std::string_view text(id.data() + 1, 5);
        if (text == "NSR02" || text == "NSR03") {
            return true;
        }
    }
    return false;
}

/// Tells if the first sector of the image has an MBR: the 55h AAh signature and a partition entry with a type
/// and a size.
bool has_mbr(std::ifstream& in) {
    std::array<u8, 512> mbr{};
    in.clear();
    in.seekg(0);
    in.read(reinterpret_cast<char*>(mbr.data()), static_cast<std::streamsize>(mbr.size()));
    if (in.gcount() != static_cast<std::streamsize>(mbr.size()) || mbr[510] != 0x55 || mbr[511] != 0xAA) {
        return false;
    }
    for (usize i = 0; i < 4; ++i) {
        const u8* e = &mbr[446 + 16 * i];
        const u32 sectors = u32{e[12]} | (u32{e[13]} << 8U) | (u32{e[14]} << 16U) | (u32{e[15]} << 24U);
        if (e[4] != 0 && sectors != 0) {
            return true;
        }
    }
    return false;
}

/// Gives the FAT32 label of an ISO label: up to 11 characters.
std::string fat_label(const std::string& iso_label) {
    std::string label = iso_label.substr(0, std::min<usize>(iso_label.size(), 11));
    while (!label.empty() && label.back() == ' ') {
        label.pop_back();
    }
    return label.empty() ? std::string("DECKCAST") : label;
}

/// The place of one file on a drive, for the verification.
struct FilePlace {
    const fs::FatNode* node{nullptr};  ///< The file of the ISO.
    u64 offset{0};                     ///< The byte offset of the data from the start of the drive.
    u64 size{0};                       ///< The bytes of the file.
};

/// What write_uefi_drive() put on a drive.
struct UefiDrive {
    std::vector<FilePlace> files;  ///< Each file of each partition, in the order of the writes.
    u64 written{0};                ///< The bytes from the start of the drive to the end of the last data.
    bool split{false};             ///< The drive has a FAT32 boot partition and an NTFS partition.
};

/// Tells if a path is a path of the ISO, without case.
bool same_path(std::string_view a, std::string_view b) {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) {
               const auto up = [](char c) { return c >= 'a' && c <= 'z' ? static_cast<char>(c - 'a' + 'A') : c; };
               return up(x) == up(y);
           });
}

/// Gives the files and folders of the FAT32 boot partition of a drive with two partitions. For a Windows ISO
/// (with sources/boot.wim), it is all except the files in sources, and sources/boot.wim, so that Windows Setup
/// takes install.wim from the NTFS partition. For other ISOs, it is all except the files of 4 GiB or more.
std::vector<const fs::FatNode*> boot_nodes(const IsoFiles& iso) {
    const bool windows = std::any_of(iso.nodes.begin(), iso.nodes.end(),
                                     [](const fs::FatNode& n) { return same_path(n.path, "sources/boot.wim"); });
    std::vector<const fs::FatNode*> out;
    for (const auto& n : iso.nodes) {
        const bool in_sources = n.path.size() > 8 && same_path(std::string_view(n.path).substr(0, 8), "sources/");
        if (windows && in_sources && !n.folder && !same_path(n.path, "sources/boot.wim")) {
            continue;
        }
        if (!n.folder && n.size >= (1ULL << 32U)) {
            continue;
        }
        out.push_back(&n);
    }
    return out;
}

/// Tells if the files have bootmgr (the Windows boot manager) in the root folder. The BIOS boot code of core starts
/// it, so a drive with these files boots with BIOS too.
bool has_bios_loader(const std::vector<fs::FatNode>& nodes) {
    return std::any_of(nodes.begin(), nodes.end(),
                       [](const fs::FatNode& n) { return !n.folder && n.size > 0 && same_path(n.path, "bootmgr"); });
}

/// Gives the size of the FAT32 boot partition for its files: the files, a tenth more and 16 MiB, in whole MiB,
/// and at least 64 MiB.
u64 boot_partition_bytes(const std::vector<fs::FatNode>& nodes) {
    u64 files = 0;
    for (const auto& n : nodes) {
        files += n.folder ? 0 : n.size;
    }
    const u64 bytes = files + files / 10 + (16ULL << 20U);
    return std::max<u64>(64ULL << 20U, (bytes + (1ULL << 20U) - 1) / (1ULL << 20U) * (1ULL << 20U));
}

/// The files of a UEFI drive: the FAT32 files of a drive with one partition, or the NTFS layout.
struct UefiPlan {
    std::vector<fs::FatNode> files;  ///< The files of the single FAT32 partition, when ntfs is false.
    bool ntfs{false};                ///< Make a FAT32 boot partition and an NTFS partition with all the files.
    usize wim_parts{0};              ///< The parts of sources/install.wim in files, or 0 when it is not split.
};

/// Tells if a path is sources/install.wim, the Windows image of a Windows ISO.
bool is_install_wim(std::string_view path) {
    return same_path(path, "sources/install.wim");
}

/// Splits sources/install.wim into sources/install.swm, install2.swm, ... and gives the other files with the parts
/// in its place. It fails with the error of split_wim().
Result<std::vector<fs::FatNode>> nodes_with_split_wim(const IsoFiles& iso, u64 max_part, usize& parts) {
    std::vector<fs::FatNode> out;
    for (const auto& n : iso.nodes) {
        if (n.folder || !is_install_wim(n.path)) {
            out.push_back(n);
            continue;
        }
        fs::WimSplitOptions options;
        options.max_part_bytes = max_part;
        auto split = fs::split_wim(n.size, n.read, "install", options);
        if (!split.ok()) {
            return split.error();
        }
        const std::string folder = n.path.substr(0, n.path.size() - std::string_view("install.wim").size());
        for (auto& part : split.value()) {
            fs::FatNode node;
            node.path = folder + part.name;
            node.size = part.size;
            node.modified = n.modified;
            node.read = std::move(part.read);
            out.push_back(std::move(node));
        }
        parts = split.value().size();
    }
    return out;
}

/// Chooses the files of the UEFI drives. An ISO without files of 4 GiB or more gets one FAT32 partition. When the
/// only such file is sources/install.wim, or when split_wim is set and the ISO has sources/install.wim, it is split
/// into parts on the one FAT32 partition, as Windows Setup reads them. Other ISOs with such files, an install.wim
/// that cannot be split (solid resources), and ntfs give the NTFS layout.
UefiPlan plan_uefi(const IsoFiles& iso, const UsbWriteSettings& settings) {
    UefiPlan plan;
    const bool has_wim = std::any_of(iso.nodes.begin(), iso.nodes.end(),
                                     [](const fs::FatNode& n) { return !n.folder && is_install_wim(n.path); });
    const bool only_wim =
        !iso.large_files.empty() && std::all_of(iso.large_files.begin(), iso.large_files.end(),
                                                [](const std::string& p) { return is_install_wim(p); });
    if (!settings.ntfs && has_wim && (only_wim || settings.split_wim)) {
        auto split = nodes_with_split_wim(iso, settings.wim_part_bytes, plan.wim_parts);
        if (split.ok()) {
            plan.files = std::move(split).value();
            return plan;
        }
        plan.wim_parts = 0;
    }
    plan.ntfs = settings.ntfs || !iso.large_files.empty();
    if (!plan.ntfs) {
        plan.files = iso.nodes;
    }
    return plan;
}

/// Makes one drive bootable with UEFI: clears the old tables, writes the volumes with the files, then the MBR.
/// Without plan.ntfs, the drive gets one FAT32 partition with plan.files. With plan.ntfs, it gets an active FAT32
/// boot partition (type 0Ch) with the boot files and an NTFS partition (type 07h) with all the files. The progress
/// of this drive goes from 0 to 1.
Result<UefiDrive> write_uefi_drive(fs::RawDrive& drive, const IsoFiles& iso, const UefiPlan& plan,
                                   const std::string& label, const std::function<void(f64)>& progress,
                                   const std::atomic<bool>* cancel) {
    const u32 ss = drive.sector_size();
    const u64 first = kPartitionStart / ss;
    const u64 sectors = std::min<u64>(drive.size() / ss > first ? drive.size() / ss - first : 0, 0xFFFFFFFFULL);
    if (auto cleared = fs::clear_partition_tables(drive); !cleared.ok()) {
        return cleared.error();
    }
    const u32 id = static_cast<u32>(std::chrono::system_clock::now().time_since_epoch().count());
    UefiDrive out;
    out.split = plan.ntfs;
    std::vector<const fs::FatNode*> sources;
    if (out.split) {
        sources = boot_nodes(iso);
    } else {
        for (const auto& n : plan.files) {
            sources.push_back(&n);
        }
    }
    std::vector<fs::FatNode> fat_files;
    fat_files.reserve(sources.size());
    for (const auto* n : sources) {
        fat_files.push_back(*n);
    }
    const u64 fat_sectors = out.split ? std::min<u64>(boot_partition_bytes(fat_files) / ss, sectors) : sectors;
    u64 fat_bytes = 0;
    for (const auto& n : fat_files) {
        fat_bytes += n.folder ? 0 : n.size;
    }
    const f64 total = static_cast<f64>(fat_bytes + (out.split ? iso.file_bytes : 0));
    const f64 fat_share = total > 0 ? static_cast<f64>(fat_bytes) / total : 1.0;
    fs::Fat32Options options;
    options.label = fat_label(label);
    options.volume_id = id;
    options.hidden_sectors = static_cast<u32>(first);
    options.bios_boot = has_bios_loader(fat_files);
    auto fat = fs::write_fat32(
        drive, first * ss, fat_sectors * ss, fat_files, options,
        [&progress, fat_share](f64 f) {
            if (progress) {
                progress(fat_share * f);
            }
        },
        cancel);
    if (!fat.ok()) {
        return fat.error();
    }
    const u64 fat_start = first * ss;
    usize file = 0;
    for (const auto* n : sources) {
        if (n->folder) {
            continue;
        }
        const auto& place = fat.value().files.at(file++);
        out.files.push_back({n, fat_start + place.offset, place.size});
    }
    out.written = fat_start + fat.value().layout.data_offset() +
                  u64{fat.value().used_clusters} * fat.value().layout.cluster_bytes();
    std::vector<fs::MbrPartition> partitions{
        fs::MbrPartition{0x0C, true, static_cast<u32>(first), static_cast<u32>(fat_sectors)}};
    if (out.split) {
        const u64 ntfs_first = first + fat_sectors;
        const u64 ntfs_sectors = sectors > fat_sectors ? sectors - fat_sectors : 0;
        fs::NtfsOptions ntfs_options;
        ntfs_options.label =
            label.empty() ? std::string("DeckCast") : label.substr(0, std::min<usize>(label.size(), 32));
        ntfs_options.serial = (u64{id} << 32U) | 0x44430000ULL;
        ntfs_options.hidden_sectors = static_cast<u32>(ntfs_first);
        ntfs_options.small_files_in_records = false;
        auto written = fs::write_ntfs(
            drive, ntfs_first * ss, ntfs_sectors * ss, iso.nodes, ntfs_options,
            [&progress, fat_share](f64 f) {
                if (progress) {
                    progress(fat_share + (1.0 - fat_share) * f);
                }
            },
            cancel);
        if (!written.ok()) {
            return written.error();
        }
        file = 0;
        for (const auto& n : iso.nodes) {
            if (n.folder) {
                continue;
            }
            const auto& place = written.value().files.at(file++);
            if (place.size > 0) {
                out.files.push_back({&n, ntfs_first * ss + place.offset, place.size});
            }
        }
        out.written = ntfs_first * ss + written.value().used_clusters * written.value().layout.cluster_bytes;
        partitions.push_back(
            fs::MbrPartition{0x07, false, static_cast<u32>(ntfs_first), static_cast<u32>(ntfs_sectors)});
    }
    auto mbr = fs::make_mbr(partitions, options.bios_boot ? fs::bios_mbr_code() : fs::no_bios_boot_code(), id);
    if (!mbr.ok()) {
        return mbr.error();
    }
    std::vector<u8> sector(ss, 0);
    std::copy(mbr.value().begin(), mbr.value().end(), sector.begin());
    if (auto w = drive.write(0, sector); !w.ok()) {
        return w.error();
    }
    return out;
}

/// Reads each file from the drive at its place and compares it with the ISO. It keeps the MD5 of the files of the
/// ISO and of the drive, and the first drive byte that differs.
Result<void> verify_uefi_drive(fs::RawDrive& drive, const UefiDrive& placed, UsbDriveResult& r, std::string& image_md5,
                               const std::function<void(f64)>& progress, const std::atomic<bool>* cancel) {
    const u32 ss = drive.sector_size();
    cd::Md5 iso_sum;
    cd::Md5 drive_sum;
    std::vector<u8> want(static_cast<usize>(part_bytes));
    std::vector<u8> got(static_cast<usize>(part_bytes));
    u64 total = 0;
    for (const auto& place : placed.files) {
        total += place.size;
    }
    u64 done = 0;
    for (const auto& place : placed.files) {
        for (u64 at = 0; at < place.size; at += want.size()) {
            if (stopped(cancel)) {
                return fail(ErrorCode::conflict, "The verification was cancelled");
            }
            const u64 data = std::min<u64>(want.size(), place.size - at);
            auto wanted = place.node->read(at, std::span<u8>(want).first(static_cast<usize>(data)));
            if (!wanted.ok()) {
                return wanted.error();
            }
            auto read = drive.read(place.offset + at, std::span<u8>(got).first(static_cast<usize>(round_up(data, ss))));
            if (!read.ok()) {
                r.error = "Verify: " + read.error().message;
                return {};
            }
            iso_sum.update(std::span<const u8>(want).first(static_cast<usize>(data)));
            drive_sum.update(std::span<const u8>(got).first(static_cast<usize>(data)));
            if (r.first_difference < 0) {
                const auto end = want.begin() + static_cast<std::ptrdiff_t>(data);
                const auto m = std::mismatch(want.begin(), end, got.begin());
                if (m.first != end) {
                    r.first_difference = static_cast<s64>(place.offset + at) + (m.first - want.begin());
                }
            }
            done += data;
            if (progress && total > 0) {
                progress(static_cast<f64>(done) / static_cast<f64>(total));
            }
        }
    }
    r.verified = true;
    r.drive_md5 = drive_sum.finish_hex();
    image_md5 = iso_sum.finish_hex();
    return {};
}

/// Makes each drive bootable with UEFI in turn, then verifies it.
Result<UsbWriteResult> write_uefi_drives(const std::filesystem::path& image, const std::vector<UsbTarget>& targets,
                                         const UsbWriteSettings& settings, const std::function<void(f64)>& progress,
                                         const std::atomic<bool>* cancel) {
    std::error_code error;
    const auto size = std::filesystem::file_size(image, error);
    if (error) {
        return fail(ErrorCode::not_found, "Cannot find the image " + image.string());
    }
    auto opened = open_iso_files(image);
    if (!opened.ok()) {
        return fail(ErrorCode::invalid_argument, "The image has no ISO 9660 or UDF volume to copy (" +
                                                     opened.error().message + "). Write it as it is");
    }
    const auto& iso = opened.value();
    for (const auto& t : targets) {
        if (t.drive == nullptr) {
            return fail(ErrorCode::invalid_argument, "No drive for " + t.device);
        }
        if (auto plan = fs::plan_fat32(t.drive->size() > kPartitionStart ? t.drive->size() - kPartitionStart : 0,
                                       t.drive->sector_size());
            !plan.ok()) {
            return fail(ErrorCode::invalid_argument, t.device + ": " + plan.error().message);
        }
    }
    const UefiPlan plan = plan_uefi(iso, settings);
    UsbWriteResult result;
    result.image = image;
    result.split = plan.ntfs;
    result.wim_parts = plan.wim_parts;
    result.bios_boot = has_bios_loader(iso.nodes);
    result.image_bytes = size;
    result.mode = UsbWriteMode::uefi;
    const f64 share = 1.0 / static_cast<f64>(targets.size());
    const f64 write_share = settings.verify ? 0.5 : 1.0;
    for (usize i = 0; i < targets.size(); ++i) {
        UsbDriveResult r;
        r.device = targets[i].device;
        const f64 base = share * static_cast<f64>(i);
        auto step = [&progress, base, share](f64 from, f64 width) {
            return [&progress, base, share, from, width](f64 f) {
                if (progress) {
                    progress(base + share * (from + width * f));
                }
            };
        };
        auto report = write_uefi_drive(*targets[i].drive, iso, plan, iso.label, step(0.0, write_share), cancel);
        if (!report.ok()) {
            if (report.error().code == ErrorCode::conflict) {
                return report.error();
            }
            r.error = report.error().message;
            result.drives.push_back(std::move(r));
            continue;
        }
        r.written = report.value().written;
        if (auto flushed = targets[i].drive->flush(); !flushed.ok()) {
            r.error = flushed.error().message;
        } else if (settings.verify) {
            auto verified =
                verify_uefi_drive(*targets[i].drive, report.value(), r, result.image_md5, step(0.5, 0.5), cancel);
            if (!verified.ok()) {
                return verified.error();
            }
        }
        result.drives.push_back(std::move(r));
    }
    if (progress) {
        progress(1.0);
    }
    return result;
}

}  // namespace

/// Gives "as-is" or "uefi".
const char* usb_write_mode_name(UsbWriteMode mode) noexcept {
    return mode == UsbWriteMode::uefi ? "uefi" : "as-is";
}

/// Reads "as-is" or "uefi".
Result<UsbWriteMode> parse_usb_write_mode(std::string_view name) {
    if (name == "as-is") {
        return UsbWriteMode::as_is;
    }
    if (name == "uefi") {
        return UsbWriteMode::uefi;
    }
    return fail(ErrorCode::invalid_argument, "The USB mode must be as-is or uefi");
}

/// A hybrid image, or an image without a volume of files or without a UEFI boot file, is written as it is.
UsbWriteMode UsbImageFacts::suggested_mode() const noexcept {
    return volume && !hybrid && !efi_loader.empty() ? UsbWriteMode::uefi : UsbWriteMode::as_is;
}

/// Reads the first sector, the volume descriptors and the files.
Result<UsbImageFacts> inspect_usb_image(const std::filesystem::path& image) {
    UsbImageFacts facts;
    if (fs::detect_virtual_disk(image) != fs::VirtualDiskFormat::unknown) {
        auto disk = ImageReader::open(image);
        if (!disk.ok()) {
            return disk.error();
        }
        facts.bytes = disk.value().bytes();
        facts.virtual_disk = fs::to_string(fs::detect_virtual_disk(image));
        std::array<u8, 512> mbr{};
        if (auto r = disk.value().read(0, mbr); !r.ok()) {
            return r.error();
        }
        facts.hybrid = mbr[510] == 0x55 && mbr[511] == 0xAA;
        return facts;
    }
    std::error_code error;
    facts.bytes = std::filesystem::file_size(image, error);
    if (error) {
        return fail(ErrorCode::not_found, "Cannot find the image " + image.string());
    }
    std::ifstream in(image, std::ios::binary);
    if (!in) {
        return fail(ErrorCode::io, "Cannot open the image " + image.string());
    }
    facts.hybrid = has_mbr(in);
    facts.udf = has_udf(in);
    auto iso = open_iso_files(image);
    if (!iso.ok()) {
        return facts;
    }
    facts.volume = true;
    facts.label = iso.value().label;
    facts.from_udf = iso.value().from_udf;
    facts.file_bytes = iso.value().file_bytes;
    facts.large_files = iso.value().large_files;
    facts.bios_loader = has_bios_loader(iso.value().nodes);
    if (!facts.large_files.empty()) {
        facts.wim_parts = plan_uefi(iso.value(), {}).wim_parts;
    }
    for (const auto& node : iso.value().nodes) {
        if (node.folder) {
            continue;
        }
        ++facts.files;
        std::string upper = node.path;
        std::transform(upper.begin(), upper.end(), upper.begin(),
                       [](char c) { return c >= 'a' && c <= 'z' ? static_cast<char>(c - 'a' + 'A') : c; });
        if (facts.efi_loader.empty() && upper.rfind("EFI/BOOT/BOOT", 0) == 0 && upper.size() > 4 &&
            upper.substr(upper.size() - 4) == ".EFI") {
            facts.efi_loader = node.path;
        }
    }
    return facts;
}

/// Names the volume, the files, the size and the boot facts.
std::string describe_usb_image(const UsbImageFacts& facts) {
    std::string line;
    if (facts.volume) {
        line = facts.from_udf ? "UDF" : "ISO 9660";
        if (!facts.label.empty()) {
            line += " \"" + facts.label + "\"";
        }
        line += ", " + std::to_string(facts.files) + (facts.files == 1 ? " file, " : " files, ") +
                format_size(facts.file_bytes);
    } else if (!facts.virtual_disk.empty()) {
        line = facts.virtual_disk + " virtual disk, " + format_size(facts.bytes);
    } else {
        line = "Not an ISO 9660 or UDF image, " + format_size(facts.bytes);
    }
    if (facts.udf && !facts.from_udf) {
        line += ", UDF";
    }
    if (facts.hybrid) {
        line += ", hybrid (partition table)";
    }
    if (!facts.efi_loader.empty()) {
        line += ", UEFI boot file " + facts.efi_loader;
    }
    if (facts.bios_loader) {
        line += ", BIOS boot file bootmgr";
    }
    if (!facts.large_files.empty()) {
        line += ", " + std::to_string(facts.large_files.size()) + (facts.large_files.size() == 1 ? " file" : " files") +
                " of 4 GiB or more";
    }
    return line;
}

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
    if (settings.mode == UsbWriteMode::uefi) {
        return write_uefi_drives(image, targets, settings, progress, cancel);
    }
    auto opened = ImageReader::open(image);
    if (!opened.ok()) {
        return opened.error();
    }
    auto& in = opened.value();
    if (in.bytes() == 0) {
        return fail(ErrorCode::invalid_argument, "The image is empty");
    }
    if (in.virtual_disk()) {
        const auto smallest =
            std::min_element(targets.begin(), targets.end(),
                             /// Orders the drives by size.
                             [](const UsbTarget& a, const UsbTarget& b) {
                                 return a.drive != nullptr && b.drive != nullptr && a.drive->size() < b.drive->size();
                             });
        if (smallest->drive != nullptr) {
            (void)in.trim_to(smallest->drive->size());
        }
    }
    const u64 size = in.bytes();
    for (const auto& t : targets) {
        if (t.drive == nullptr || round_up(size, t.drive->sector_size()) > t.drive->size()) {
            return fail(ErrorCode::invalid_argument, "The image (" + format_size(size) + ") is larger than " +
                                                         t.device + " (" +
                                                         format_size(t.drive == nullptr ? 0 : t.drive->size()) + ")");
        }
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
        if (auto read = in.read(offset, buffer); !read.ok()) {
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
            auto written =
                targets[i].drive->write(offset, std::span<const u8>(buffer).first(static_cast<usize>(bytes)));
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
            if (auto read = in.read(offset, buffer); !read.ok()) {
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
                const auto at =
                    std::mismatch(buffer.begin(), buffer.begin() + static_cast<std::ptrdiff_t>(data), back.begin());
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
