// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/base/path.hpp>
#include <deckcast/base/text.hpp>
#include <deckcast/base/text_format.hpp>
#include <deckcast/dub/partition_tools.hpp>
#include <deckcast/fs/file_drive.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <cstdio>
#include <initializer_list>
#include <limits>
#include <memory>
#include <span>
#include <system_error>
#include <utility>
#include <vector>

namespace dc::dub {

namespace {

/// The bytes of the MBR boot code before the disk signature.
constexpr usize kBootCodeBytes = 440;

/// The first bytes of the drive that write() gives to TableWriteOptions::previous. The labels keep fields in the
/// first 8 KiB (the Amiga RDB lists can be in the first 16 blocks); 256 KiB covers them all with room to spare.
constexpr u64 kPreviousBytes = 256 * 1024;

/// The schemes of partition_scheme_keys(), in their order.
constexpr std::array<PartitionSchemeKey, 9> kSchemeKeys{{
    {"gpt", fs::PartitionScheme::gpt},
    {"mbr", fs::PartitionScheme::mbr},
    {"apple", fs::PartitionScheme::apple},
    {"bsd", fs::PartitionScheme::bsd},
    {"sun", fs::PartitionScheme::sun},
    {"sgi", fs::PartitionScheme::sgi},
    {"amiga", fs::PartitionScheme::amiga},
    {"atari", fs::PartitionScheme::atari},
    {"pc98", fs::PartitionScheme::pc98},
}};

/// The other names of parse_partition_scheme().
constexpr std::array<PartitionSchemeKey, 5> kSchemeAliases{{
    {"msdos", fs::PartitionScheme::mbr},
    {"dos", fs::PartitionScheme::mbr},
    {"mac", fs::PartitionScheme::apple},
    {"dvh", fs::PartitionScheme::sgi},
    {"rdb", fs::PartitionScheme::amiga},
}};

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

/// Reads the first sector of the drive and makes the view of the MBR viewer.
Result<fs::MbrView> PartitionEditor::mbr_view() {
    fs::RawDriveSource source(std::make_unique<fs::BorrowedDrive>(*drive_));
    return fs::read_mbr_view(source);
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

/// Reads the first sectors of the drive for the labels (TableWriteOptions::previous) and for the boot code of an
/// MBR (code that is not all zeros), then writes the layout. A drive that cannot be read there gives no previous
/// bytes: the labels then get new fields.
Result<void> PartitionEditor::write(const fs::PartitionLayout& layout) {
    fs::TableWriteOptions options;
    const u64 sector_bytes = std::max<u64>(drive_->sector_size(), 1);
    const u64 previous = std::min(kPreviousBytes, drive_->size()) / sector_bytes * sector_bytes;
    std::vector<u8> head(static_cast<usize>(previous));
    if (!head.empty() && drive_->read(0, head).ok()) {
        if (head.size() >= 512 && head[510] == 0x55 && head[511] == 0xAA &&
            std::any_of(head.begin(), head.begin() + kBootCodeBytes, [](u8 b) { return b != 0; })) {
            options.boot_code.assign(head.begin(), head.begin() + kBootCodeBytes);
        }
        options.previous = std::move(head);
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

/// Reads the limits at the byte offset of the first sector of the entry.
Result<fs::ResizeLimits> PartitionEditor::volume_limits(const fs::LayoutEntry& entry) {
    const u64 sector = drive_->sector_size();
    return fs::volume_resize_limits(*drive_, entry.first * sector, entry.sectors * sector);
}

/// Finds the entry in the table of the drive and gives its place in bytes.
Result<std::pair<u64, u64>> PartitionEditor::partition_bytes(u32 number) {
    auto table = layout();
    if (!table.ok()) {
        return table.error();
    }
    const fs::LayoutEntry* entry = table.value().find(number);
    if (entry == nullptr) {
        return fail(ErrorCode::not_found, "There is no partition " + std::to_string(number));
    }
    const u64 sector = drive_->sector_size();
    return std::pair<u64, u64>{entry->first * sector, entry->sectors * sector};
}

/// Reads the partition through a source of the drive that keeps the last chunks that it read.
Result<fs::ConsistencyReport> PartitionEditor::check(u32 number, const fs::CheckOptions& options) {
    auto place = partition_bytes(number);
    if (!place.ok()) {
        return place.error();
    }
    const u64 sector = drive_->sector_size();
    fs::RawDriveSource source(std::make_unique<fs::BorrowedDrive>(*drive_));
    fs::RangeSource range(source, place.value().first / sector, place.value().second / sector);
    return fs::check_volume(range, options);
}

/// Asks the core if a repair knows the file system at the start of the partition.
bool PartitionEditor::can_repair(u32 number) {
    auto place = partition_bytes(number);
    if (!place.ok()) {
        return false;
    }
    const u64 sector = drive_->sector_size();
    fs::RawDriveSource source(std::make_unique<fs::BorrowedDrive>(*drive_));
    fs::RangeSource range(source, place.value().first / sector, place.value().second / sector);
    return fs::can_repair_volume(range);
}

/// Repairs the volume at the place of the entry.
Result<fs::RepairReport> PartitionEditor::repair(u32 number, const fs::RepairOptions& options) {
    auto place = partition_bytes(number);
    if (!place.ok()) {
        return place.error();
    }
    return fs::repair_volume(*drive_, place.value().first, place.value().second, options);
}

/// Finds the first partition of the same kind that starts at or after the end.
u64 end_of_space_after(const fs::PartitionLayout& layout, u32 number, u64 end, bool logical) {
    u64 limit = layout.last_usable() + 1;
    for (const auto& other : layout.entries()) {
        if (other.number != number && other.logical == logical && other.first >= end) {
            limit = std::min(limit, other.first);
        }
    }
    const u64 align = std::max<u64>(layout.alignment(), 1);
    const u64 rounded = limit / align * align;
    return rounded > end ? rounded : limit;
}

/// Finds the last partition of the same kind that ends at or before the first sector.
u64 end_of_partition_before(const fs::PartitionLayout& layout, u32 number, u64 first, bool logical) {
    u64 start = layout.first_usable();
    for (const auto& other : layout.entries()) {
        if (other.number != number && other.logical == logical && other.end() <= first) {
            start = std::max(start, other.end());
        }
    }
    return start;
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

/// Uses the name of dc::fs::to_string(), with "no table" for none.
const char* partition_scheme_name(fs::PartitionScheme scheme) noexcept {
    return scheme == fs::PartitionScheme::none ? "no table" : fs::to_string(scheme);
}

/// Gives the fixed list.
std::span<const PartitionSchemeKey> partition_scheme_keys() noexcept {
    return kSchemeKeys;
}

/// Looks for the key in lower case in the list, then in the other names.
Result<fs::PartitionScheme> parse_partition_scheme(std::string_view key) {
    std::string lower = text::ascii_lower(key);
    for (const auto& list :
         {std::span<const PartitionSchemeKey>(kSchemeKeys), std::span<const PartitionSchemeKey>(kSchemeAliases)}) {
        for (const auto& k : list) {
            if (k.key == lower) {
                return k.scheme;
            }
        }
    }
    return fail(ErrorCode::invalid_argument, "Not a partition table type: " + std::string(key) +
                                                 " (gpt, mbr, apple, bsd, sun, sgi, amiga, atari or pc98)");
}

/// Uses the type text of the scheme of the layout (PartitionLayout::type_text()).
std::string layout_entry_type(const fs::PartitionLayout& layout, const fs::LayoutEntry& entry) {
    return layout.type_text(entry);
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
