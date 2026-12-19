// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeckCast authors

#include <deckcast/dub/image_browse.hpp>

#include <deckcast/base/path.hpp>
#include <deckcast/cd/drive.hpp>
#include <deckcast/dub/data_session.hpp>
#include <deckcast/dub/media_state.hpp>
#include <deckcast/dub/sample_bank_volume.hpp>
#include <deckcast/formats/akai_sample.hpp>
#include <deckcast/formats/ensoniq_instrument.hpp>
#include <deckcast/formats/sp12.hpp>
#include <deckcast/fs/adfs.hpp>
#include <deckcast/fs/akai.hpp>
#include <deckcast/fs/amiga.hpp>
#include <deckcast/fs/apple2.hpp>
#include <deckcast/fs/archive.hpp>
#include <deckcast/fs/block_source.hpp>
#include <deckcast/fs/cd_sector.hpp>
#include <deckcast/fs/cpm.hpp>
#include <deckcast/fs/d64.hpp>
#include <deckcast/fs/emu_e4.hpp>
#include <deckcast/fs/ensoniq.hpp>
#include <deckcast/fs/ewf.hpp>
#include <deckcast/fs/exfat_reader.hpp>
#include <deckcast/fs/fat_reader.hpp>
#include <deckcast/fs/hfe.hpp>
#include <deckcast/fs/hfs.hpp>
#include <deckcast/fs/hfsplus.hpp>
#include <deckcast/fs/kryoflux.hpp>
#include <deckcast/fs/msa.hpp>
#include <deckcast/fs/ntfs_reader.hpp>
#include <deckcast/fs/partition.hpp>
#include <deckcast/fs/pc98.hpp>
#include <deckcast/fs/scp.hpp>
#include <deckcast/fs/session_scan.hpp>
#include <deckcast/fs/udf_reader.hpp>

#include <algorithm>
#include <array>
#include <cstring>
#include <fstream>
#include <optional>
#include <set>
#include <system_error>
#include <tuple>
#include <type_traits>
#include <unordered_map>
#include <utility>

namespace dc::dub {

namespace {

/// The sectors that one read of the image takes.
constexpr u32 kRun = 32;

/// The bytes of one read of a file during an extract.
constexpr usize kExtractChunk = usize{1} << 20;

/// A source of the 2048-byte user data of a disc image, where block N is sector (LBA) N. ISO 9660 and UDF give
/// absolute sector numbers, so a volume of a later session must read through this source. A sector of an audio track
/// or outside the tracks (the gap between two sessions) gives zeros.
class DiscUserSource final : public fs::BlockSource {
public:
    /// Makes the source of the sectors 0 to count - 1 of an image.
    DiscUserSource(fs::DiscImage& image, u64 count)
        : image_(image), count_(count), raw_(usize{kRun} * fs::kRawSectorBytes) {}

    /// Gives the size of one block: 2048 bytes.
    [[nodiscard]] u32 block_size() const noexcept override { return fs::kUserSectorBytes; }

    /// Gives the number of blocks.
    [[nodiscard]] u64 block_count() const noexcept override { return count_; }

    /// Reads the user data of count sectors from first.
    Result<void> read(u64 first, u32 count, std::span<u8> out) override {
        if (first + count > count_ || out.size() < usize{count} * fs::kUserSectorBytes) {
            return fail(ErrorCode::invalid_argument, "The read is outside the image");
        }
        const auto& layout = image_.layout();
        for (u32 done = 0; done < count;) {
            const auto lba = static_cast<s32>(first + done);
            const u32 n = std::min(kRun, count - done);
            u8* dst = out.data() + usize{done} * fs::kUserSectorBytes;
            const auto track = layout.track_at(lba);
            const bool data = track && layout.tracks[*track].mode != fs::TrackMode::audio &&
                              lba + static_cast<s32>(n) <= layout.tracks[*track].end;
            if (!data) {
                // One sector at a time where the run crosses a track or leaves the data tracks.
                if (auto r = read_one(lba, dst); !r.ok()) {
                    return r;
                }
                ++done;
                continue;
            }
            if (auto r = image_.read_raw(lba, n, raw_); !r.ok()) {
                return r;
            }
            const usize offset = layout.tracks[*track].mode == fs::TrackMode::mode1 ? 16 : 24;
            for (u32 i = 0; i < n; ++i) {
                std::copy_n(raw_.data() + usize{i} * fs::kRawSectorBytes + offset, fs::kUserSectorBytes,
                            dst + usize{i} * fs::kUserSectorBytes);
            }
            done += n;
        }
        return {};
    }

private:
    /// Reads the user data of one sector, or zeros for a sector that is not in a data track.
    Result<void> read_one(s32 lba, u8* dst) {
        const auto& layout = image_.layout();
        const auto track = layout.track_at(lba);
        if (!track || layout.tracks[*track].mode == fs::TrackMode::audio) {
            std::fill_n(dst, fs::kUserSectorBytes, u8{0});
            return {};
        }
        if (auto r = image_.read_raw(lba, 1, std::span<u8>(raw_.data(), fs::kRawSectorBytes)); !r.ok()) {
            return r;
        }
        const usize offset = layout.tracks[*track].mode == fs::TrackMode::mode1 ? 16 : 24;
        std::copy_n(raw_.data() + offset, fs::kUserSectorBytes, dst);
        return {};
    }

    fs::DiscImage& image_;
    u64 count_;
    std::vector<u8> raw_;
};

/// Splits a path such as "/PHOTOS/2026" into its parts. Empty parts and "." are left out.
std::vector<std::string> split_path(std::string_view path) {
    std::vector<std::string> parts;
    usize at = 0;
    while (at <= path.size()) {
        const usize end = std::min(path.find('/', at), path.size());
        const auto part = path.substr(at, end - at);
        if (!part.empty() && part != ".") {
            parts.emplace_back(part);
        }
        at = end + 1;
    }
    return parts;
}

/// Makes the browser entry of a file system entry.
BrowseEntry to_browse_entry(const fs::Entry& e) {
    BrowseEntry b;
    b.name = e.name;
    b.folder = e.folder;
    b.hidden = e.hidden;
    b.size = e.folder ? 0 : e.size;
    b.modified = e.modified;
    b.link = e.link;
    b.mode = e.mode;
    return b;
}

/// Gives the browser file system of a FAT type.
BrowseFileSystem fat_file_system(fs::FatType type) noexcept {
    switch (type) {
        case fs::FatType::fat12: return BrowseFileSystem::fat12;
        case fs::FatType::fat16: return BrowseFileSystem::fat16;
        case fs::FatType::fat32: return BrowseFileSystem::fat32;
    }
    return BrowseFileSystem::fat32;
}

/// Tells if a source has an HFS+ or HFSX volume header at byte 1024. A volume in a GPT or MBR partition is not at the
/// start: the browser lists the partitions for it.
bool hfsplus_at_start(fs::BlockSource& source) {
    std::array<u8, 2> signature{};
    if (source.block_count() * source.block_size() < 1536 || !source.read_bytes(1024, signature).ok()) {
        return false;
    }
    return signature[0] == 'H' && (signature[1] == '+' || signature[1] == 'X');
}

/// Finds the file system at the start of a partition from its boot sector and its HFS volume header: exFAT, NTFS, FAT,
/// HFS, HFS+ and HFSX. The flag tells if the browser opens it. Gives an empty name when no file system is known.
std::pair<std::string, bool> partition_file_system(fs::BlockSource& part) {
    std::array<u8, 1536> head{};
    const u64 size = part.block_count() * part.block_size();
    if (size < 512 || !part.read_bytes(0, std::span<u8>(head).first(size < head.size() ? 512 : head.size())).ok()) {
        return {"", false};
    }
    if (std::memcmp(head.data() + 3, "EXFAT   ", 8) == 0) {
        return {"exFAT", fs::open_exfat(part).ok()};
    }
    if (std::memcmp(head.data() + 3, "NTFS    ", 8) == 0) {
        return {"NTFS", fs::open_ntfs(part).ok()};
    }
    if (fs::has_fat(part)) {
        auto fat = fs::open_fat(part);
        if (fat.ok()) {
            return {fs::to_string(fat.value().info().type), true};
        }
    }
    if (size >= head.size()) {
        if (head[1024] == 'H' && (head[1025] == '+' || head[1025] == 'X')) {
            return {head[1025] == 'X' ? "HFSX" : "HFS+", fs::open_hfsplus(part).ok()};
        }
        if (head[1024] == 'B' && head[1025] == 'D') {
            // An HFS volume can wrap an HFS+ volume (TN1150 "HFS Wrapper").
            if (fs::has_hfsplus(part)) {
                return {"HFS+", fs::open_hfsplus(part).ok()};
            }
            return {"HFS", fs::has_hfs(part)};
        }
    }
    return {"", false};
}

/// The node ID of the root folder of an archive.
constexpr u64 kArchiveRoot = ~u64{0};
/// The bit of the node ID of the AppleDouble file ("._name") of the resource fork of an archive entry.
constexpr u64 kForkTwin = u64{1} << 32;
/// The bytes of the AppleDouble header of a resource fork: the header, two entries and the Finder info.
constexpr usize kAppleDoubleHeader = 26 + 2 * 12 + 32;

/// Makes the AppleDouble header (version 2) of a Macintosh file: the Finder info, then the resource fork, which comes
/// after the header.
std::array<u8, kAppleDoubleHeader> apple_double_header(const fs::ArchiveEntry& e) {
    std::array<u8, kAppleDoubleHeader> h{};
    /// Writes a big-endian 32-bit value.
    const auto put32 = [&h](usize at, u32 v) {
        for (usize i = 0; i < 4; ++i) {
            h[at + i] = static_cast<u8>(v >> (24 - 8 * i));
        }
    };
    put32(0, 0x00051607);
    put32(4, 0x00020000);
    h[25] = 2;
    put32(26, 9);  // Finder info
    put32(30, 50);
    put32(34, 32);
    put32(38, 2);  // Resource fork
    put32(42, static_cast<u32>(kAppleDoubleHeader));
    put32(46, static_cast<u32>(e.resource_size));
    std::copy_n(e.mac_type.begin(), std::min<usize>(4, e.mac_type.size()), h.begin() + 50);
    std::copy_n(e.mac_creator.begin(), std::min<usize>(4, e.mac_creator.size()), h.begin() + 54);
    h[58] = static_cast<u8>(e.finder_flags >> 8);
    h[59] = static_cast<u8>(e.finder_flags);
    return h;
}

/// Tells if the name of a file says that it is a TAR archive in a compressed file, which the browser opens as an
/// archive and not as a compressed disc image.
bool compressed_tar_name(const std::filesystem::path& file) {
    std::string name = path_to_utf8(file.filename());
    std::transform(name.begin(), name.end(), name.begin(),
                   [](char c) { return static_cast<char>(c >= 'A' && c <= 'Z' ? c + 32 : c); });
    for (const std::string_view ext : {".tgz", ".tbz2", ".tbz", ".txz", ".tlz", ".tzst"}) {
        if (name.ends_with(ext)) {
            return true;
        }
    }
    return name.find(".tar.") != std::string::npos;
}

/// Orders entries: folders first, then by name.
bool entry_before(const fs::Entry& a, const fs::Entry& b) {
    if (a.folder != b.folder) {
        return a.folder;
    }
    return a.name < b.name;
}

}  // namespace

namespace {
/// The files and folders of an archive as a file system volume. A Macintosh file with a resource fork also gets a
/// hidden AppleDouble twin ("._name") that holds the fork, as macOS writes on volumes that have no forks.
class ArchiveVolume final : public fs::Volume {
public:
    /// Makes the volume of an open archive and finds the folder of each entry.
    explicit ArchiveVolume(std::unique_ptr<fs::Archive> archive) : archive_(std::move(archive)) {
        root_.folder = true;
        root_.id = kArchiveRoot;
        const auto& entries = archive_->entries();
        // The folder of each entry: its path without the last part, or the root (the last list).
        children_.assign(entries.size() + 1, {});
        std::unordered_map<std::string_view, usize> folders;
        for (usize i = 0; i < entries.size(); ++i) {
            if (entries[i].folder) {
                folders.emplace(entries[i].path, i);
            }
        }
        for (usize i = 0; i < entries.size(); ++i) {
            const std::string_view path = entries[i].path;
            const auto slash = path.rfind('/');
            usize parent = entries.size();
            if (slash != std::string_view::npos) {
                if (const auto it = folders.find(path.substr(0, slash)); it != folders.end()) {
                    parent = it->second;
                }
            }
            children_[parent].push_back(i);
        }
    }

    /// Lists the entries of a folder of the archive, each followed by its AppleDouble twin when it has a fork.
    [[nodiscard]] Result<std::vector<fs::Entry>> list(const fs::Entry& folder) override {
        const usize at = folder.id == kArchiveRoot ? children_.size() - 1 : static_cast<usize>(folder.id);
        if (!folder.folder || at >= children_.size()) {
            return fail(ErrorCode::invalid_argument, "The entry is not a folder of the archive");
        }
        std::vector<fs::Entry> out;
        for (const usize i : children_[at]) {
            out.push_back(entry(i, false));
            if (archive_->entries()[i].resource_size > 0) {
                out.push_back(entry(i, true));
            }
        }
        return out;
    }

    /// Reads bytes of a file, or of the AppleDouble twin: the header, then the resource fork.
    [[nodiscard]] Result<usize> read(const fs::Entry& file, u64 offset, std::span<u8> out) override {
        const auto index = static_cast<usize>(file.id & (kForkTwin - 1));
        if ((file.id & kForkTwin) == 0) {
            return archive_->read(index, offset, out);
        }
        usize done = 0;
        if (offset < kAppleDoubleHeader) {
            const auto header = apple_double_header(archive_->entries()[index]);
            done = std::min<usize>(out.size(), kAppleDoubleHeader - static_cast<usize>(offset));
            std::copy_n(header.begin() + static_cast<std::ptrdiff_t>(offset), done, out.begin());
        }
        if (done == out.size()) {
            return done;
        }
        auto n =
            archive_->read(index, offset + done - kAppleDoubleHeader, out.subspan(done), fs::ArchiveFork::resource);
        if (!n.ok()) {
            return n.error();
        }
        return done + n.value();
    }

private:
    /// Gives the file system entry of an archive entry. twin gives the AppleDouble file of its resource fork.
    [[nodiscard]] fs::Entry entry(usize index, bool twin) const {
        const fs::ArchiveEntry& a = archive_->entries()[index];
        fs::Entry e;
        const auto slash = a.path.rfind('/');
        e.name = slash == std::string::npos ? a.path : a.path.substr(slash + 1);
        e.folder = a.folder;
        e.hidden = (a.finder_flags & 0x4000) != 0;
        e.size = a.size;
        e.modified = a.modified;
        e.link = a.link;
        e.mode = a.mode;
        e.id = index;
        if (twin) {
            e.name = "._" + e.name;
            e.hidden = true;
            e.size = kAppleDoubleHeader + a.resource_size;
            e.link.clear();
            e.id = index | kForkTwin;
        }
        return e;
    }

    std::unique_ptr<fs::Archive> archive_;
    std::vector<std::vector<usize>> children_;  // The entries in each folder, by entry index. The last is the root.
};

/// Moves an open volume of any file system to the heap, as the one volume of a browser.
template <class V>
std::unique_ptr<fs::Volume> own(V&& volume) {
    return std::make_unique<std::remove_cvref_t<V>>(std::forward<V>(volume));
}

/// The largest Ensoniq file that the browser opens as an instrument (an ASR SCSI disk can hold large files).
constexpr u64 kMaxInstrumentBytes = 64ULL << 20U;

/// Reads the next part of a split Ensoniq file: the name, the type and the multi-file index of the part. It gives
/// nothing when no part is found.
using EnsoniqPartReader = std::function<std::optional<std::vector<u8>>(const std::string& name, u8 type, u8 part)>;

/// The most parts of a split Ensoniq instrument that the browser joins.
constexpr u8 kMaxInstrumentParts = 16;

/// Opens an EPS, EPS-16 Plus or ASR instrument file of an Ensoniq volume as a sample bank, or gives nullptr for any
/// other file. When the instrument is the first part of a split instrument, it adds the next parts that next_part
/// finds. When a part is not found, it opens the parts that it has (the wavesamples that are fully in them).
std::unique_ptr<formats::SampleBank> open_ensoniq_bank(fs::Volume& volume, const fs::Entry& file,
                                                       const EnsoniqPartReader& next_part) {
    auto* ensoniq = dynamic_cast<fs::EnsoniqVolume*>(&volume);
    if (ensoniq == nullptr || ensoniq->info().family != fs::EnsoniqFamily::eps || file.size > kMaxInstrumentBytes) {
        return nullptr;
    }
    auto info = ensoniq->file_info(file);
    if (!info.ok() || info.value().type != formats::kEnsoniqInstrumentType || info.value().number > 1) {
        return nullptr;
    }
    std::vector<u8> data(static_cast<usize>(file.size));
    auto n = volume.read(file, 0, data);
    if (!n.ok()) {
        return nullptr;
    }
    data.resize(n.value());
    auto instrument = formats::open_ensoniq_instrument(data, formats::EnsoniqParts::allow_first_part);
    // A file with the multi-file index 1 is the first part. Read the next parts until the instrument is whole.
    for (u8 part = 2; instrument.ok() && !instrument.value().complete() && info.value().number == 1 && next_part &&
                      part <= kMaxInstrumentParts;
         ++part) {
        auto more = next_part(file.name, info.value().type, part);
        if (!more || data.size() + more->size() > kMaxInstrumentBytes) {
            break;
        }
        data.insert(data.end(), more->begin(), more->end());
        auto joined = formats::open_ensoniq_instrument(data, formats::EnsoniqParts::allow_first_part);
        if (!joined.ok()) {
            break;
        }
        instrument = std::move(joined);
    }
    if (!instrument.ok()) {
        return nullptr;
    }
    return std::make_unique<formats::EnsoniqInstrument>(std::move(instrument.value()));
}

/// Gives the sample family of an Akai file type: "S" (S900), "s" (S1000) or F3h (S3000), or nothing for another type.
std::optional<formats::AkaiSampleFamily> akai_sample_family(u8 type) noexcept {
    constexpr u8 kS3000Sample = 0xF3;
    switch (type) {
        case 'S': return formats::AkaiSampleFamily::s900;
        case 's': return formats::AkaiSampleFamily::s1000;
        case kS3000Sample: return formats::AkaiSampleFamily::s3000;
        default: return std::nullopt;
    }
}

/// Opens a sample file of an Akai volume as a bank of one sample, or gives nullptr for any other file.
std::unique_ptr<formats::SampleBank> open_akai_bank(fs::Volume& volume, const fs::Entry& file) {
    auto* akai = dynamic_cast<fs::AkaiVolume*>(&volume);
    if (akai == nullptr) {
        return nullptr;
    }
    auto type = akai->file_type(file);
    const auto family = type.ok() ? akai_sample_family(type.value()) : std::nullopt;
    if (!family) {
        return nullptr;
    }
    std::vector<u8> data(static_cast<usize>(file.size));
    auto n = volume.read(file, 0, data);
    if (!n.ok()) {
        return nullptr;
    }
    data.resize(n.value());
    auto sample = formats::open_akai_sample(std::move(data), *family);
    if (!sample.ok()) {
        return nullptr;
    }
    return std::make_unique<formats::AkaiSample>(std::move(sample.value()));
}

/// Gives the deleted files of a FAT, exFAT or NTFS volume, or nothing for other file systems.
std::optional<Result<std::vector<fs::RecoveredFile>>> deleted_files(fs::Volume& volume) {
    if (auto* fat = dynamic_cast<fs::FatVolume*>(&volume)) {
        return fat->deleted();
    }
    if (auto* exfat = dynamic_cast<fs::ExfatVolume*>(&volume)) {
        return exfat->deleted();
    }
    if (auto* ntfs = dynamic_cast<fs::NtfsVolume*>(&volume)) {
        return ntfs->deleted();
    }
    return std::nullopt;
}

/// Gives the free space of the volume, or nothing for a file system without a map of its free space.
std::optional<Result<std::vector<fs::Extent>>> free_space(fs::Volume& volume) {
    auto space = volume.free_space();
    if (!space.ok() && space.error().code == ErrorCode::unsupported) {
        return std::nullopt;
    }
    return space;
}

/// Gives the parts of byte ranges that are inside the free ranges. Both lists are sorted and do not overlap.
std::vector<fs::Extent> inside_free(const std::vector<fs::Extent>& ranges, const std::vector<fs::Extent>& free) {
    std::vector<fs::Extent> out;
    usize j = 0;
    for (const auto& r : ranges) {
        const u64 end = r.block + r.length;
        while (j < free.size() && free[j].block + free[j].length <= r.block) {
            ++j;
        }
        for (usize k = j; k < free.size() && free[k].block < end; ++k) {
            const u64 from = std::max(r.block, free[k].block);
            const u64 to = std::min(end, free[k].block + free[k].length);
            if (to > from) {
                out.push_back({from, to - from});
            }
        }
    }
    return out;
}

/// Sorts byte ranges and joins the ranges that touch or overlap.
void join_ranges(std::vector<fs::Extent>& ranges) {
    std::sort(ranges.begin(), ranges.end(), [](const fs::Extent& a, const fs::Extent& b) { return a.block < b.block; });
    std::vector<fs::Extent> out;
    for (const auto& r : ranges) {
        if (!out.empty() && r.block <= out.back().block + out.back().length) {
            out.back().length = std::max(out.back().length, r.block + r.length - out.back().block);
        } else if (r.length != 0) {
            out.push_back(r);
        }
    }
    ranges = std::move(out);
}

/// Moves the byte offsets of a plan from the volume to the disk.
fs::ErasePlan on_disk(fs::ErasePlan plan, u64 offset) {
    for (auto& r : plan.data) {
        r.block += offset;
    }
    for (auto& p : plan.remove) {
        p.offset += offset;
    }
    return plan;
}
}  // namespace

/// Gives the name of a file system.
const char* to_string(BrowseFileSystem file_system) noexcept {
    switch (file_system) {
        case BrowseFileSystem::iso9660: return "ISO 9660";
        case BrowseFileSystem::joliet: return "Joliet";
        case BrowseFileSystem::rock_ridge: return "Rock Ridge";
        case BrowseFileSystem::udf: return "UDF";
        case BrowseFileSystem::hfs: return "HFS";
        case BrowseFileSystem::hfsplus: return "HFS+";
        case BrowseFileSystem::logical: return "EnCase logical evidence";
        case BrowseFileSystem::fat12: return "FAT12";
        case BrowseFileSystem::fat16: return "FAT16";
        case BrowseFileSystem::fat32: return "FAT32";
        case BrowseFileSystem::ntfs: return "NTFS";
        case BrowseFileSystem::exfat: return "exFAT";
        case BrowseFileSystem::ensoniq: return "Ensoniq";
        case BrowseFileSystem::d64: return "Commodore 1541";
        case BrowseFileSystem::emu_e4: return "E-mu E4";
        case BrowseFileSystem::akai: return "Akai";
        case BrowseFileSystem::cpm: return "CP/M";
        case BrowseFileSystem::amiga: return "Amiga";
        case BrowseFileSystem::apple2: return "Apple II";
        case BrowseFileSystem::adfs: return "Acorn ADFS";
        case BrowseFileSystem::sp12: return "E-mu SP-12";
        case BrowseFileSystem::archive: return "Archive";
    }
    return "ISO 9660";
}

/// Replaces the parts of a name that are not safe in a path.
std::string safe_file_name(std::string_view name) {
    if (name.empty() || name == "." || name == "..") {
        return "_";
    }
    std::string out(name);
    for (char& c : out) {
        const auto u = static_cast<unsigned char>(c);
        if (u < 0x20 || c == '/' || c == '\\' || c == ':' || c == '*' || c == '?' || c == '"' || c == '<' || c == '>' ||
            c == '|') {
            c = '_';
        }
    }
    return out;
}

/// Makes an empty browser.
ImageBrowser::ImageBrowser() = default;

/// Closes the volume, then the source, then the image.
ImageBrowser::~ImageBrowser() {
    volume_.reset();
    part_.reset();
    source_.reset();
    image_.reset();
}

/// Finds the entry of a path: "/" gives the root folder.
Result<fs::Entry> ImageBrowser::find(std::string_view path) {
    const auto parts = split_path(path);
    fs::Entry at = volume_->root();
    for (const auto& part : parts) {
        if (!at.folder) {
            return fail(ErrorCode::not_found, std::string(path) + " is not in the image");
        }
        auto items = list_entry(at);
        if (!items.ok()) {
            return items.error();
        }
        const auto it = std::find_if(items.value().begin(), items.value().end(),
                                     [&part](const fs::Entry& e) { return e.name == part; });
        if (it == items.value().end()) {
            return fail(ErrorCode::not_found, std::string(path) + " is not in the image");
        }
        at = *it;
    }
    return at;
}

/// Lists a folder entry through the open volume.
Result<std::vector<fs::Entry>> ImageBrowser::list_entry(const fs::Entry& folder) {
    return volume_->list(folder);
}

/// Reads a file entry through the open volume.
Result<usize> ImageBrowser::read_entry(const fs::Entry& file, u64 offset, std::span<u8> out) {
    return volume_->read(file, offset, out);
}

/// Lists a folder, folders first.
Result<std::vector<BrowseEntry>> ImageBrowser::list(std::string_view path) {
    auto folder = find(path);
    if (!folder.ok()) {
        return folder.error();
    }
    if (!folder.value().folder) {
        return fail(ErrorCode::invalid_argument, std::string(path) + " is a file, not a folder");
    }
    auto items = list_entry(folder.value());
    if (!items.ok()) {
        return items.error();
    }
    std::sort(items.value().begin(), items.value().end(), entry_before);
    std::vector<BrowseEntry> out;
    out.reserve(items.value().size());
    for (const auto& e : items.value()) {
        out.push_back(to_browse_entry(e));
    }
    return out;
}

/// Gives the entry of a path.
Result<BrowseEntry> ImageBrowser::stat(std::string_view path) {
    auto e = find(path);
    if (!e.ok()) {
        return e.error();
    }
    return to_browse_entry(e.value());
}

/// Reads bytes of a file.
Result<usize> ImageBrowser::read(std::string_view path, u64 offset, std::span<u8> out) {
    auto e = find(path);
    if (!e.ok()) {
        return e.error();
    }
    if (e.value().folder) {
        return fail(ErrorCode::invalid_argument, std::string(path) + " is a folder");
    }
    return read_entry(e.value(), offset, out);
}

/// Writes a file or a folder tree into a folder.
Result<ExtractReport> ImageBrowser::extract(std::string_view path, const std::filesystem::path& to,
                                            const ExtractProgress& progress, const std::atomic<bool>* cancel) {
    auto top = find(path);
    if (!top.ok()) {
        return top.error();
    }
    // The work: each entry with its path in the image and its path below "to".
    struct Item {
        fs::Entry entry;
        std::string image_path;
        std::filesystem::path out;
    };
    const auto parts = split_path(path);
    const std::string top_name = parts.empty() ? std::string() : parts.back();
    std::vector<Item> items;
    ExtractReport report;
    u64 total = 0;
    // The root folder writes its contents into "to"; another entry writes itself into "to".
    const auto top_out = parts.empty() ? to : to / path_from_utf8(safe_file_name(top_name));
    std::vector<Item> stack{{top.value(), parts.empty() ? std::string("/") : std::string(path), top_out}};
    while (!stack.empty()) {
        auto item = std::move(stack.back());
        stack.pop_back();
        if (item.entry.folder) {
            auto children = list_entry(item.entry);
            if (!children.ok()) {
                report.failed.push_back(item.image_path + ": " + children.error().message);
            } else {
                std::sort(children.value().begin(), children.value().end(), entry_before);
                for (auto it = children.value().rbegin(); it != children.value().rend(); ++it) {
                    const auto base = item.image_path == "/" ? std::string() : item.image_path;
                    stack.push_back({*it, base + "/" + it->name, item.out / path_from_utf8(safe_file_name(it->name))});
                }
            }
        } else if (item.entry.link.empty()) {
            total += item.entry.size;
        }
        items.push_back(std::move(item));
    }

    std::vector<u8> buffer(kExtractChunk);
    u64 done = 0;
    std::error_code ec;
    for (const auto& item : items) {
        if (cancel != nullptr && cancel->load()) {
            return fail(ErrorCode::conflict, "The extract was cancelled");
        }
        if (item.entry.folder) {
            std::filesystem::create_directories(item.out, ec);
            if (ec) {
                return fail(ErrorCode::io, "Cannot make the folder " + path_to_utf8(item.out) + ": " + ec.message());
            }
            ++report.folders;
            continue;
        }
        std::filesystem::create_directories(item.out.parent_path(), ec);
        std::ofstream file(item.out, std::ios::binary | std::ios::trunc);
        if (!file) {
            return fail(ErrorCode::io, "Cannot write " + path_to_utf8(item.out));
        }
        if (!item.entry.link.empty()) {
            file << item.entry.link;
            ++report.links;
            continue;
        }
        if (progress) {
            progress(done, total, item.image_path);
        }
        bool failed = false;
        for (u64 at = 0; at < item.entry.size;) {
            if (cancel != nullptr && cancel->load()) {
                file.close();
                std::filesystem::remove(item.out, ec);
                return fail(ErrorCode::conflict, "The extract was cancelled");
            }
            auto n = read_entry(item.entry, at, buffer);
            if (!n.ok() || n.value() == 0) {
                report.failed.push_back(item.image_path + ": " +
                                        (n.ok() ? std::string("the file ends before its size") : n.error().message));
                failed = true;
                break;
            }
            file.write(reinterpret_cast<const char*>(buffer.data()), static_cast<std::streamsize>(n.value()));
            if (!file) {
                return fail(ErrorCode::io, "Cannot write " + path_to_utf8(item.out));
            }
            at += n.value();
            done += n.value();
            report.bytes += n.value();
            if (progress) {
                progress(done, total, item.image_path);
            }
        }
        if (!failed) {
            ++report.files;
        }
    }
    if (progress) {
        progress(total, total, {});
    }
    return report;
}

namespace {

/// Gives the folder of the extract for a recovered file: "Session N", "Lost files" or "Deleted files".
std::string recovered_folder(const fs::RecoveredFile& f) {
    switch (f.kind) {
        case fs::RecoveredKind::earlier_session: return "Session " + std::to_string(f.session);
        case fs::RecoveredKind::lost: return "Lost files";
        case fs::RecoveredKind::deleted: break;
    }
    return "Deleted files";
}

/// Gives the entry of the list for a recovered file.
RecoveredEntry to_recovered_entry(const fs::RecoveredFile& f) {
    RecoveredEntry e;
    e.path = f.path;
    e.folder = f.entry.folder;
    e.size = f.entry.size;
    e.modified = f.entry.modified;
    e.kind = f.kind;
    e.confidence = f.confidence;
    e.name_guessed = f.name_guessed;
    e.session = f.session;
    e.replaced = f.replaced;
    e.offset = f.entry.extents.empty() ? 0 : f.entry.extents.front().block;
    return e;
}

/// Gives a path that does not exist yet: the path, or the path with " (2)", " (3)" and more before the extension.
std::filesystem::path free_path(const std::filesystem::path& path) {
    std::error_code ec;
    if (!std::filesystem::exists(path, ec)) {
        return path;
    }
    const auto stem = path_to_utf8(path.stem());
    const auto ext = path_to_utf8(path.extension());
    for (int n = 2;; ++n) {
        auto other = path.parent_path() / path_from_utf8(stem + " (" + std::to_string(n) + ")" + ext);
        if (!std::filesystem::exists(other, ec)) {
            return other;
        }
    }
}

}  // namespace

/// Runs the deleted-file scan of the volume, the search for lost files in its free space, and the session scan of
/// the disc, as the options ask.
Result<RecoverReport> ImageBrowser::find_recoverable(const RecoverScan& scan, const std::atomic<bool>* cancel) {
    recovered_.clear();
    recovered_source_ = nullptr;
    RecoverReport report;
    std::vector<fs::RecoveredFile> items;  // Kept in the browser only when all scans end.
    const auto stopped = [&] { return cancel != nullptr && cancel->load(); };
    fs::BlockSource* source = part_ ? part_.get() : source_.get();
    const std::string name = to_string(info_.file_system);
    if (scan.deleted) {
        auto found = deleted_files(*volume_);
        if (!found) {
            report.skipped.push_back("Deleted files: Dub finds them on FAT, exFAT and NTFS, not on " + name);
        } else if (!found->ok()) {
            return found->error();
        } else {
            for (auto& f : found->value()) {
                items.push_back(std::move(f));
            }
        }
    }
    if (stopped()) {
        return fail(ErrorCode::conflict, "The scan was cancelled");
    }
    if (scan.lost) {
        auto space = free_space(*volume_);
        if (!space) {
            report.skipped.push_back("Lost files: Dub searches the free space of FAT, exFAT and NTFS, not of " + name);
        } else if (!space->ok()) {
            return space->error();
        } else {
            auto found = fs::find_lost_files(*source, space->value());
            if (!found.ok()) {
                return found.error();
            }
            for (auto& f : found.value()) {
                items.push_back(std::move(f));
            }
        }
    }
    if (stopped()) {
        return fail(ErrorCode::conflict, "The scan was cancelled");
    }
    if (scan.sessions) {
        if (dynamic_cast<fs::IsoVolume*>(volume_.get()) == nullptr || !source_ ||
            source_->block_size() != fs::kUserSectorBytes) {
            report.skipped.push_back("Earlier sessions: Dub reads them on ISO 9660 discs, not on " + name);
        } else {
            fs::SessionScanOptions options;
            options.full_scan = scan.full_scan;
            auto volumes = fs::find_session_volumes(*source_, session_starts_, options);
            if (!volumes.ok()) {
                return volumes.error();
            }
            report.sessions = static_cast<int>(volumes.value().size());
            auto found = fs::earlier_session_files(*source_, volumes.value());
            if (!found.ok()) {
                return found.error();
            }
            for (auto& f : found.value()) {
                items.push_back(std::move(f));
            }
            source = source_.get();
        }
    }
    recovered_ = std::move(items);
    recovered_source_ = source;
    report.entries.reserve(recovered_.size());
    for (const auto& f : recovered_) {
        report.entries.push_back(to_recovered_entry(f));
    }
    return report;
}

/// Reads a recovered file through its extents.
Result<usize> ImageBrowser::read_recovered(usize index, u64 offset, std::span<u8> out) {
    if (index >= recovered_.size() || recovered_source_ == nullptr) {
        return fail(ErrorCode::invalid_argument, "No recovered file has this number");
    }
    return fs::read_recovered(*recovered_source_, recovered_[index], offset, out);
}

/// A whole disk, or a plain disk image file, with FAT, exFAT or NTFS open.
bool ImageBrowser::can_erase() const noexcept {
    switch (info_.file_system) {
        case BrowseFileSystem::fat12:
        case BrowseFileSystem::fat16:
        case BrowseFileSystem::fat32:
        case BrowseFileSystem::exfat:
        case BrowseFileSystem::ntfs: return plain_disk_ && volume_ != nullptr;
        default: return false;
    }
}

/// The offset of the open partition in the table, or 0 for a volume on the whole disk.
u64 ImageBrowser::volume_offset() const noexcept {
    if (!part_) {
        return 0;
    }
    for (const auto& p : info_.partitions) {
        if (p.number == info_.partition) {
            return p.offset;
        }
    }
    return 0;
}

/// The blocks of the open partition, or of the whole source.
u64 ImageBrowser::volume_bytes() const noexcept {
    const fs::BlockSource* own = part_ ? part_.get() : source_.get();
    return own == nullptr ? 0 : own->block_count() * own->block_size();
}

/// Lets the file system make the plan, and moves it to the disk.
Result<fs::ErasePlan> ImageBrowser::plan_erase(const std::vector<std::string>& paths) {
    if (!can_erase()) {
        return fail(ErrorCode::unsupported,
                    "Dub erases files only on FAT, exFAT and NTFS of a USB drive, a memory "
                    "card or a raw disk image, not on " +
                        std::string(to_string(info_.file_system)) + " here");
    }
    auto plan = volume_->erase_plan(paths);
    if (!plan.ok()) {
        return plan.error();
    }
    return on_disk(std::move(plan.value()), volume_offset());
}

/// Takes the byte ranges of the recovered files that are still free: a cluster that a live file uses again is never
/// in the plan.
Result<fs::ErasePlan> ImageBrowser::plan_recovered_erase(const std::vector<usize>& indexes) {
    fs::BlockSource* own = part_ ? part_.get() : source_.get();
    if (!can_erase() || recovered_source_ != own) {
        return fail(ErrorCode::unsupported,
                    "Dub writes over deleted and lost files of FAT, exFAT and NTFS on a USB "
                    "drive, a memory card or a raw disk image");
    }
    auto space = volume_->free_space();
    if (!space.ok()) {
        return space.error();
    }
    fs::ErasePlan plan;
    for (const usize index : indexes) {
        if (index >= recovered_.size()) {
            return fail(ErrorCode::invalid_argument, "No recovered file has this number");
        }
        const auto& item = recovered_[index];
        if (item.entry.folder) {
            ++plan.folders;
        } else {
            ++plan.files;
            plan.bytes += item.entry.size;
        }
        if (item.entry.extents.empty()) {
            if (!item.entry.data.empty()) {
                plan.kept.push_back(item.path + ": the data is in its record");
            }
            continue;
        }
        std::vector<fs::Extent> ranges = item.entry.extents;
        join_ranges(ranges);
        u64 want = 0;
        for (const auto& r : ranges) {
            want += r.length;
        }
        auto free = inside_free(ranges, space.value());
        u64 got = 0;
        for (const auto& r : free) {
            got += r.length;
            plan.data.push_back(r);
        }
        if (got < want) {
            plan.kept.push_back(item.path + ": other files use some of its clusters now");
        }
    }
    join_ranges(plan.data);
    return on_disk(std::move(plan), volume_offset());
}

/// Takes all free clusters of the volume.
Result<fs::ErasePlan> ImageBrowser::plan_free_space_erase() {
    if (!can_erase()) {
        return fail(ErrorCode::unsupported,
                    "Dub writes over the free space of FAT, exFAT and NTFS on a USB drive, a "
                    "memory card or a raw disk image");
    }
    auto space = volume_->free_space();
    if (!space.ok()) {
        return space.error();
    }
    fs::ErasePlan plan;
    plan.data = std::move(space.value());
    return on_disk(std::move(plan), volume_offset());
}

/// Writes each selected recovered file below the folder of its kind.
Result<ExtractReport> ImageBrowser::extract_recovered(const std::vector<usize>& indexes,
                                                      const std::filesystem::path& to, const ExtractProgress& progress,
                                                      const std::atomic<bool>* cancel) {
    ExtractReport report;
    u64 total = 0;
    for (const usize i : indexes) {
        if (i >= recovered_.size()) {
            return fail(ErrorCode::invalid_argument, "No recovered file has this number");
        }
        if (!recovered_[i].entry.folder) {
            total += recovered_[i].entry.size;
        }
    }
    std::vector<u8> buffer(kExtractChunk);
    u64 done = 0;
    std::error_code ec;
    for (const usize i : indexes) {
        const auto& f = recovered_[i];
        if (f.entry.folder) {
            continue;
        }
        if (cancel != nullptr && cancel->load()) {
            return fail(ErrorCode::conflict, "The extract was cancelled");
        }
        std::filesystem::path out = to / path_from_utf8(recovered_folder(f));
        for (const auto& part : split_path(f.path)) {
            out /= path_from_utf8(safe_file_name(part));
        }
        std::filesystem::create_directories(out.parent_path(), ec);
        if (ec) {
            return fail(ErrorCode::io,
                        "Cannot make the folder " + path_to_utf8(out.parent_path()) + ": " + ec.message());
        }
        out = free_path(out);
        std::ofstream file(out, std::ios::binary | std::ios::trunc);
        if (!file) {
            return fail(ErrorCode::io, "Cannot write " + path_to_utf8(out));
        }
        if (progress) {
            progress(done, total, f.path);
        }
        bool failed = false;
        for (u64 at = 0; at < f.entry.size;) {
            if (cancel != nullptr && cancel->load()) {
                file.close();
                std::filesystem::remove(out, ec);
                return fail(ErrorCode::conflict, "The extract was cancelled");
            }
            auto n = read_recovered(i, at, buffer);
            if (!n.ok() || n.value() == 0) {
                report.failed.push_back(f.path + ": " +
                                        (n.ok() ? std::string("the file ends before its size") : n.error().message));
                failed = true;
                break;
            }
            file.write(reinterpret_cast<const char*>(buffer.data()), static_cast<std::streamsize>(n.value()));
            if (!file) {
                return fail(ErrorCode::io, "Cannot write " + path_to_utf8(out));
            }
            at += n.value();
            done += n.value();
            report.bytes += n.value();
            if (progress) {
                progress(done, total, f.path);
            }
        }
        if (!failed) {
            ++report.files;
        }
    }
    if (progress) {
        progress(total, total, {});
    }
    return report;
}

/// Opens an archive when the file is no disc image, or when its name says that it is a compressed TAR. Else it opens
/// the image, and an archive when the image has no file system that the browser reads (for example a ZIP file of
/// documents, which core can also read as a compressed image).
Result<std::unique_ptr<ImageBrowser>> open_image_browser(const std::filesystem::path& image,
                                                         const BrowseOptions& options) {
    if (auto floppy = ImageBrowser::open_floppy_browser(image, options);
        floppy.ok() || floppy.error().code != ErrorCode::not_found) {
        if (floppy.ok()) {
            floppy.value()->image_path_ = image;
        }
        return floppy;
    }
    const auto format = fs::detect_image_format(image);
    const bool archive = fs::looks_like_archive(image);
    if (archive && (format == fs::ImageFormat::unknown || compressed_tar_name(image))) {
        return ImageBrowser::open_archive_browser(image, options);
    }
    auto opened = ImageBrowser::open_disc_browser(image, format, options);
    if (!opened.ok() && archive && opened.error().code != ErrorCode::invalid_argument) {
        auto files = ImageBrowser::open_archive_browser(image, options);
        if (files.ok()) {
            return files;
        }
    }
    if (opened.ok()) {
        opened.value()->image_path_ = image;
    }
    return opened;
}

namespace {

/// Tells if the file name ends with ".d64" (any case).
bool d64_name(const std::filesystem::path& file) {
    std::string ext = path_to_utf8(file.extension());
    for (char& c : ext) {
        if (c >= 'A' && c <= 'Z') {
            c = static_cast<char>(c - 'A' + 'a');
        }
    }
    return ext == ".d64";
}

/// Tells if a file is an ADF image: the name ends with ".adf" (any case), or the file has the size of an Amiga
/// floppy and starts with "DOS".
bool adf_file(const std::filesystem::path& file) {
    std::string ext = path_to_utf8(file.extension());
    for (char& c : ext) {
        if (c >= 'A' && c <= 'Z') {
            c = static_cast<char>(c - 'A' + 'a');
        }
    }
    if (ext == ".adf") {
        return true;
    }
    std::error_code ec;
    const auto size = std::filesystem::file_size(file, ec);
    if (ec || (size != fs::kAdfDoubleDensityBytes && size != fs::kAdfHighDensityBytes)) {
        return false;
    }
    std::ifstream in(file, std::ios::binary);
    std::array<char, 3> mark{};
    return in.read(mark.data(), 3) && mark[0] == 'D' && mark[1] == 'O' && mark[2] == 'S';
}

/// Tells if the file has a size that an SP-12 dump can have: a D64 image of 35 tracks and up to the size of a D64 image
/// of 40 tracks with error bytes.
bool sp12_size(const std::filesystem::path& file) {
    std::error_code ec;
    const auto size = std::filesystem::file_size(file, ec);
    return !ec && size >= formats::kSp12DiskBytes && size <= 197376;
}

/// Tells if the file has the size of a D64 image (35 or 40 tracks, with or without error bytes). Some collections
/// name D64 images ".img".
bool d64_size(const std::filesystem::path& file) {
    std::error_code ec;
    const auto size = std::filesystem::file_size(file, ec);
    return !ec && (size == 174848 || size == 175531 || size == 196608 || size == 197376);
}

}  // namespace

/// Opens an HFE file, a KryoFlux dump (a trackCC.H.raw file and the other track files of its folder), an SCP file, a
/// PC-98 image or an Atari ST MSA file through its decoded sectors (then FAT, Ensoniq and the other disk file systems),
/// a D64 file (named ".d64", or of the size of a D64 image with a D64 BAM) with 1-byte blocks, an Acorn ADFS image, an
/// Amiga ADF image, an Apple II image or a CP/M disk image.
Result<std::unique_ptr<ImageBrowser>> ImageBrowser::open_floppy_browser(const std::filesystem::path& image,
                                                                        const BrowseOptions& options) {
    const bool hfe = fs::is_hfe_file(image);
    const bool kryoflux = !hfe && fs::is_kryoflux_track_name(image);
    const bool scp = fs::is_scp_file(image);
    const bool pc98 = fs::is_pc98_image_file(image);
    const bool gkh = fs::is_gkh_file(image);
    if (hfe || kryoflux || scp || pc98 || gkh || fs::is_msa_file(image)) {
        auto source = hfe        ? fs::open_hfe_source(image)
                      : kryoflux ? fs::open_kryoflux_source(image)
                      : scp      ? fs::open_scp_source(image)
                      : pc98     ? fs::open_pc98_source(image)
                      : gkh      ? fs::open_gkh_source(image)
                                 : fs::open_msa_source(image);
        if (!source.ok()) {
            return source.error();
        }
        std::unique_ptr<ImageBrowser> browser(new ImageBrowser());
        browser->info_.format = fs::ImageFormat::iso;
        browser->info_.session = 1;
        browser->info_.sessions = 1;
        browser->info_.track = 1;
        browser->info_.blocks = source.value()->block_count();
        browser->session_starts_.push_back(0);
        browser->source_ = std::move(source.value());
        const Error why{ErrorCode::unsupported,
                        std::string("The floppy disk of the ") +
                            (hfe        ? "HFE file"
                             : kryoflux ? "KryoFlux dump"
                             : scp      ? "SCP file"
                             : pc98     ? "PC-98 image"
                             : gkh      ? "GKH image"
                                        : "MSA file") +
                            " has no file system that Dub reads (FAT, Amiga, CP/M or an Ensoniq disk)"};
        if (auto opened = browser->open_disk_volume(options, why); !opened.ok()) {
            return opened.error();
        }
        return browser;
    }
    if (auto efe = open_efe_browser(image); efe.ok() || efe.error().code != ErrorCode::not_found) {
        return efe;
    }
    if (auto adfs = open_adfs_browser(image); adfs.ok() || adfs.error().code != ErrorCode::not_found) {
        return adfs;
    }
    if (adf_file(image)) {
        auto source = fs::FileSource::open(image, fs::kAmigaBlockBytes);
        if (!source.ok()) {
            return source.error();
        }
        auto volume = fs::open_amiga(*source.value());
        if (!volume.ok()) {
            return volume.error();
        }
        std::unique_ptr<ImageBrowser> browser(new ImageBrowser());
        browser->info_.format = fs::ImageFormat::unknown;
        browser->info_.file_system = BrowseFileSystem::amiga;
        browser->info_.label = volume.value().info().label;
        browser->info_.session = 1;
        browser->info_.sessions = 1;
        browser->info_.track = 1;
        browser->info_.blocks = volume.value().info().blocks / 4;
        browser->source_ = std::move(source.value());
        browser->volume_ = own(std::move(volume.value()));
        return browser;
    }
    if (auto apple2 = open_apple2_browser(image); apple2.ok() || apple2.error().code != ErrorCode::not_found) {
        return apple2;
    }
    const bool named = d64_name(image);
    if (!named && !d64_size(image) && sp12_size(image)) {
        // Some SP-12 dumps have a few sectors more than a D64 image.
        if (auto source = fs::FileSource::open(image, 1); source.ok()) {
            if (auto sp12 = open_sp12_browser(source.value()); sp12.ok() || sp12.error().code != ErrorCode::not_found) {
                return sp12;
            }
        }
    }
    if (named || d64_size(image)) {
        auto source = fs::FileSource::open(image, 1);
        if (!source.ok()) {
            return source.error();
        }
        // An SP-12 disk has no 1541 files: its sounds show as WAV files.
        if (auto sp12 = open_sp12_browser(source.value()); sp12.ok() || sp12.error().code != ErrorCode::not_found) {
            return sp12;
        }
        if (!fs::has_d64(*source.value())) {
            // A file with another name and the same size is left to the other readers.
            return named ? fail(ErrorCode::unsupported, "The file is not a Commodore 1541 disk image (D64)")
                         : fail(ErrorCode::not_found, "The file is not a Commodore 1541 disk image (D64)");
        }
        auto volume = fs::open_d64(*source.value());
        if (!volume.ok()) {
            return volume.error();
        }
        std::unique_ptr<ImageBrowser> browser(new ImageBrowser());
        browser->info_.format = fs::ImageFormat::unknown;
        browser->info_.file_system = BrowseFileSystem::d64;
        browser->info_.label = volume.value().info().label;
        browser->info_.session = 1;
        browser->info_.sessions = 1;
        browser->info_.track = 1;
        browser->info_.blocks = (source.value()->block_count() + fs::kUserSectorBytes - 1) / fs::kUserSectorBytes;
        browser->source_ = std::move(source.value());
        browser->volume_ = own(std::move(volume.value()));
        return browser;
    }
    if (auto cpm = open_cpm_browser(image); cpm.ok() || cpm.error().code != ErrorCode::not_found) {
        return cpm;
    }
    return fail(ErrorCode::not_found, "The file is not an HFE or D64 floppy image");
}

/// Opens an Apple II disk image: a .do, .po or .2mg file, or a file of 143360 or 819200 bytes (.dsk and others),
/// with a DOS 3.3 or ProDOS volume. It gives not_found for any other file, so that a PC disk named .dsk still opens.
Result<std::unique_ptr<ImageBrowser>> ImageBrowser::open_apple2_browser(const std::filesystem::path& image) {
    std::string ext = path_to_utf8(image.extension());
    for (char& c : ext) {
        if (c >= 'A' && c <= 'Z') {
            c = static_cast<char>(c - 'A' + 'a');
        }
    }
    std::error_code ec;
    const auto size = std::filesystem::file_size(image, ec);
    const bool named = ext == ".do" || ext == ".po" || ext == ".2mg";
    if (ec || (!named && size != fs::kApple2DiskBytes && size != 819200)) {
        return fail(ErrorCode::not_found, "The file is not an Apple II disk image");
    }
    auto source = fs::FileSource::open(image, 1);
    if (!source.ok()) {
        return source.error();
    }
    if (!fs::has_apple2(*source.value())) {
        return named ? fail(ErrorCode::unsupported, "The file has no DOS 3.3 or ProDOS volume")
                     : fail(ErrorCode::not_found, "The file is not an Apple II disk image");
    }
    auto volume = fs::open_apple2(*source.value());
    if (!volume.ok()) {
        return volume.error();
    }
    std::unique_ptr<ImageBrowser> browser(new ImageBrowser());
    browser->info_.format = fs::ImageFormat::unknown;
    browser->info_.file_system = BrowseFileSystem::apple2;
    browser->info_.label = volume.value().info().label;
    browser->info_.session = 1;
    browser->info_.sessions = 1;
    browser->info_.track = 1;
    browser->info_.blocks = (size + fs::kUserSectorBytes - 1) / fs::kUserSectorBytes;
    browser->source_ = std::move(source.value());
    browser->volume_ = own(std::move(volume.value()));
    return browser;
}

/// Reads the whole image, opens the SP-12 table and shows the sounds through a SampleBankVolume.
Result<std::unique_ptr<ImageBrowser>> ImageBrowser::open_sp12_browser(std::unique_ptr<fs::FileSource>& source) {
    std::vector<u8> image(static_cast<usize>(source->block_count() * source->block_size()));
    if (image.size() < formats::kSp12DiskBytes || image.size() > (1U << 20)) {
        return fail(ErrorCode::not_found, "The file is not an E-mu SP-12 disk");
    }
    if (auto r = source->read_bytes(0, image); !r.ok()) {
        return r.error();
    }
    auto disk = formats::open_sp12_disk(image);
    if (!disk.ok() || disk.value().samples().empty()) {
        return fail(ErrorCode::not_found, "The file is not an E-mu SP-12 disk");
    }
    std::unique_ptr<ImageBrowser> browser(new ImageBrowser());
    browser->info_.format = fs::ImageFormat::unknown;
    browser->info_.file_system = BrowseFileSystem::sp12;
    browser->info_.label = "SP-12";
    browser->info_.session = 1;
    browser->info_.sessions = 1;
    browser->info_.track = 1;
    browser->info_.blocks = (image.size() + fs::kUserSectorBytes - 1) / fs::kUserSectorBytes;
    browser->source_ = std::move(source);
    browser->volume_ = std::make_unique<SampleBankVolume>(std::make_unique<formats::Sp12Disk>(std::move(disk.value())));
    return browser;
}

/// Reads the EFE header; an EFE file of an instrument shows its wavesamples through a SampleBankVolume.
Result<std::unique_ptr<ImageBrowser>> ImageBrowser::open_efe_browser(const std::filesystem::path& image) {
    std::error_code ec;
    const auto size = std::filesystem::file_size(image, ec);
    if (ec || size < formats::kEfeHeaderBytes || size > kMaxInstrumentBytes + formats::kEfeHeaderBytes) {
        return fail(ErrorCode::not_found, "The file is not an EFE file");
    }
    std::ifstream in(image, std::ios::binary);
    std::vector<u8> bytes(static_cast<usize>(size));
    if (!in.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()))) {
        return fail(ErrorCode::io, "Cannot read " + path_to_utf8(image));
    }
    if (!formats::has_efe_header(bytes)) {
        return fail(ErrorCode::not_found, "The file is not an EFE file");
    }
    auto efe = formats::read_efe(bytes);
    if (!efe.ok()) {
        return efe.error();
    }
    if (efe.value().type != formats::kEnsoniqInstrumentType) {
        return fail(ErrorCode::unsupported, "The EFE file does not hold an Ensoniq instrument");
    }
    auto instrument = formats::open_ensoniq_instrument(std::move(efe.value().data));
    if (!instrument.ok()) {
        return instrument.error();
    }
    std::unique_ptr<ImageBrowser> browser(new ImageBrowser());
    browser->info_.format = fs::ImageFormat::unknown;
    browser->info_.file_system = BrowseFileSystem::ensoniq;
    browser->info_.label = instrument.value().name();
    browser->info_.session = 1;
    browser->info_.sessions = 1;
    browser->info_.track = 1;
    browser->info_.blocks = (size + fs::kUserSectorBytes - 1) / fs::kUserSectorBytes;
    browser->volume_ =
        std::make_unique<SampleBankVolume>(std::make_unique<formats::EnsoniqInstrument>(std::move(instrument.value())));
    return browser;
}

/// Opens an Acorn ADFS disk image: a .adf, .adl, .ads, .adm or .adx file, or a file of the size of an ADFS floppy,
/// with an ADFS map and root directory. It gives not_found for any other file, so that an Amiga ADF still opens.
Result<std::unique_ptr<ImageBrowser>> ImageBrowser::open_adfs_browser(const std::filesystem::path& image) {
    std::string ext = path_to_utf8(image.extension());
    for (char& c : ext) {
        if (c >= 'A' && c <= 'Z') {
            c = static_cast<char>(c - 'A' + 'a');
        }
    }
    std::error_code ec;
    const auto size = std::filesystem::file_size(image, ec);
    const bool named = ext == ".adf" || ext == ".adl" || ext == ".ads" || ext == ".adm" || ext == ".adx";
    const bool sized = size == 163840 || size == 327680 || size == 655360 || size == 819200 || size == 1638400;
    if (ec || (!named && !sized)) {
        return fail(ErrorCode::not_found, "The file is not an ADFS disk image");
    }
    auto source = fs::FileSource::open(image, 1);
    if (!source.ok()) {
        return source.error();
    }
    if (!fs::has_adfs(*source.value())) {
        return fail(ErrorCode::not_found, "The file is not an ADFS disk image");
    }
    auto volume = fs::open_adfs(*source.value());
    if (!volume.ok()) {
        return volume.error();
    }
    std::unique_ptr<ImageBrowser> browser(new ImageBrowser());
    browser->info_.format = fs::ImageFormat::unknown;
    browser->info_.file_system = BrowseFileSystem::adfs;
    browser->info_.label = volume.value().info().label;
    browser->info_.session = 1;
    browser->info_.sessions = 1;
    browser->info_.track = 1;
    browser->info_.blocks = (size + fs::kUserSectorBytes - 1) / fs::kUserSectorBytes;
    browser->source_ = std::move(source.value());
    browser->volume_ = own(std::move(volume.value()));
    return browser;
}

/// Opens a CP/M disk image: a file of the size of a CP/M format (see fs::cpm_formats()) with no FAT or Ensoniq file
/// system and a directory that fits the format. It gives not_found for any other file.
Result<std::unique_ptr<ImageBrowser>> ImageBrowser::open_cpm_browser(const std::filesystem::path& image) {
    std::error_code ec;
    const auto size = std::filesystem::file_size(image, ec);
    const auto& formats = fs::cpm_formats();
    const auto sized = std::find_if(formats.begin(), formats.end(),
                                    /// Tells if the format has the size of the file.
                                    [size](const fs::CpmFormat& f) { return f.bytes() == size; });
    if (ec || sized == formats.end()) {
        return fail(ErrorCode::not_found, "The file does not have the size of a CP/M disk");
    }
    auto source = fs::FileSource::open(image, sized->sector_bytes);
    if (!source.ok()) {
        return source.error();
    }
    auto& src = *source.value();
    auto format = fs::detect_cpm_format(src);
    if (!format.ok() || fs::has_fat(src) || fs::has_ensoniq(src)) {
        return fail(ErrorCode::not_found, "The file is not a CP/M disk");
    }
    auto volume = fs::open_cpm(src, *format.value());
    if (!volume.ok()) {
        return volume.error();
    }
    std::unique_ptr<ImageBrowser> browser(new ImageBrowser());
    browser->info_.format = fs::ImageFormat::unknown;
    browser->info_.file_system = BrowseFileSystem::cpm;
    browser->info_.label = volume.value().label();
    browser->info_.session = 1;
    browser->info_.sessions = 1;
    browser->info_.track = 1;
    browser->info_.blocks = (size + fs::kUserSectorBytes - 1) / fs::kUserSectorBytes;
    browser->source_ = std::move(source.value());
    browser->volume_ = own(std::move(volume.value()));
    return browser;
}

/// Opens the files of an archive and makes the list of each folder.
Result<std::unique_ptr<ImageBrowser>> ImageBrowser::open_archive_browser(const std::filesystem::path& file,
                                                                         const BrowseOptions& options) {
    fs::ArchiveOptions archive_options;
    archive_options.password = options.password;
    auto opened = fs::open_archive(file, archive_options);
    if (!opened.ok()) {
        return opened.error();
    }
    auto& archive = *opened.value();
    const auto& entries = archive.entries();
    // A password that does not read the first encrypted file is wrong.
    if (!options.password.empty()) {
        for (usize i = 0; i < entries.size(); ++i) {
            if (entries[i].encrypted && !entries[i].folder && entries[i].size > 0) {
                std::array<u8, 1> probe{};
                if (auto n = archive.read(i, 0, probe); !n.ok()) {
                    return n.error();
                }
                break;
            }
        }
    }
    std::unique_ptr<ImageBrowser> browser(new ImageBrowser());
    auto& info = browser->info_;
    info.format = fs::ImageFormat::unknown;
    info.file_system = BrowseFileSystem::archive;
    info.archive_format = fs::to_string(archive.info().format);
    for (const auto& f : archive.info().filters) {
        info.archive_format += " \xC2\xB7 " + f;
    }
    info.label = path_to_utf8(file.filename());
    info.track = 0;
    info.blocks = (archive.info().bytes + fs::kUserSectorBytes - 1) / fs::kUserSectorBytes;
    info.needs_password = archive.info().encrypted && options.password.empty();
    browser->volume_ = std::make_unique<ArchiveVolume>(std::move(opened.value()));
    return browser;
}

/// Opens the image, finds the data session and its file system.
Result<std::unique_ptr<ImageBrowser>> ImageBrowser::open_disc_browser(const std::filesystem::path& image,
                                                                      fs::ImageFormat format,
                                                                      const BrowseOptions& options) {
    auto disc = fs::open_disc_image(image, {options.password});
    if (!disc.ok()) {
        // Logical evidence (L01, Lx01) has files and no sectors: core gives no disc image for it.
        if (format == fs::ImageFormat::ewf && disc.error().code == ErrorCode::unsupported) {
            return ImageBrowser::open_logical_browser(image);
        }
        return disc.error();
    }
    const auto& layout = disc.value()->layout();

    // The session: the one asked for, or the last one with a data track.
    std::optional<usize> track;
    int session = 0;
    for (const auto& s : layout.sessions) {
        if (options.session && s.number != *options.session) {
            continue;
        }
        for (usize i = 0; i < layout.tracks.size(); ++i) {
            if (layout.tracks[i].session == s.number && layout.tracks[i].mode != fs::TrackMode::audio) {
                track = i;
                session = s.number;
                break;
            }
        }
    }
    if (!track) {
        return fail(ErrorCode::not_found, options.session
                                              ? "Session " + std::to_string(*options.session) + " has no data track"
                                              : std::string("The image has no data track"));
    }
    const auto& t = layout.tracks[*track];

    std::unique_ptr<ImageBrowser> browser(new ImageBrowser());
    for (const auto& s : layout.sessions) {
        for (const auto& x : layout.tracks) {
            if (x.session == s.number && x.mode != fs::TrackMode::audio) {
                browser->session_starts_.push_back(static_cast<u64>(std::max(x.start, 0)));
                break;
            }
        }
    }
    browser->info_.format = format;
    browser->info_.session = session;
    browser->info_.sessions = static_cast<int>(layout.sessions.size());
    browser->info_.track = t.number;
    browser->info_.estimated = layout.estimated;

    // A plain file of 2048-byte sectors reads directly; another container reads through its raw sectors.
    if (format == fs::ImageFormat::iso || format == fs::ImageFormat::toast || format == fs::ImageFormat::cdr) {
        auto file = fs::FileSource::open(image, fs::kUserSectorBytes);
        if (!file.ok()) {
            return file.error();
        }
        browser->source_ = std::move(file.value());
        // The bytes of the file are the bytes of the disk: a hard disk image (.img, .dd) can be written in place.
        browser->plain_disk_ = true;
    } else {
        browser->source_ = std::make_unique<DiscUserSource>(*disc.value(), static_cast<u64>(t.end));
    }
    browser->image_ = std::move(disc.value());
    if (auto opened = browser->open_volume(static_cast<u64>(t.start), options); !opened.ok()) {
        return opened.error();
    }
    return browser;
}

/// Opens the files of logical evidence. The evidence has one "session" and no data track.
Result<std::unique_ptr<ImageBrowser>> ImageBrowser::open_logical_browser(const std::filesystem::path& image) {
    auto evidence = fs::LogicalEvidence::open(image);
    if (!evidence.ok()) {
        return evidence.error();
    }
    std::unique_ptr<ImageBrowser> browser(new ImageBrowser());
    auto& info = browser->info_;
    const auto& ewf = evidence.value()->image().info();
    info.format = fs::ImageFormat::ewf;
    info.file_system = BrowseFileSystem::logical;
    info.label = !ewf.info.description.empty() ? ewf.info.description : ewf.info.evidence_number;
    info.track = 0;
    info.blocks = (ewf.media_bytes + fs::kUserSectorBytes - 1) / fs::kUserSectorBytes;
    browser->volume_ = std::move(evidence.value());
    return browser;
}

/// Opens the HFS+ volume of the source (also inside an HFS wrapper or a partition), else the HFS volume.
Result<void> ImageBrowser::open_hfs_volume() {
    if (fs::has_hfsplus(*source_)) {
        auto plus = fs::open_hfsplus(*source_);
        if (!plus.ok()) {
            return plus.error();
        }
        info_.file_system = BrowseFileSystem::hfsplus;
        info_.label = plus.value().info().label;
        info_.blocks = source_->block_count();
        volume_ = own(std::move(plus.value()));
        return {};
    }
    auto hfs = fs::open_hfs(*source_);
    if (!hfs.ok()) {
        return hfs.error();
    }
    info_.file_system = BrowseFileSystem::hfs;
    info_.label = hfs.value().info().label;
    info_.blocks = source_->block_count();
    volume_ = own(std::move(hfs.value()));
    return {};
}

/// Opens UDF when the track starts at sector 0 and has it, else ISO 9660 of the session, else HFS. HFS comes first
/// when the options prefer it.
Result<void> ImageBrowser::open_volume(u64 start, const BrowseOptions& options) {
    auto& source = *source_;
    // UDF and HFS are at the start of the disc. ISO 9660 of a later session starts at its first data track.
    const bool udf_here = start == 0 && fs::has_udf(source);
    fs::IsoOptions iso_options;
    iso_options.session_start = start;
    auto iso = fs::open_iso9660(source, iso_options);
    info_.has_iso = iso.ok();
    // HFS+ in a partition of a hybrid disc counts here too. Without ISO 9660, open_disk_volume() lists the partitions.
    const bool hfs_here = start == 0 && (fs::has_hfs(source) || hfsplus_at_start(source) ||
                                         ((iso.ok() || udf_here) && fs::has_hfsplus(source)));
    info_.has_udf = udf_here;
    info_.has_hfs = hfs_here;
    if (hfs_here && (options.prefer_hfs || (!iso.ok() && !udf_here))) {
        auto opened = open_hfs_volume();
        if (opened.ok() || (!iso.ok() && !udf_here)) {
            return opened;
        }
    }
    if (udf_here && (!options.prefer_iso || !iso.ok())) {
        auto udf = fs::open_udf(source);
        if (udf.ok()) {
            info_.file_system = BrowseFileSystem::udf;
            info_.label = udf.value().info().label;
            info_.blocks = source.block_count();
            volume_ = own(std::move(udf.value()));
            return {};
        }
        if (!iso.ok()) {
            return udf.error();
        }
    }
    if (!iso.ok()) {
        const Error why{ErrorCode::unsupported, "Track " + std::to_string(info_.track) +
                                                    " has no file system that Dub reads (ISO 9660, Joliet, Rock Ridge, "
                                                    "UDF, HFS, HFS+, FAT, NTFS or exFAT): " +
                                                    iso.error().message};
        // A hard disk image has a partition table or one FAT volume at its start, not a disc file system.
        return start == 0 ? open_disk_volume(options, why) : Result<void>(why);
    }
    const auto& vi = iso.value().info();
    info_.file_system = vi.rock_ridge ? BrowseFileSystem::rock_ridge
                        : vi.joliet   ? BrowseFileSystem::joliet
                                      : BrowseFileSystem::iso9660;
    info_.label = vi.label;
    info_.blocks = vi.block_count;
    volume_ = own(std::move(iso.value()));
    return {};
}

/// Reads the partition table. With no table, opens FAT, NTFS, exFAT, an Ensoniq disk or an E-mu E4 volume on the whole
/// source (a floppy disk, a "superfloppy" or the image of one volume). With a table, lists the partitions and opens the
/// partition of the options, or the first one that the browser reads.
Result<void> ImageBrowser::open_disk_volume(const BrowseOptions& options, const Error& why) {
    auto table = fs::read_partitions(*source_);
    if (!table.ok() || table.value().scheme == fs::PartitionScheme::none) {
        if (fs::has_fat(*source_) || fs::has_ntfs(*source_) || fs::has_exfat(*source_) || fs::has_ensoniq(*source_) ||
            fs::has_emu_e4(*source_) || fs::has_akai(*source_) || fs::has_amiga(*source_) || fs::has_adfs(*source_) ||
            fs::detect_cpm_format(*source_).ok()) {
            return open_part_volume(nullptr);
        }
        return why;
    }
    info_.partition_scheme = fs::to_string(table.value().scheme);
    for (const auto& p : table.value().partitions) {
        BrowsePartition bp;
        bp.number = static_cast<int>(p.number);
        bp.offset = p.offset;
        bp.bytes = p.bytes;
        bp.type = p.type;
        bp.name = p.name;
        auto part = fs::partition_source(*source_, p);
        std::tie(bp.file_system, bp.readable) = partition_file_system(*part);
        info_.partitions.push_back(std::move(bp));
    }
    const auto& parts = table.value().partitions;
    std::optional<usize> chosen;
    for (usize i = 0; i < parts.size(); ++i) {
        if (options.partition ? info_.partitions[i].number == *options.partition : info_.partitions[i].readable) {
            chosen = i;
            break;
        }
    }
    if (!chosen) {
        if (options.partition) {
            return fail(ErrorCode::not_found, "The disk has no partition " + std::to_string(*options.partition));
        }
        std::string found;
        for (const auto& p : info_.partitions) {
            found += (found.empty() ? "" : ", ") + std::to_string(p.number) + " " +
                     (p.file_system.empty() ? p.type : p.file_system);
        }
        return fail(ErrorCode::unsupported,
                    "No partition of the " + info_.partition_scheme +
                        " disk has a file system that Dub reads (FAT, NTFS, exFAT, HFS or HFS+). The partitions: " +
                        (found.empty() ? std::string("none") : found));
    }
    const auto& p = info_.partitions[*chosen];
    if (!p.readable) {
        return fail(ErrorCode::unsupported, "Partition " + std::to_string(p.number) + " has " +
                                                (p.file_system.empty() ? std::string("no file system that Dub knows")
                                                                       : p.file_system + ", which Dub cannot open"));
    }
    info_.partition = p.number;
    return open_part_volume(fs::partition_source(*source_, parts[*chosen]));
}

namespace {

/// The most disk images next to an image that the browser opens to find a part of a split Ensoniq file.
constexpr usize kMaxPartImages = 256;

/// Gives the extension of a file name in lower case.
std::string lower_extension(const std::filesystem::path& file) {
    std::string ext = path_to_utf8(file.extension());
    for (char& c : ext) {
        if (c >= 'A' && c <= 'Z') {
            c = static_cast<char>(c - 'A' + 'a');
        }
    }
    return ext;
}

/// Gives the files in the folder of an image that have the extension of the image (any case) and are not larger than
/// max_bytes, without the image, sorted by name.
std::vector<std::filesystem::path> sibling_images(const std::filesystem::path& image, u64 max_bytes) {
    std::vector<std::filesystem::path> out;
    const std::string ext = lower_extension(image);
    std::error_code ec;
    for (std::filesystem::directory_iterator it(image.parent_path(), ec), end; !ec && it != end; it.increment(ec)) {
        const auto& path = it->path();
        std::error_code type_ec;
        if (!it->is_regular_file(type_ec) || type_ec || lower_extension(path) != ext ||
            std::filesystem::equivalent(path, image, type_ec)) {
            continue;
        }
        const auto size = it->file_size(type_ec);
        if (type_ec || size > max_bytes) {
            continue;
        }
        out.push_back(path);
        if (out.size() >= kMaxPartImages) {
            break;
        }
    }
    std::sort(out.begin(), out.end());
    return out;
}

}  // namespace

/// Opens each disk image next to the image and looks in its Ensoniq volume for a file with the name, the type and the
/// multi-file index of the part.
std::optional<std::vector<u8>> ImageBrowser::read_ensoniq_part(const std::string& name, u8 type, u8 part) const {
    if (image_path_.empty()) {
        return std::nullopt;
    }
    for (const auto& path : sibling_images(image_path_, kMaxInstrumentBytes * 4)) {
        auto other = open_image_browser(path);
        if (!other.ok()) {
            continue;
        }
        auto* folders = dynamic_cast<SampleFoldersVolume*>(other.value()->volume_.get());
        auto* ensoniq = folders != nullptr ? dynamic_cast<fs::EnsoniqVolume*>(&folders->inner()) : nullptr;
        if (ensoniq == nullptr) {
            continue;
        }
        std::optional<fs::Entry> found;
        /// Stops at the file with the name, the type and the multi-file index of the part.
        (void)ensoniq->walk([&](const std::string&, const fs::Entry& entry) {
            if (entry.folder || entry.name != name) {
                return true;
            }
            auto info = ensoniq->file_info(entry);
            if (info.ok() && info.value().type == type && info.value().number == part) {
                found = entry;
                return false;
            }
            return true;
        });
        if (!found || found->size > kMaxInstrumentBytes) {
            continue;
        }
        std::vector<u8> data(static_cast<usize>(found->size));
        auto n = ensoniq->read(*found, 0, data);
        if (n.ok()) {
            data.resize(n.value());
            return data;
        }
    }
    return std::nullopt;
}

/// Keeps the partition source (or uses source_ when part is empty) and opens exFAT, NTFS, FAT, an Ensoniq disk, an
/// E-mu E4 volume, HFS+ or HFS on it, in this order.
Result<void> ImageBrowser::open_part_volume(std::unique_ptr<fs::BlockSource> part) {
    part_ = std::move(part);
    auto& source = part_ ? *part_ : *source_;
    const u64 bytes = source.block_count() * source.block_size();
    info_.blocks = (bytes + fs::kUserSectorBytes - 1) / fs::kUserSectorBytes;
    info_.has_udf = false;
    info_.has_iso = false;
    info_.has_hfs = fs::has_hfs(source) || hfsplus_at_start(source);
    if (fs::has_exfat(source)) {
        auto exfat = fs::open_exfat(source);
        if (!exfat.ok()) {
            return exfat.error();
        }
        info_.file_system = BrowseFileSystem::exfat;
        info_.label = exfat.value().info().label;
        volume_ = own(std::move(exfat.value()));
        return {};
    }
    if (fs::has_ntfs(source)) {
        auto ntfs = fs::open_ntfs(source);
        if (!ntfs.ok()) {
            return ntfs.error();
        }
        info_.file_system = BrowseFileSystem::ntfs;
        info_.label = ntfs.value().info().label;
        volume_ = own(std::move(ntfs.value()));
        return {};
    }
    if (fs::has_fat(source)) {
        auto fat = fs::open_fat(source);
        if (!fat.ok()) {
            return fat.error();
        }
        info_.file_system = fat_file_system(fat.value().info().type);
        info_.label = fat.value().info().label;
        volume_ = own(std::move(fat.value()));
        return {};
    }
    if (fs::has_ensoniq(source)) {
        auto ensoniq = fs::open_ensoniq(source);
        if (!ensoniq.ok()) {
            return ensoniq.error();
        }
        info_.file_system = BrowseFileSystem::ensoniq;
        info_.label = ensoniq.value().info().label;
        // Each instrument file also shows as a folder of WAV files.
        /// Opens an instrument. An instrument that spans more than one disk gets its next parts from the disk images
        /// next to this image.
        auto opener = [this](fs::Volume& volume, const fs::Entry& file) {
            /// Reads a next part from a disk image next to this image.
            return open_ensoniq_bank(volume, file, [this](const std::string& name, u8 type, u8 index) {
                return read_ensoniq_part(name, type, index);
            });
        };
        volume_ = std::make_unique<SampleFoldersVolume>(own(std::move(ensoniq.value())), opener);
        return {};
    }
    if (fs::has_akai(source)) {
        auto akai = fs::open_akai(source);
        if (!akai.ok()) {
            return akai.error();
        }
        info_.file_system = BrowseFileSystem::akai;
        info_.label.clear();
        // Each sample file also shows as a WAV file.
        volume_ = std::make_unique<SampleFoldersVolume>(own(std::move(akai.value())), open_akai_bank,
                                                        SampleFoldersVolume::SingleSample::file);
        return {};
    }
    if (fs::has_emu_e4(source)) {
        auto e4 = fs::open_emu_e4(source);
        if (!e4.ok()) {
            return e4.error();
        }
        info_.file_system = BrowseFileSystem::emu_e4;
        info_.label.clear();
        volume_ = own(std::move(e4.value()));
        return {};
    }
    if (fs::has_amiga(source)) {
        auto amiga = fs::open_amiga(source);
        if (!amiga.ok()) {
            return amiga.error();
        }
        info_.file_system = BrowseFileSystem::amiga;
        info_.label = amiga.value().info().label;
        volume_ = own(std::move(amiga.value()));
        return {};
    }
    if (fs::has_adfs(source)) {
        auto adfs = fs::open_adfs(source);
        if (!adfs.ok()) {
            return adfs.error();
        }
        info_.file_system = BrowseFileSystem::adfs;
        info_.label = adfs.value().info().label;
        volume_ = own(std::move(adfs.value()));
        return {};
    }
    if (auto format = fs::detect_cpm_format(source); format.ok() && !fs::has_hfsplus(source) && !fs::has_hfs(source)) {
        auto cpm = fs::open_cpm(source, *format.value());
        if (!cpm.ok()) {
            return cpm.error();
        }
        info_.file_system = BrowseFileSystem::cpm;
        info_.label = cpm.value().label();
        volume_ = own(std::move(cpm.value()));
        return {};
    }
    if (fs::has_hfsplus(source)) {
        auto plus = fs::open_hfsplus(source);
        if (!plus.ok()) {
            return plus.error();
        }
        info_.file_system = BrowseFileSystem::hfsplus;
        info_.label = plus.value().info().label;
        volume_ = own(std::move(plus.value()));
        return {};
    }
    auto hfs = fs::open_hfs(source);
    if (!hfs.ok()) {
        return hfs.error();
    }
    info_.file_system = BrowseFileSystem::hfs;
    info_.label = hfs.value().info().label;
    volume_ = own(std::move(hfs.value()));
    return {};
}

/// Keeps the source and opens the volume of the track.
Result<std::unique_ptr<ImageBrowser>> open_source_browser(std::unique_ptr<fs::BlockSource> source,
                                                          const BrowseTrack& track, const BrowseOptions& options) {
    if (!source || track.end <= track.start || track.end > source->block_count()) {
        return fail(ErrorCode::invalid_argument, "The track is outside the source");
    }
    std::unique_ptr<ImageBrowser> browser(new ImageBrowser());
    browser->info_.session = track.session;
    browser->info_.sessions = track.sessions;
    browser->info_.track = track.track;
    browser->info_.disc = track.disc;
    browser->session_starts_ = track.session_starts;
    browser->source_ = std::move(source);
    if (auto opened = browser->open_volume(track.start, options); !opened.ok()) {
        return opened.error();
    }
    return browser;
}

/// Keeps the disk and opens a partition of it, or the volume of the whole disk.
Result<std::unique_ptr<ImageBrowser>> open_disk_browser(std::unique_ptr<fs::BlockSource> disk,
                                                        const BrowseOptions& options) {
    if (!disk || disk->block_count() == 0) {
        return fail(ErrorCode::invalid_argument, "The drive has no medium");
    }
    std::unique_ptr<ImageBrowser> browser(new ImageBrowser());
    browser->info_.removable = true;
    browser->plain_disk_ = true;
    browser->info_.blocks = disk->block_count();
    browser->session_starts_.push_back(0);
    browser->source_ = std::move(disk);
    const Error why{ErrorCode::unsupported,
                    "The drive has no partition table and no file system that Dub reads (FAT, NTFS, exFAT, HFS or "
                    "HFS+)"};
    if (auto opened = browser->open_disk_volume(options, why); !opened.ok()) {
        return opened.error();
    }
    return browser;
}

/// Finds the data track in the TOC (full TOC first, then the session information) and opens it.
Result<std::unique_ptr<ImageBrowser>> open_drive_browser(std::unique_ptr<cd::Drive> drive,
                                                         const BrowseOptions& options) {
    if (!drive) {
        return fail(ErrorCode::invalid_argument, "No drive");
    }
    auto state = read_media_state(*drive);
    if (!state.ok()) {
        return state.error();
    }
    if (state.value().status == cd::DiscStatus::empty || state.value().used <= 0) {
        return fail(ErrorCode::not_found, "The disc is blank");
    }
    BrowseTrack track;
    track.end = static_cast<u64>(state.value().used);
    bool found = false;
    if (auto toc = drive->read_best_toc(); toc.ok() && toc.value().valid()) {
        const auto& t = toc.value();
        int sessions = 0;
        for (usize i = 0; i < t.tracks.size(); ++i) {
            sessions = std::max(sessions, t.tracks[i].session);
            if (t.tracks[i].audio || (options.session && t.tracks[i].session != *options.session)) {
                continue;
            }
            // The first data track of each session; a later session takes the place of an earlier one.
            if (!found || t.tracks[i].session != track.session) {
                track.session_starts.push_back(static_cast<u64>(std::max(t.tracks[i].lba, 0)));
                track.session = t.tracks[i].session;
                track.track = t.tracks[i].number;
                track.start = static_cast<u64>(std::max(t.tracks[i].lba, 0));
                track.end = static_cast<u64>(std::max(t.track_end(i), t.tracks[i].lba));
                found = true;
            }
        }
        track.sessions = std::max(sessions, 1);
        if (!found) {
            return fail(ErrorCode::not_found, options.session
                                                  ? "Session " + std::to_string(*options.session) + " has no data track"
                                                  : std::string("The disc has no data track"));
        }
    } else {
        auto info = drive->read_session_info();
        if (!info.ok()) {
            return info.error();
        }
        const int last = std::max(info.value().last_session, 1);
        if (options.session && *options.session != last) {
            return fail(ErrorCode::unsupported,
                        "The drive gives only the last session (" + std::to_string(last) + ") of the disc");
        }
        if (!info.value().data) {
            return fail(ErrorCode::not_found, "The last session of the disc has no data track");
        }
        track.session = last;
        track.sessions = last;
        track.track = info.value().first_track;
        track.start = static_cast<u64>(std::max(info.value().start, 0));
    }
    if (track.end <= track.start) {
        return fail(ErrorCode::not_found, "The data track of the disc is empty");
    }
    track.disc = true;
    // The volume of a later session also points to files of earlier sessions, so the source starts at sector 0.
    auto source = std::make_unique<DriveBlockSource>(*drive, track.end);
    auto browser = open_source_browser(std::move(source), track, options);
    if (!browser.ok()) {
        return browser.error();
    }
    browser.value()->drive_ = std::move(drive);
    return browser;
}

}  // namespace dc::dub
