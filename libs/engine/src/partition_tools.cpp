// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/base/path.hpp>
#include <deckcast/dub/partition_tools.hpp>
#include <deckcast/dub/time_format.hpp>
#include <deckcast/fs/file_drive.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <cstdio>
#include <limits>
#include <system_error>
#include <utility>
#include <vector>

namespace dc::dub {

namespace {

/// The bytes of the MBR boot code before the disk signature.
constexpr usize kBootCodeBytes = 440;

/// One unit of a partition size: its text in upper case and its bytes. A zero size means sectors.
struct SizeUnit {
    std::string_view text;  ///< The unit, in upper case.
    u64 bytes;              ///< The bytes of one unit, or 0 for sectors.
};

/// The units of parse_partition_size().
constexpr std::array<SizeUnit, 11> kSizeUnits{{
    {"S", 0},
    {"B", 1},
    {"K", u64{1} << 10},
    {"KIB", u64{1} << 10},
    {"M", u64{1} << 20},
    {"MIB", u64{1} << 20},
    {"G", u64{1} << 30},
    {"GIB", u64{1} << 30},
    {"T", u64{1} << 40},
    {"TIB", u64{1} << 40},
    {"", u64{1} << 20},
}};

}  // namespace

/// Keeps a pointer to the drive of the caller.
PartitionEditor::PartitionEditor(fs::RawDrive& drive) noexcept : drive_(&drive) {}

/// Takes the drive and keeps a pointer to it.
PartitionEditor::PartitionEditor(std::unique_ptr<fs::RawDrive> drive) noexcept
    : owned_(std::move(drive)), drive_(owned_.get()) {}

/// Opens the file as a FileDrive and takes it.
Result<PartitionEditor> PartitionEditor::open_image(const std::filesystem::path& file, fs::DriveAccess access,
                                                    u32 sector_bytes) {
    auto drive = fs::FileDrive::open(file, access, sector_bytes);
    if (!drive.ok()) {
        return drive.error();
    }
    return PartitionEditor(std::unique_ptr<fs::RawDrive>(std::move(drive).value()));
}

/// Looks for a file first, then for a listed removable drive.
Result<PartitionEditor> PartitionEditor::open_target(const std::string& target, fs::DriveAccess access) {
    std::error_code ec;
    const auto file = path_from_utf8(target);
    if (std::filesystem::is_regular_file(file, ec)) {
        return open_image(file, access);
    }
    for (const auto& d : fs::list_removable_drives()) {
        if (d.device == target || "/dev/" + d.device == target) {
            auto drive = fs::open_removable_drive(d.device, access);
            if (!drive.ok()) {
                return drive.error();
            }
            return PartitionEditor(std::move(drive).value());
        }
    }
    return fail(ErrorCode::not_found, target + " is not a disk image file, a USB drive or a memory card");
}

/// Reads the drive through a new RawDriveSource each time, so that no old cache hides a change.
Result<fs::PartitionReport> PartitionEditor::report(const fs::PartitionScanOptions& options) {
    fs::RawDriveSource source(std::make_unique<fs::BorrowedDrive>(*drive_));
    return fs::analyze_partitions(source, options);
}

/// Reads the table with read_partitions() and makes a layout of it for the size of the drive.
Result<fs::PartitionLayout> PartitionEditor::layout() {
    fs::RawDriveSource source(std::make_unique<fs::BorrowedDrive>(*drive_));
    auto table = fs::read_partitions(source);
    if (!table.ok()) {
        return table.error();
    }
    if (table.value().scheme == fs::PartitionScheme::none) {
        return fail(ErrorCode::not_found, "The drive has no partition table");
    }
    return fs::PartitionLayout::from_table(table.value(), drive_->size(), drive_->sector_size());
}

/// Makes the layout from the size and the sector size of the drive.
Result<fs::PartitionLayout> PartitionEditor::new_layout(fs::PartitionScheme scheme) const {
    return fs::PartitionLayout::make(scheme, drive_->size(), drive_->sector_size());
}

/// Reads sector 0 for its boot code (an MBR with code that is not all zeros), then writes the layout.
Result<void> PartitionEditor::write(const fs::PartitionLayout& layout) {
    fs::TableWriteOptions options;
    std::vector<u8> sector(drive_->sector_size());
    if (sector.size() >= 512 && drive_->read(0, sector).ok() && sector[510] == 0x55 && sector[511] == 0xAA &&
        std::any_of(sector.begin(), sector.begin() + kBootCodeBytes, [](u8 b) { return b != 0; })) {
        options.boot_code.assign(sector.begin(), sector.begin() + kBootCodeBytes);
    }
    return fs::write_partition_layout(*drive_, layout, options);
}

/// Formats the partition with format_partition(), puts its new type in the layout and writes the layout.
Result<fs::LayoutEntry> PartitionEditor::format(u32 number, const fs::FormatOptions& options,
                                                const std::function<void(f64)>& progress,
                                                const std::atomic<bool>* cancel) {
    auto table = layout();
    if (!table.ok()) {
        return table.error();
    }
    auto entry = fs::format_partition(*drive_, table.value(), number, options, progress, cancel);
    if (!entry.ok()) {
        return entry.error();
    }
    if (auto updated = table.value().update(number, entry.value()); !updated.ok()) {
        return updated.error();
    }
    if (auto written = write(table.value()); !written.ok()) {
        return written.error();
    }
    return entry;
}

/// Splits the number from the unit, finds the unit in kSizeUnits and converts with a check for overflow.
Result<u64> parse_partition_size(std::string_view text, u32 sector_bytes) {
    std::string upper;
    upper.reserve(text.size());
    for (const char c : text) {
        if (c != ' ') {
            upper.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(c))));
        }
    }
    if (upper.empty() || upper == "REST" || upper == "MAX") {
        return u64{0};
    }
    u64 number = 0;
    const auto [end, error] = std::from_chars(upper.data(), upper.data() + upper.size(), number);
    const std::string_view unit(end, static_cast<usize>(upper.data() + upper.size() - end));
    const auto found =
        std::find_if(kSizeUnits.begin(), kSizeUnits.end(), [unit](const SizeUnit& u) { return u.text == unit; });
    if (error != std::errc{} || found == kSizeUnits.end() || sector_bytes == 0) {
        return fail(ErrorCode::invalid_argument, "Not a partition size: " + std::string(text));
    }
    if (found->bytes == 0) {
        return number > 0 ? Result<u64>(number) : fail(ErrorCode::invalid_argument, "A partition needs a sector");
    }
    if (number > std::numeric_limits<u64>::max() / found->bytes) {
        return fail(ErrorCode::invalid_argument, "The partition size is too large: " + std::string(text));
    }
    const u64 sectors = number * found->bytes / sector_bytes;
    if (sectors == 0) {
        return fail(ErrorCode::invalid_argument, "The partition size is less than one sector: " + std::string(text));
    }
    return sectors;
}

/// Gives a fixed text for each scheme.
const char* partition_scheme_name(fs::PartitionScheme scheme) noexcept {
    switch (scheme) {
        case fs::PartitionScheme::mbr: return "MBR";
        case fs::PartitionScheme::gpt: return "GPT";
        case fs::PartitionScheme::apple: return "Apple partition map";
        case fs::PartitionScheme::none: break;
    }
    return "no table";
}

/// Uses the MBR type text for an MBR and the GPT type text for a GPT.
std::string layout_entry_type(const fs::PartitionLayout& layout, const fs::LayoutEntry& entry) {
    return layout.scheme() == fs::PartitionScheme::gpt ? fs::gpt_type_text(entry.type_guid)
                                                       : fs::mbr_type_text(entry.mbr_type);
}

/// Writes one line for each entry and each free range (free_ranges() leaves out ranges under 1 MiB), in the order of
/// their first sectors.
std::string partition_layout_text(const fs::PartitionLayout& layout) {
    const u64 sector = layout.sector_bytes();
    std::string text = std::string(partition_scheme_name(layout.scheme())) + ", " +
                       format_size(layout.disk_sectors() * sector) + ", " + std::to_string(sector) + "-byte sectors\n";
    std::vector<std::pair<u64, std::string>> lines;
    std::array<char, 96> line{};
    for (const auto& e : layout.entries()) {
        std::snprintf(line.data(), line.size(), "  %3u  sector %12llu  %10s  ", static_cast<unsigned>(e.number),
                      static_cast<unsigned long long>(e.first), format_size(e.sectors * sector).c_str());
        std::string row = line.data() + layout_entry_type(layout, e);
        if (e.logical) {
            row += ", logical";
        }
        if (e.bootable) {
            row += ", bootable";
        }
        if (!e.name.empty()) {
            row += ", \"" + e.name + "\"";
        }
        lines.emplace_back(e.first, std::move(row));
    }
    for (const auto& [first, end] : layout.free_ranges()) {
        std::snprintf(line.data(), line.size(), " free  sector %12llu  %10s", static_cast<unsigned long long>(first),
                      format_size((end - first) * sector).c_str());
        lines.emplace_back(first, line.data());
    }
    std::stable_sort(lines.begin(), lines.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    for (const auto& [first, row] : lines) {
        text += row + '\n';
    }
    return text;
}

}  // namespace dc::dub
